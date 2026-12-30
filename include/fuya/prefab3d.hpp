#pragma once
#include "fuya/project.hpp"
#include <climits>
#include <set>
#include <map>

namespace fuya::studio {
namespace prefab3d {
// Masters are scene-local data, never entities in the physics or render world.
// Instance objects keep regular IDs. All IDs below are independent of draw order.
enum Protection : unsigned { Transform=1, Material=2, Identity=4, Component=8 };
inline bool allowed(Role3D r){
    using R=Role3D;
    return r==R::Decor||r==R::Light||r==R::Wall||r==R::Platform||r==R::Spring||
           r==R::Crate||r==R::Mover||r==R::Hazard;
}
inline bool validLabel(const std::string& name){
    return !name.empty()&&name.size()<=96&&name.find("##")==std::string::npos&&
        name.find_first_not_of(" \t")!=name.npos&&
        std::none_of(name.begin(),name.end(),[](unsigned char c){return c<32;});
}
// A joint's A anchor is always local. B is either local to the other body
// or a world point, so only world B follows translation and rotation here.
// Body rotation already rotates local offsets when the solver binds a joint.
inline void transformJoints(Object3D& item,V3 origin,V3 pivot,float yaw=0,float scale=1){
    for(auto& b:item.behaviors){
        auto multiply=[&](const char* name){
            if(auto it=b.params.find(name);it!=b.params.end())it->second*=scale;
        };
        if(b.kind==ComponentKind::Collider){
            for(auto key:{"x","y","z","sx","sy","sz"})multiply(key);
        }else if(b.kind==ComponentKind::Vehicle){
            for(auto key:{"wheelbase","track","wheelWidth","radius","rest","travel"})multiply(key);
        }
        if(b.kind!=ComponentKind::Joint)continue;
        for(auto key:{"ax","ay","az","length","rod"})multiply(key);
        if(b.value("target")!=0){
            for(auto key:{"bx","by","bz"})multiply(key);
        }else{
            const double a=yaw*.017453292519943295;
            const double x=b.value("bx")-origin.x,z=b.value("bz")-origin.z;
            b.params["bx"]=pivot.x+(x*std::cos(a)+z*std::sin(a))*scale;
            b.params["by"]=pivot.y+(b.value("by")-origin.y)*scale;
            b.params["bz"]=pivot.z+(z*std::cos(a)-x*std::sin(a))*scale;
        }
    }
}
inline bool validJoints(const auto& owner){
    for(auto& b:owner.behaviors)if(b.kind==ComponentKind::Joint||b.kind==ComponentKind::Vehicle||b.kind==ComponentKind::Collider){
        if(b.params.size()>32)return false;
        for(auto& [key,value]:b.params)if(!(std::abs(value)<=1.e6))return false;
    }
    return true;
}
// 2D masters retain their original position and angle. Rebase a staged
// copy before placing, duplicating, reverting or publishing an instance.
inline bool rebaseEntity(Entity& item,float x,float y,float angle){
    for(auto& b:item.behaviors)if(b.kind==ComponentKind::Joint&&b.value("target")==0){
        const double a=(double(angle)-item.angle)*.017453292519943295;
        const double dx=b.value("bx")-item.x,dy=b.value("by")-item.y;
        b.params["bx"]=x+dx*std::cos(a)-dy*std::sin(a);
        b.params["by"]=y+dx*std::sin(a)+dy*std::cos(a);
    }
    item.x=x;item.y=y;item.angle=angle;
    return validJoints(item);
}
inline bool goodPose(const Object3D& o){
    for(float d:{o.size.x,o.size.y,o.size.z})if(!(d>=.01f&&d<=1000))return false;
    for(float d:{o.pos.x,o.pos.y,o.pos.z,o.rotation.x,o.rotation.y,o.rotation.z,o.travel.x,o.travel.y,o.travel.z})
        if(!(std::abs(d)<=1.e6f))return false;
    return validJoints(o);
}
inline V3 yawPoint(V3 v,float degrees){
    float a=degrees*.01745329252f;
    return {v.x*std::cos(a)+v.z*std::sin(a),v.y,v.z*std::cos(a)-v.x*std::sin(a)};
}
inline const Object3D* master(const Space& s,int key){
    for(const auto& o:s.prototypes)if(o.id==key&&o.prefab.model==key)return &o;
    return nullptr;
}
inline bool available(const Space& s,const std::string& name,int except=0){
    if(!validLabel(name))return false;
    for(const auto& p:s.prototypes)if(p.id!=except&&p.prefab.label==name)return false;
    return true;
}
inline int nextPart(const Space& s){
    int index=1;
    for(const auto& p:s.prototypes){
        if(p.id>=INT_MAX-1024)return 0;
        index=std::max(index,p.id+1);
    }
    return index;
}
inline std::set<int> members(const Space& s,int object){
    std::set<int> ids;
    auto* p=s.find(object);
    if(p&&p->prefab.instance)for(auto& item:s.objects)
        if(item.prefab.instance==p->prefab.instance)ids.insert(item.id);
    return ids;
}
inline bool unlinkInstance(Space& s,int object){
    auto* p=s.find(object);
    int instance=p?p->prefab.instance:0;
    if(!instance)return false;
    for(auto& item:s.objects)if(item.prefab.instance==instance)item.prefab={};
    return true;
}
inline bool remove(Space& s,int model){
    if(!master(s,model))return false;
    for(auto& item:s.objects)if(item.prefab.model==model)item.prefab={};
    std::erase_if(s.prototypes,[&](const auto& p){return p.prefab.model==model;});
    return true;
}
// Masters address their own parts, not live scene IDs. A missing explicit
// target must not accidentally become "self" (0) or another world's object.
// INT_MAX is reserved by project validation and cannot be a valid object ID.
// When duplicating a subset inside the same scene, bindings to other scene
// objects stay valid. Crossing a prefab boundary isolates every external ID.
template<class Owner>
inline void remapTargets(Owner& object,const std::map<int,int>& ids,bool keepExternal=false){
    auto mapped=[&](int id){
        if(id<=0)return id; // self, contact partner and world anchor
        const auto it=ids.find(id);
        return it==ids.end()?(keepExternal?id:INT_MAX):it->second;
    };
    auto remapGraph=[&](LogicGraph& graph){
        for(auto& node:graph.nodes)node.target=mapped(node.target);
    };
    for(auto& behavior:object.behaviors){
        remapGraph(behavior.logic);
        for(auto& fn:behavior.functions)remapGraph(fn.graph);
        if(behavior.kind!=ComponentKind::Joint)continue;
        auto it=behavior.params.find("target");
        if(it==behavior.params.end()||it->second==0)continue;
        const auto value=it->second;
        const int target=value>0&&value<INT_MAX&&value==std::floor(value)?mapped(int(value)):INT_MAX;
        // Zero ordinarily means a fixed world anchor. Disable the broken
        // connection, so losing a body never silently creates such an anchor.
        if(target==INT_MAX){it->second=0;behavior.enabled=false;}
        else it->second=target;
    }
}
// Use the first selected member in scene order as the pivot. Master transforms
// are expressed in that pivot's local frame. The source instance stays live.
inline int capture(Space& s,const std::set<int>& ids,const std::string& label){
    if(ids.empty()||ids.size()>256||ids.size()+s.prototypes.size()>1024||!available(s,label))return 0;
    int model=nextPart(s);
    if(!model)return 0;
    std::vector<Object3D*> parts;
    for(auto& o:s.objects)if(ids.contains(o.id)){
        if(o.prefab.model||!allowed(o.role))return 0;
        parts.push_back(&o);
    }
    if(parts.size()!=ids.size())return 0;
    auto* pivot=parts.front();
    std::vector<Object3D> def;
    std::map<int,int> partIds;
    int index=model;
    for(auto* o:parts){
        auto& part=def.emplace_back(*o);
        part.pos=part.pos-pivot->pos;
        transformJoints(part,pivot->pos,{});
        part.id=index++;part.prefab.model=model;part.prefab.part=part.id;
        partIds.emplace(o->id,part.id);
        if(part.id==model)part.prefab.label=label;
        if(!goodPose(part))return 0;
    }
    for(auto& part:def)remapTargets(part,partIds);
    s.prototypes.insert(s.prototypes.end(),def.begin(),def.end());
    index=model;
    for(auto* o:parts){
        o->prefab.instance=pivot->id;o->prefab.model=model;o->prefab.part=index++;
    }
    return model;
}
inline void copyUnlocked(Object3D& target,const Object3D& from,unsigned locks){
    Object3D result=locks&Component?target:from;
    auto& pose=locks&Transform?target:from;
    result.pos=pose.pos;result.size=pose.size;result.rotation=pose.rotation;
    auto& mat=locks&Material?target:from;
    result.color=mat.color;result.glow=mat.glow;result.roughness=mat.roughness;
    result.detail=mat.detail;
    result.metallic=mat.metallic;result.authoredMaterial=mat.authoredMaterial;
    result.albedoMap=mat.albedoMap;result.normalMap=mat.normalMap;result.aoMap=mat.aoMap;
    result.metalRoughMap=mat.metalRoughMap;result.emissiveMap=mat.emissiveMap;
    result.uvScale=mat.uvScale;result.liveSurface=mat.liveSurface;
    auto& identity=locks&Identity?target:from;
    result.name=identity.name;result.visible=identity.visible;
    result.prefab=target.prefab;result.id=target.id;target=std::move(result);
}
inline Object3D resolvePart(const Object3D& part,V3 pivot,float yaw,float scale){
    Object3D item=part;
    item.pos=pivot+yawPoint(part.pos,yaw)*scale;
    item.rotation.y=part.rotation.y+yaw;
    item.size=part.size*scale;
    transformJoints(item,{},pivot,yaw,scale);
    if(item.role==Role3D::Mover)item.travel=yawPoint(part.travel,yaw)*scale;
    return item;
}
inline float footOffset(const Space& s,int model){
    float height=1.e7f;
    for(auto& o:s.prototypes)if(o.prefab.model==model&&o.role!=Role3D::Light)
        height=std::min(height,o.pos.y-.5f*o.size.y);
    return height>=1.e7f?0.f:-height;
}
inline bool validPlacement(float yaw,float scale){return std::abs(yaw)<=360&&scale>=.01f&&scale<=100;}
inline int place(Space& s,int model,V3 pivot,float yaw=0,float scale=1){
    if(!master(s,model)||!validPlacement(yaw,scale))return 0;
    int id=1;
    for(auto& o:s.objects){
        if(o.id>=INT_MAX-1024)return 0;
        id=std::max(id,o.id+1);
    }
    int root=id;
    std::vector<Object3D> parts;
    std::map<int,int> instanceIds;
    for(auto& p:s.prototypes)if(p.prefab.model==model){
        if(parts.size()+s.objects.size()>=1024)return 0;
        auto& o=parts.emplace_back(resolvePart(p,pivot,yaw,scale));
        o.prefab.instance=root;o.prefab.label.clear();
        if(p.id==model){o.id=root;o.prefab.yaw=yaw;o.prefab.scale=scale;}
        else o.id=++id;
        instanceIds.emplace(p.id,o.id);
        if(!goodPose(o))return 0;
    }
    for(auto& part:parts)remapTargets(part,instanceIds);
    s.objects.insert(s.objects.end(),parts.begin(),parts.end());
    return root;
}
// Stage the changed members first, including every scaled sibling. A size
// overflow in even one sibling cancels the entire edit.
inline bool sync(Space& s,int object,bool publish){
    auto* picked=s.find(object);
    if(!picked||!picked->prefab.instance)return false;
    auto key=picked->prefab;
    auto* anchor=s.find(key.instance);
    if(!anchor||!master(s,key.model))return false;
    std::map<int,Object3D> defs;
    std::map<int,int> partIds;
    std::map<int,std::map<int,int>> instanceIds;
    for(const auto& o:s.objects)if(o.prefab.model==key.model){
        if(o.prefab.instance==key.instance)partIds.emplace(o.id,o.prefab.part);
        instanceIds[o.prefab.instance].emplace(o.prefab.part,o.id);
    }
    for(auto& part:s.prototypes)if(part.prefab.model==key.model)defs[part.id]=part;
    if(publish)for(auto& item:s.objects)if(item.prefab.instance==key.instance){
        auto it=defs.find(item.prefab.part);if(it==defs.end())return false;
        auto local=item;
        local.pos=yawPoint(item.pos-anchor->pos,-anchor->prefab.yaw)*(1.f/anchor->prefab.scale);
        local.size=local.size*(1.f/anchor->prefab.scale);
        local.rotation.y-=anchor->prefab.yaw;
        transformJoints(local,anchor->pos,{},-anchor->prefab.yaw,1.f/anchor->prefab.scale);
        if(local.role==Role3D::Mover)local.travel=yawPoint(item.travel,-anchor->prefab.yaw)*(1.f/anchor->prefab.scale);
        remapTargets(local,partIds);
        copyUnlocked(it->second,local,item.prefab.locks);
        if(!goodPose(it->second)||!allowed(it->second.role))return false;
    }
    std::vector<std::pair<Object3D*,Object3D>> changes;
    for(auto& item:s.objects)if(item.prefab.model==key.model&&(publish||item.prefab.instance==key.instance)){
        auto* pivot=s.find(item.prefab.instance);
        auto it=defs.find(item.prefab.part);
        if(!pivot||it==defs.end())return false;
        auto next=resolvePart(it->second,pivot->pos,pivot->prefab.yaw,pivot->prefab.scale);
        remapTargets(next,instanceIds.at(item.prefab.instance));
        Object3D local=item;
        if(!publish)local.prefab.locks=0;
        copyUnlocked(local,next,local.prefab.locks);
        if(!goodPose(local))return false;
        changes.emplace_back(&item,std::move(local));
    }
    for(auto& [target,value]:changes)*target=std::move(value);
    if(publish)for(auto& part:s.prototypes)if(part.prefab.model==key.model)part=std::move(defs.at(part.id));
    return true;
}
inline bool reposition(Space& s,int object,V3 target,float yaw,float scale){
    auto* picked=s.find(object);
    if(!picked||!picked->prefab.instance||!validPlacement(yaw,scale))return false;
    auto* root=s.find(picked->prefab.instance);
    if(!root)return false;
    float change=yaw-root->prefab.yaw,factor=scale/root->prefab.scale;
    V3 origin=root->pos;
    std::vector<std::pair<Object3D*,Object3D>> next;
    for(auto& item:s.objects)if(item.prefab.instance==root->id){
        auto& part=next.emplace_back(&item,item).second;
        part.pos=target+yawPoint(part.pos-origin,change)*factor;
        part.rotation.y+=change;part.size=part.size*factor;
        transformJoints(part,origin,target,change,factor);
        if(part.role==Role3D::Mover)part.travel=yawPoint(part.travel,change)*factor;
        if(!goodPose(part))return false;
    }
    for(auto& [pointer,o]:next)*pointer=std::move(o);
    root->prefab.yaw=yaw;root->prefab.scale=scale;
    return true;
}
inline int seedHarbour(Space& s){
    std::vector<std::array<int,3>> lamps;
    for(auto& o:s.objects)if(o.name=="潮阶 · 铜桩"&&!o.prefab.model){
        std::array<int,3> ids{o.id};
        for(auto& part:s.objects)if(part.pos.x==o.pos.x&&part.pos.z==o.pos.z&&!part.prefab.model){
            if(part.name=="潮阶 · 铜箍")ids[1]=part.id;
            if(part.name=="潮阶 · 引航晶")ids[2]=part.id;
        }
        if(ids[1]&&ids[2])lamps.push_back(ids);
    }
    if(lamps.empty())return 0;
    auto& source=lamps.front();
    int model=capture(s,std::set<int>(source.begin(),source.end()),"潮阶引航灯");
    if(!model)return 0;
    for(auto& ids:lamps)for(size_t i=0;i<ids.size();++i){
        auto& link=s.find(ids[i])->prefab;
        link.model=model;link.part=s.find(source[i])->prefab.part;
        link.instance=ids[0];
    }
    return model;
}
} // namespace prefab3d
inline bool validPrefabs(const Space& s){
    using namespace prefab3d;
    if(s.prototypes.size()>1024)return false;
    std::map<int,int> models,index;
    std::set<std::string> labels;
    for(auto& p:s.prototypes){
        auto& link=p.prefab;
        if(p.id<=0||p.id>=INT_MAX||link.model<=0||link.part!=p.id||link.instance||
           link.locks||link.yaw!=0||link.scale!=1||!allowed(p.role)||!index.emplace(p.id,link.model).second)return false;
        if(link.model==p.id){
            if(p.pos!=V3{}||!validLabel(link.label)||!labels.insert(link.label).second)return false;
        }else if(!link.label.empty())return false;
        if(++models[link.model]>256)return false;
    }
    if(models.size()!=labels.size())return false;
    std::map<int,std::set<int>> parts;
    std::map<int,int> parents;
    for(auto& item:s.objects){
        auto& link=item.prefab;
        if(!link.model){if(link!=PrefabLink{})return false;continue;}
        if(!allowed(item.role)||link.instance<=0||!link.label.empty()||link.locks>15||
           !index.contains(link.part)||index.at(link.part)!=link.model||!validPlacement(link.yaw,link.scale))return false;
        bool root=link.instance==item.id;
        if(root!=(link.part==link.model)||(!root&&(link.yaw!=0||link.scale!=1)))return false;
        auto [it,added]=parents.emplace(link.instance,link.model);
        if(!added&&it->second!=link.model)return false;
        if(!parts[link.instance].insert(link.part).second)return false;
    }
    for(auto& [id,members]:parts)if(int(members.size())!=models.at(parents.at(id)))return false;
    return true;
}
} // namespace fuya::studio
