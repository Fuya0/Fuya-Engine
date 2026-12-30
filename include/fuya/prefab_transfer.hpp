#pragma once
#include "fuya/prefab3d.hpp"

namespace fuya::studio::prefab3d {
// A portable prefab uses a normal, independently editable .fuya scene and
// exactly the assets reachable from its prototype, not the donor project.
inline std::string lowerAscii(std::string text){
    for(char& c:text)if(c>='A'&&c<='Z')c=char(c+'a'-'A');
    return text;
}
inline int copyModel(Project& dest,const Project& source,const Space& origin,int model,
                     std::string label,std::string& error,bool sameProject=false){
    auto fail=[&](std::string msg){error=std::move(msg);return 0;};
    auto& target=dest.space;
    if(!target.enabled||!validPrefabs(origin)||!master(origin,model))return fail("无法读取母版");
    if(!available(target,label))return fail("请为新母版填写唯一名称");
    int first=nextPart(target);
    if(!first)return fail("母版编号耗尽");
    std::vector<Object3D> parts;
    std::map<unsigned,unsigned> surfaceIds;
    std::vector<SurfaceGraph> graphs=target.surfaces;
    std::vector<Asset> assets;
    std::map<std::string,std::string> resolved;
    std::set<std::string> names;
    size_t bytes=0;
    for(auto& a:dest.assets){names.insert(lowerAscii(a.name));bytes+=a.data.size();}
    auto dependency=[&](std::string& key,Kind kind)->bool{
        if(key.empty())return true;
        auto* asset=source.asset(key);
        if(!asset||asset->kind!=kind||asset->data.empty())return false;
        if(auto seen=resolved.find(key);seen!=resolved.end()){key=seen->second;return true;}
        if(auto* existing=dest.asset(key);existing&&existing->kind==kind&&existing->data==asset->data){
            resolved.emplace(key,key);return true;
        }
        auto dot=key.rfind('.');
        if(dot==key.npos)return false;
        auto suffix=lowerAscii(key.substr(dot));
        // Imported content cannot shadow an unrelated existing file. Reuse a
        // matching prior import, otherwise allocate a fresh asset leaf name.
        if(names.contains(lowerAscii(key))){
            for(auto& a:dest.assets)if(a.kind==kind&&a.data==asset->data&&lowerAscii(a.name).ends_with(suffix)){
                resolved.emplace(key,a.name);key=a.name;return true;
            }
        }
        if(dest.assets.size()+assets.size()>=4096||bytes>512u*1024*1024||asset->data.size()>512u*1024*1024-bytes)return false;
        bytes+=asset->data.size();
        std::string local=key;
        if(&source!=&dest&&!dest.assets.empty()){
            int k=1;
            while(names.contains(lowerAscii(local))||std::any_of(local.begin(),local.end(),
                  [](unsigned char ch){return ch>=128;})){
                local="pf-"+std::to_string(first)+"-"+std::to_string(k++)+suffix;
            }
        }
        names.insert(lowerAscii(local));
        assets.push_back({local,asset->kind,asset->data});
        resolved.emplace(key,local);key=local;
        return true;
    };
    int id=first;
    std::map<int,int> partIds;
    for(auto& item:origin.prototypes)if(item.prefab.model==model){
        if(parts.size()+target.prototypes.size()>=1024)return fail("目标场景超过 1024 个母版部件");
        auto& p=parts.emplace_back(item);
        p.id=item.id==model?first:++id;
        partIds.emplace(item.id,p.id);
        p.prefab.model=first;p.prefab.part=p.id;
        p.prefab.label=p.id==first?label:std::string{};
        if(p.liveSurface){
            auto& local=surfaceIds[p.liveSurface];
            if(!local){
                if(p.liveSurface>origin.surfaces.size())return fail("找不到关联的实时材质图");
                auto& src=origin.surfaces[p.liveSurface-1];
                auto i=std::find(graphs.begin(),graphs.end(),src);
                if(i==graphs.end()){
                    if(graphs.size()>=surfaceLimit)return fail("目标场景材质图数量已达上限");
                    graphs.push_back(src);local=unsigned(graphs.size());
                }else local=unsigned(i-graphs.begin())+1;
            }
            p.liveSurface=local;
        }
        for(auto* name:{&p.mesh,&p.body.source})if(!dependency(*name,Kind::Mesh))return fail("模型丢失或超出容量");
        for(auto* name:{&p.albedoMap,&p.normalMap,&p.metalRoughMap,&p.aoMap,&p.emissiveMap})
            if(!dependency(*name,Kind::Image))return fail("贴图丢失或超出容量");
        for(auto& track:p.tracks)for(auto& event:track.events)if(event.kind==3&&!dependency(event.sound,Kind::Audio))
            return fail("事件声音丢失或超出容量");
        for(auto& behavior:p.behaviors){
            if(behavior.kind==ComponentKind::Script&&
               (behavior.script.empty()||!dependency(behavior.script,Kind::Lua)))
                return fail("脚本组件缺少 Lua 资源或超出容量");
            auto transferGraph=[&](LogicGraph& graph){
                for(auto& node:graph.nodes){
                    if(node.op==LogicOp::Sound&&!dependency(node.text,Kind::Audio))return false;
                    if(!sameProject && &source!=&dest && node.op==LogicOp::SwitchScene)node.value=0;
                }
                return true;
            };
            if(!transferGraph(behavior.logic))return fail("逻辑节点音效丢失或超出容量");
            for(auto& fn:behavior.functions)
                if(!transferGraph(fn.graph))return fail("子图音效丢失或超出容量 "+fn.name);
        }
    }
    for(auto& part:parts)remapTargets(part,partIds);
    if(!validSurfaces(graphs))return fail("引用的材质图无效");
    target.prototypes.insert(target.prototypes.end(),parts.begin(),parts.end());
    target.surfaces=std::move(graphs);
    for(auto& a:assets)dest.assets.emplace_back(std::move(a));
    error.clear();return first;
}
inline bool exportModel(const Project& source,int model,const fs::path& path,std::string& error){
    auto* root=master(source.space,model);
    if(!root){error="请选择一个母版";return false;}
    Project out;
    out.title=out.sceneName=root->prefab.label;
    out.space.enabled=true;out.space.adventure=source.space.adventure;out.space.camera.follow=false;
    out.space.scripted=source.space.scripted;
    int id=copyModel(out,source,source.space,model,out.title,error);
    if(!id)return false;
    if(!place(out.space,id,{0,0,0})){error="母版变换超出范围";return false;}
    float radius=0;
    for(auto& item:out.space.objects)
        radius=std::max(radius,std::hypot(item.pos.x,item.pos.y,item.pos.z)+.5f*std::hypot(item.size.x,item.size.y,item.size.z));
    out.space.camera.distance=std::clamp(radius*2.5f,2.f,500.f);
    out.space.camera.target={};
    // Reserve a fresh directory before writing a package and its assets.
    std::error_code ec;
    fs::create_directories(path.parent_path().parent_path(),ec);
    if(ec||!fs::create_directory(path.parent_path(),ec)){error="目标目录已存在或不可写，请换一个导出位置";return false;}
    return saveProject(out,path,error);
}
}
