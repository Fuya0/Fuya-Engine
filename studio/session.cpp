#include "session.hpp"
#include "fuya/prefab3d.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <fstream>
#include <numbers>
#include <set>
#include <stdexcept>

namespace studio {
std::wstring wide(std::string_view s) {
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    std::wstring t(n,0);
    if(n) MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),t.data(),n);
    return t;
}
std::string utf8(std::wstring_view s) {
    int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    std::string t(n,0);
    if(n) WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),t.data(),n,nullptr,nullptr);
    return t;
}
std::wstring kindName(Shape s) {
    static constexpr const wchar_t* names[]={L"方块",L"圆球",L"星星",L"飞船",L"文字",L"图片",L"宝石",L"刺球",L"面板",L"按钮"};
    return names[int(s)];
}
std::string readScript(const fs::path& path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    const auto size=in.tellg();
    if(size<0 || size>1048576) throw std::runtime_error("Cannot read Lua file (limit 1 MiB)");
    std::string data(static_cast<size_t>(size),0);
    in.seekg(0);
    if(!in.read(data.data(),size)) throw std::runtime_error("Incomplete script file");
    return data;
}
namespace {
bool writeText(const fs::path& path,std::string_view source) {
    auto tmp=path;
    tmp+=L".tmp-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    HANDLE f=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (f==INVALID_HANDLE_VALUE) return false;
    DWORD n=0;
    bool ok=WriteFile(f,source.data(),DWORD(source.size()),&n,nullptr) && n==source.size() && FlushFileBuffers(f);
    CloseHandle(f);
    if(ok && MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}
auto stamp(const fs::path& path) {
    std::error_code ec;
    auto t=fs::last_write_time(path,ec);
    return std::pair{t,fs::file_size(path,ec)};
}

// A very short, non-musical pickup effect. Store it as a normal PCM asset.
std::string blip() {
    std::string wav="RIFF";
    const auto put=[&](unsigned x,int n) {
        for(int i=0;i<n;++i) wav.push_back(char((x>>(i*8))&255));
    };
    constexpr int count=3800;
    put(36+count*2,4); wav+="WAVEfmt ";put(16,4);put(1,2);put(1,2);
    put(24000,4);put(48000,4);put(2,2);put(16,2);wav+="data";put(count*2,4);
    for(int i=0;i<count;++i) {
        const double t=i/24000.;
        const double envelope=std::min(t*800.,1.)*std::exp(-t*38);
        const int v=int(10800*envelope*std::sin(2*std::numbers::pi*t*(590+2850*t)));
        put(unsigned(v),2);
    }
    return wav;
}
}

// Logging is an observer. Detach the sink during delivery so nested
// notifications cannot recurse, and quarantine a sink that throws.
void Session::notifyLog(const std::wstring& line,bool error) noexcept {
    if(!logSink)return;
    auto sink=std::move(logSink);
    logSink=nullptr;
    try{sink(line,error);}catch(...){return;}
    if(!logSink)logSink=std::move(sink);
}

bool Session::say(std::wstring s,bool error) {
    message=std::move(s);
    failed=error;
    notifyLog(message,failed);
    return !error;
}
namespace {
// Estimate the retained geometry and document payload, including both sides
// of the cursor. GPU caches and immutable transient terrain pages are omitted.
std::size_t historyBytes(const Snapshot& change){
    std::size_t total=sizeof(Snapshot)+change.title.size()+change.label.size();
    if(change.detached)total+=change.detached->data.capacity();
    auto components=[&](const std::vector<Component>& list){
        total+=list.capacity()*sizeof(Component);
        for(const auto& b:list){
            total+=b.script.size()+b.channel.size()+b.functions.capacity()*sizeof(LogicFunction)+b.hull.capacity()*sizeof(HullPoint);
            auto account=[&](const LogicGraph& graph){
                total+=graph.nodes.capacity()*sizeof(LogicNode);
                for(const auto& node:graph.nodes)total+=node.text.size()+node.input.size();
            };
            account(b.logic);
            for(const auto& fn:b.functions){total+=fn.name.size();account(fn.graph);}
            for(const auto& param:b.params)total+=sizeof(param)+param.first.size()+4*sizeof(void*);
        }
    };
    auto entities=[&](const auto& list){
        total+=list.capacity()*sizeof(Entity);
        for(auto& e:list){
            total+=e.keys.capacity()*sizeof(Keyframe)+e.name.size()+e.text.size()+
                e.image.size()+e.script.size()+e.sound.size()+e.shader.size();
            components(e.behaviors);
        }
    };
    auto scene=[&](const Scene& sc){
        entities(sc.entities);
        for(auto& q:sc.story.nodes)total+=sizeof(q)+q.text.size()+q.speaker.size();
        for(auto& n:sc.graph.nodes)total+=sizeof(n)+n.text.size();
        const auto& m=sc.space;
        const auto& t=m.terrain;
        total+=t.heights.capacity()*sizeof(float)+t.paint.capacity()+t.foliage.capacity()+t.mud.capacity()+t.patches.size()*64;
        for(auto* list:{&m.objects,&m.prototypes}){
            total+=list->capacity()*sizeof(Object3D);
            for(auto& o:*list){
                total+=o.name.size()+o.mesh.size()+o.clip.size()+o.brain.capacity()*sizeof(Branch3D);
                components(o.behaviors);
                for(auto& track:o.tracks)total+=sizeof(track)+track.layer.size()+
                    track.keys.capacity()*sizeof(BlendKey)+track.events.capacity()*sizeof(PoseEvent);
            }
        }
    };
    scene(change.active);entities(change.prefabs);
    total+=change.scenes.capacity()*sizeof(Scene);
    for(auto& sc:change.scenes)scene(sc);
    return total;
}
}
Snapshot Session::snapshot(std::string label) const {
    const auto& p=project;
    if(label.empty()){
        auto e=std::find_if(p.entities.begin(),p.entities.end(),[&](const Entity& t){return t.id==selection;});
        label=e!=p.entities.end()?"编辑 "+e->name:"编辑 "+p.sceneName;
    }
    Snapshot change;
    change.title=p.title;change.active=p;change.selection=selection;change.entry=p.entry;
    change.scenes=p.scenes;change.prefabs=p.prefabs;change.width=p.width;change.height=p.height;
    change.state=state_;change.label=std::move(label);
    auto releaseCaches=[](Scene& sc){sc.space.scenery.reset();sc.space.pages.reset();};
    releaseCaches(change.active);
    for(auto& sc:change.scenes)releaseCaches(sc);
    return change;
}

void Session::trimHistory(){
    constexpr std::size_t budget=128u*1024u*1024u;
    std::size_t retained=0;
    for(auto* stack:{&past_,&future_})for(auto& change:*stack)retained+=change.bytes;
    // Drop remote entries only. Keep one step even for an unusually large edit.
    while(past_.size()+future_.size()>64||(retained>budget&&past_.size()+future_.size()>1)){
        auto& stack=past_.size()>future_.size()?past_:future_;
        retained-=stack.front().bytes;stack.pop_front();
    }
}

void Session::trackAssetChanges(){
    // Some tools deliberately keep generated files on undo. Their independent
    // resource changes invalidate the old save point, even after a scene undo.
    if(trackedAssets_!=assetRevision){
        savedState_=~std::uint64_t{0};
        trackedAssets_=assetRevision;
    }
}
void Session::record(Snapshot change){
    trackAssetChanges();
    change.bytes=historyBytes(change);
    past_.push_back(std::move(change));future_.clear();trimHistory();
    state_=++revision_;dirty=true;
}
void Session::mark(std::string label){
    if(!running)record(snapshot(std::move(label)));
}
std::string Session::undoLabel(std::size_t offset) const {
    return offset<past_.size()?past_[past_.size()-1-offset].label:std::string{};
}
std::string Session::redoLabel(std::size_t offset) const {
    return offset<future_.size()?future_[future_.size()-1-offset].label:std::string{};
}
void Session::undo(bool redo){jumpHistory(redo?1:-1);}

bool Session::jumpHistory(int steps){
    if(running||steps< -int(past_.size())||steps>int(future_.size()))return false;
    if(!steps)return true;
    auto& from=steps>0?future_:past_;
    auto& to=steps>0?past_:future_;
    const int count=std::abs(steps);
    auto& assets=project.assets;
    bool changedAssets=false;
    // Preflight the whole jump so a later conflicting import cannot leave
    // half of a requested undo sequence applied.
    for(int i=0;i<count;++i)changedAssets|=!from[from.size()-1-i].assetName.empty();
    if(changedAssets){
        std::map<std::string,std::size_t> sizes;
        std::size_t bytes=0;
        for(auto& a:assets){sizes[a.name]=a.data.size();bytes+=a.data.size();}
        for(int i=0;i<count;++i){
            const auto& change=from[from.size()-1-i];
            if(change.assetName.empty())continue;
            auto it=sizes.find(change.assetName);
            if(change.detached){
                if(it!=sizes.end())return say(L"存在同名资源，无法恢复 "+wide(change.assetName),true);
                sizes[change.assetName]=change.detached->data.size();bytes+=change.detached->data.size();
                if(sizes.size()>4096||bytes>512u*1024u*1024u)return say(L"恢复后将超出资源上限",true);
            }else{
                if(it==sizes.end())return say(L"资源已更改，无法还原 "+wide(change.assetName),true);
                bytes-=it->second;sizes.erase(it);
            }
        }
    }
    trackAssetChanges();
    for(int n=0;n<count;++n){
        auto& change=from.back();
        if(change.detached){
            auto index=std::min(change.assetIndex,assets.size());
            assets.insert(assets.begin()+index,std::move(*change.detached));
            change.detached.reset();
        }else if(!change.assetName.empty()){
            auto it=std::find_if(assets.begin(),assets.end(),[&](const Asset& a){return a.name==change.assetName;});
            change.assetIndex=std::size_t(it-assets.begin());
            change.detached.emplace(std::move(*it));assets.erase(it);
        }
        std::swap(static_cast<Scene&>(project),change.active);
        std::swap(project.entry,change.entry);std::swap(project.title,change.title);
        std::swap(project.width,change.width);std::swap(project.height,change.height);
        std::swap(project.scenes,change.scenes);std::swap(project.prefabs,change.prefabs);
        std::swap(selection,change.selection);std::swap(state_,change.state);
        change.active.space.pages.reset();change.active.space.scenery.reset();
        for(auto& sc:change.scenes){sc.space.pages.reset();sc.space.scenery.reset();}
        change.bytes=historyBytes(change);
        to.push_back(std::move(change));from.pop_back();
    }
    if(changedAssets){
        trackedAssets_=++assetRevision;
        // Script files remain independent of the scene history. Existing
        // watches keep their stamps, restored scripts get checked on next poll.
        for(auto& a:assets)if(a.kind==Kind::Lua)stamps_.try_emplace(a.name);
    }
    ++revision_;dirty=state_!=savedState_;
    std::wstring result=steps>0?L"已重做  ":L"已撤销  ";
    result+=count==1?wide(to.back().label):std::to_wstring(count)+L" 步";
    trimHistory();
    return say(std::move(result));
}

void Session::markRecovered(){
    past_.clear();future_.clear();
    state_=++revision_;dirty=true;trackedAssets_=++assetRevision;
    exported.clear();readStamps();
}
namespace {
std::set<int> subtree(const std::vector<Entity>& nodes,int root) {
    std::vector<ParentLink> edges;
    if(!hierarchyOrder(nodes,edges).empty())return {};
    std::set<int> family{root};
    for(auto [p,c]:edges)
        if(family.contains(nodes[p].id))family.insert(nodes[c].id);
    return family;
}

bool validPose(const NodePose& t) {
    for(float x:{t.x,t.y,t.w,t.h,t.angle})if(!std::isfinite(x)||std::abs(x)>1e6f)return false;
    return t.w>0&&t.h>0;
}
}

int Session::nextId() const {
    std::set<int> used;
    for(const auto& e:project.entities)used.insert(e.id);
    int id=1;
    while(used.contains(id))++id;
    return id;
}

bool Session::reparent(int child,int parent) {
    auto* current=project.find(child);
    auto* owner=parent?project.find(parent):nullptr;
    if(running||!current||(parent&&!owner))return say(L"当前场景找不到该对象或父对象",true);
    if(current->parent==parent)return true;
    if(owner&&screenSpace(*current)!=screenSpace(*owner))
        return say(L"世界对象和屏幕 UI 不能互为父子",true);
    const auto family=subtree(project.entities,child);
    if(family.empty()||family.contains(parent))return say(L"不能将对象挂到自身或其后代",true);
    mark(parent?"设置父对象":"移至根层级");
    current->parent=parent;
    return say(wide(current->name)+(owner?L"  →  "+wide(owner->name):L" 已移至场景根节点"));
}

void Session::transform(int id,float x,float y,float w,float h,float angle) {
    auto* root=project.find(id);
    if(!root||running)return;
    const NodePose before(*root);
    NodePose after=before;
    after.x=x;after.y=y;after.w=w;after.h=h;after.angle=angle;
    if(!validPose(after)){say(L"对象尺寸和变换超出范围",true);return;}
    auto& list=project.entities;
    if(std::none_of(list.begin(),list.end(),[&](auto& e){return e.parent==id;})){
        after.apply(*root);
        return;
    }
    std::vector<ParentLink> edges;
    const auto error=hierarchyOrder(list,edges);
    if(!error.empty()){say(wide(error),true);return;}
    // Stage all poses before applying them. An invalid scale must not leave
    // just the first few descendants transformed.
    std::vector<NodePose> changed(list.size());
    changed[std::size_t(root-list.data())]=after;
    for(auto [p,c]:edges)if(changed[p].w>0){
        changed[c]=NodePose(list[c]);
        inheritPose(changed[c],NodePose(list[p]),changed[p]);
        if(!validPose(changed[c])){say(L"变换会使子对象超出有效范围",true);return;}
    }
    for(std::size_t i=0;i<list.size();++i)if(changed[i].w>0)changed[i].apply(list[i]);
}
bool Session::canAddEntities(std::size_t count,bool newScene) {
    // Check the serializer's entity limits before committing an undo entry.
    constexpr auto perScene=Project::entitiesPerScene;
    constexpr auto perProject=Project::entitiesPerProject;
    auto total=project.entities.size();
    if(count>perScene||(!newScene&&total>perScene-count))
        return say(L"每个场景最多包含 "+std::to_wstring(perScene)+L" 个对象",true);
    for(const auto& scene:project.scenes)total+=scene.entities.size();
    if(total>perProject-count)
        return say(L"项目中的所有场景合计最多包含 "+std::to_wstring(perProject)+L" 个对象",true);
    return true;
}
void Session::create(Shape shape) {
    if(running||!canAddEntities()) return;
    mark("添加"+utf8(kindName(shape)));
    Entity e;
    e.shape=shape;e.id=nextId();e.name=utf8(kindName(shape)+L" "+std::to_wstring(e.id));
    e.x=project.width*.5f;e.y=project.height*.5f;
    if(shape==Shape::Ship){e.control=e.collider=true;e.w=66;e.h=72;}
    if(shape==Shape::Star || shape==Shape::Gem){e.collider=e.pickup=true;e.color=0xffc454;e.w=e.h=41;}
    if(shape==Shape::Spikes){e.collider=e.hazard=true;e.color=0xff5868;e.w=e.h=52;}
    if(shape==Shape::Label){e.text="Hello Fuya";e.color=0xf5f8ff;e.w=245;e.h=38;}
    if(shape==Shape::Sprite){e.color=0xffffff;e.w=e.h=96;}
    if(shape==Shape::Panel){e.ui=true;e.w=260;e.h=140;e.color=0x162645;}
    if(shape==Shape::Button){e.ui=true;e.text="开始游戏";e.color=0x78f3db;e.w=206;e.h=56;}
    selection=e.id;
    project.entities.push_back(std::move(e));
    say(L"已添加"+kindName(shape));
}
void Session::duplicate() {
    const auto* source=selected();
    if(running||!source)return;
    auto& list=project.entities;
    const auto family=subtree(list,selection);
    if(family.empty()){say(L"层级关系无效",true);return;}
    if(!canAddEntities(family.size()))return;

    int bodies=0;
    std::set<int> used;
    for(const auto& e:list){
        used.insert(e.id);
        if(e.launcher&&family.contains(e.id)){say(L"弹射器不能重复放置",true);return;}
        if(e.rigid!=Rigid::Off)bodies+=family.contains(e.id)?2:1;
    }
    if(bodies>256){say(L"复制后刚体数量将超出上限",true);return;}
    std::map<int,int> copies;
    int next=1;
    for(int id:family){
        while(used.contains(next))++next;
        copies[id]=next++;
    }
    const auto dx=std::clamp(source->x+24,0.f,float(project.width))-source->x;
    const auto dy=std::clamp(source->y+24,0.f,float(project.height))-source->y;
    std::vector<Entity> staged;
    staged.reserve(family.size());
    for(auto& item:list)if(family.contains(item.id)){
        auto& copy=staged.emplace_back(item);
        copy.id=copies.at(copy.id);
        if(family.contains(copy.parent))copy.parent=copies.at(copy.parent);
        prefab3d::remapTargets(copy,copies,true);
        copy.name+=" "+std::to_string(copy.id);
        if(!prefab3d::rebaseEntity(copy,copy.x+dx,copy.y+dy,copy.angle)){
            say(L"复制后关节锚点超出范围",true);return;
        }
    }
    mark("复制 "+source->name);
    list.reserve(list.size()+staged.size());
    for(auto& copy:staged)list.push_back(std::move(copy));
    selection=copies.at(selection);
    say(L"已复制 "+std::to_wstring(family.size())+L" 个对象");
}
void Session::move(Vec2 delta) {
    if(auto e=selected();e&&!running)
        transform(e->id,std::clamp(e->x+delta.x,0.f,float(project.width)),
                  std::clamp(e->y+delta.y,0.f,float(project.height)),e->w,e->h,e->angle);
}
void Session::order(int d) {
    auto& list=project.entities;
    if(running||!selected()) return;
    int i=int(selected()-list.data());
    if(i+d>=0&&i+d<int(list.size())) {mark(d<0?"上移对象":"下移对象");std::swap(list[i],list[i+d]);}
}
void Session::remove() {
    if(running||!selected())return;
    const auto parent=selected()->parent;
    const auto family=subtree(project.entities,selection);
    if(family.empty()){say(L"层级关系无效",true);return;}
    mark("删除 "+selected()->name);
    std::erase_if(project.entities,[&](auto& e){return family.contains(e.id);});
    std::map<int,int> removed;
    for(int id:family)removed.emplace(id,INT_MAX);
    for(auto& object:project.entities)prefab3d::remapTargets(object,removed,true);
    selection=parent?parent:project.entities.empty()?0:project.entities.back().id;
    say(L"已移除 "+std::to_wstring(family.size())+L" 个对象，可按 Ctrl+Z 撤销");
}
void Session::bind(std::string_view name) {
    if(running) return;
    const auto a=project.asset(name);
    if(!a) return;
    if(a->kind==Kind::Mesh){say(L"在 3D 场景中添加或拖入模型",true);return;}
    const bool created=!selected()&&a->kind==Kind::Image;
    if(created){
        create(Shape::Sprite);
        if(failed)return;
    }
    auto e=selected();
    if(!e){say(L"先选择一个场景对象，再绑定资源",true);return;}
    if(!created)mark("绑定资源 "+a->name);
    if(a->kind==Kind::Image){e->ui=screenSpace(*e);e->image=a->name;e->shape=Shape::Sprite;e->color=0xffffff;}
    if(a->kind==Kind::Audio) e->sound=a->name;
    if(a->kind==Kind::Lua) e->script=a->name;
    say(L"已绑定  "+wide(a->name)+L"  →  "+wide(e->name));
}
bool Session::removeResource(std::size_t i) {
    if(running || i>=project.assets.size()) return false;
    const auto name=project.assets[i].name;
    auto uses=[&](const auto& list){return std::any_of(list.begin(),list.end(),[&](const Entity& e){
        return e.script==name||e.image==name||e.sound==name||usesComponentAsset(e.behaviors,name);});};
    auto linked=[&](const Scene& scene){
        const auto& terrain=scene.space.terrain;
        if(terrain.grass==name||terrain.rock==name||scene.space.frontier.canopy==name)return true;
        for(auto* list:{&scene.space.objects,&scene.space.prototypes})for(auto& o:*list)
            if(usesComponentAsset(o.behaviors,name))return true;
        for(auto* list:{&scene.space.objects,&scene.space.prototypes})for(auto& o:*list)for(auto& track:o.tracks)for(auto& event:track.events)
            if(event.sound==name)return true;
        for(auto* list:{&scene.space.objects,&scene.space.prototypes})for(auto& o:*list)
            if(o.mesh==name||o.body.source==name||o.albedoMap==name||o.normalMap==name||o.aoMap==name||
               o.metalRoughMap==name||o.emissiveMap==name)return true;
        for(auto& sound:graphSounds(scene.graph))if(sound==name)return true;
        return uses(scene.entities);
    };
    if(linked(project)||uses(project.prefabs)||std::any_of(project.scenes.begin(),project.scenes.end(),
       linked))
        return say(L"此资源在场景或预制体中仍有引用，请先解除绑定",true);
    auto change=snapshot("移除资源 "+name);
    change.assetName=name;change.assetIndex=i;
    change.detached.emplace(std::move(project.assets[i]));
    project.assets.erase(project.assets.begin()+i);
    record(std::move(change));
    trackedAssets_=++assetRevision;
    return say(L"已从项目移除，磁盘文件保留");
}
bool Session::addResource(const fs::path& src) {
    if(running) return say(L"停止试玩后再导入资源",true);
    std::string err;
    if(!importAsset(project,src,err)) return say(wide(err),true);
    auto change=snapshot("导入资源 "+project.assets.back().name);
    change.assetName=project.assets.back().name;change.assetIndex=project.assets.size()-1;
    record(std::move(change));
    trackedAssets_=++assetRevision;
    return say(L"已导入 "+src.filename().wstring());
}
void Session::initDocument(const fs::path& file) {
    document=file;past_.clear();future_.clear();
    dirty=running=paused=false;
    selection=project.entities.empty()?0:project.entities[0].id;
    reloads=0; exported.clear();trackedAssets_=++assetRevision;
    savedState_=state_=++revision_;
    readStamps();
}
void Session::readStamps() {
    stamps_.clear();
    for(const auto& a:project.assets) if(a.kind==Kind::Lua)
        stamps_[a.name]=stamp(document.parent_path()/L"assets"/wide(a.name));
}
bool Session::save() {
    std::string err;
    if(!saveProject(project,document,err)) return say(L"保存失败  "+wide(err),true);
    readStamps();
    trackedAssets_=assetRevision;savedState_=state_;
    dirty=false;return say(L"已保存  "+document.filename().wstring());
}
bool Session::open(const fs::path& file) {
    std::string err;Project p;
    if(!loadProject(p,file,err)) return say(wide(err),true);
    project=std::move(p);initDocument(file);
    return say(L"已打开  "+file.filename().wstring());
}
bool Session::fresh(const fs::path& file,bool makeSample) {
    if(fs::exists(file)) return say(L"项目已存在，请选择其他名称",true);
    std::error_code ec;
    fs::create_directories(file.parent_path(),ec);
    if(ec) return say(L"无法创建项目目录",true);
    Session fresh;
    fresh.project.title=utf8(file.stem().wstring());fresh.project.sceneName="场景 1";
    if(makeSample) fresh.sample();
    std::string err;
    if(!saveProject(fresh.project,file,err)) return say(wide(err),true);
    project=std::move(fresh.project);
    initDocument(file);
    return say(L"已创建项目  "+file.stem().wstring());
}

bool Session::attachBehavior(int objectId,const std::string& script){
    auto& m=project.space;
    auto* target=m.find(objectId);
    auto* asset=project.asset(script);
    if(running||!m.enabled||m.adventure||!target||!asset||asset->kind!=Kind::Lua)
        return say(L"请选择普通 3D 场景中的对象和 Lua 脚本",true);
    if(target->behaviors.size()>=16)return say(L"每个对象最多挂载 16 个脚本组件",true);
    mark("添加脚本组件 "+script);
    m.scripted=true;
    target->behaviors.push_back({script,true,{}});
    return say(L"已挂载 "+wide(script)+L"  ·  自由脚本模式");
}

bool Session::newBehavior(int objectId){
    auto& m=project.space;
    auto* target=m.find(objectId);
    if(running||!m.enabled||m.adventure||!target)return say(L"请先选择普通 3D 场景中的对象",true);
    if(target->behaviors.size()>=16)return say(L"每个对象最多挂载 16 个脚本组件",true);
    std::string key="rotate.lua";
    for(int i=2;project.asset(key)||fs::exists(document.parent_path()/"assets"/key);++i)
        key="rotate"+std::to_string(i)+".lua";
    constexpr auto source=R"lua(-- 在检查器中为每个实例单独设置 speed，单位为度 / 秒。
function update(self, dt)
    local obj = get3d(self.id)
    if not obj then return end
    local angle = (obj.ry + param("speed", 50) * dt) % 360
    set3d(self.id, { ry = angle })
end
)lua";
    auto change=snapshot("新建脚本组件 "+key);
    change.assetName=key;change.assetIndex=project.assets.size();
    const bool previous=m.scripted;
    m.scripted=true;
    target->behaviors.push_back({key,true,{{"speed",50.0}}});
    project.assets.push_back({key,Kind::Lua,source});
    std::string error;
    if(!saveProject(project,document,error)){
        project.assets.pop_back();target->behaviors.pop_back();m.scripted=previous;
        return say(L"保存失败  "+wide(error),true);
    }
    record(std::move(change));
    trackedAssets_=++assetRevision;readStamps();
    savedState_=state_;dirty=false;
    return say(L"已创建并挂载 "+wide(key)+L"  ·  自由脚本模式");
}

bool Session::newScript() {
    if(running || !selected()) return say(L"请先停止预览，并选择要挂载脚本的对象",true);
    std::string key="motion.lua";
    for(int i=2;project.asset(key)||fs::exists(document.parent_path()/"assets"/key);++i)
        key="motion"+std::to_string(i)+".lua";
    const char* rotation=
        "-- 修改转速后按 Ctrl+S，预览中的对象会立即变化\n"
        "function update(self, dt)\n"
        "    self.angle = (self.angle + 50 * dt) % 360\n"
        "end\n";
    const char* diary=R"lua(-- 保存字段，顶层在载入时可直接读取。按 F2 存档，F3 恢复。
local data = fuya.state
data.cells = data.cells or {}
data.visits = data.visits or 0
function update(self, dt)
    if not player_x then return end
    local tile = math.floor(player_x / 32) .. "," .. math.floor(player_z / 32)
    if not data.cells[tile] then
        data.cells[tile] = true
        data.visits = data.visits + 1
    end
    self.text = "已探索 " .. data.visits .. " 个分区"
end
)lua";
    auto change=snapshot("新建脚本 "+key);
    change.assetName=key;change.assetIndex=project.assets.size();
    project.assets.push_back({key,Kind::Lua,project.space.adventure?diary:rotation});
    auto previous=selected()->script;
    selected()->script=key;
    std::string error;
    if(!saveProject(project,document,error)){
        selected()->script=previous;project.assets.pop_back();
        return say(L"保存失败  "+wide(error),true);
    }
    record(std::move(change));
    trackedAssets_=++assetRevision;readStamps();
    savedState_=state_;dirty=false;
    return say(L"已创建并绑定脚本  "+wide(key));
}

bool Session::editScript(std::string name,std::string code,bool external) {
    auto a=std::find_if(project.assets.begin(),project.assets.end(),[&](auto& x){
        return x.kind==Kind::Lua && x.name==name;
    });
    if(a==project.assets.end()) return say(L"找不到对应的脚本",true);
    if(code.empty()||code.size()>1048576 || wide(code).empty() || code.find('\0')!=code.npos)
        return say(L"脚本必须为非空 UTF-8 文本，大小不超过 1 MiB",true);
    const auto path=document.parent_path()/L"assets"/wide(name);
    if(!external && !fs::exists(path) && !save()) return false;
    std::string err;
    Game probe;
    std::swap(a->data,code);
    if(!(running?game.reload(project,err):probe.start(project,err))) {
        std::swap(a->data,code);
        return say(L"未应用  "+wide(err),true);
    }
    if(!external && !writeText(path,a->data)) {
        std::swap(a->data,code);
        if(running) game.reload(project,err);
        return say(L"写入失败，已恢复上一版",true);
    }
    stamps_[name]=stamp(path);
    ++reloads;++revision_;
    if(running)relayConsole();
    return say((running?L"已热更新  ":L"已保存  ")+wide(name)+L"  ·  "+std::to_wstring(reloads));
}
void Session::watch() {
    for(const auto& a:project.assets) if(a.kind==Kind::Lua) {
        const auto path=document.parent_path()/L"assets"/wide(a.name);
        auto it=stamps_.find(a.name);
        if(it==stamps_.end()) continue;
        const auto current=stamp(path);
        if(it->second==current) continue;
        it->second=current;
        try {
            auto code=readScript(path);
            if(code!=a.data) editScript(a.name,std::move(code),true);
        } catch(const std::exception& e) {say(wide(e.what()),true);}
    }
}
bool Session::build(const fs::path& player) {
    watch();
    std::string err;
    const auto* first=project.scene(project.entry);
    if(!first||(first->entities.empty()&&(!first->space.enabled||first->space.objects.empty()))) return say(L"请在入口场景添加对象",true);
    Game probe;
    if(!probe.start(project,err)) return say(wide(err),true);
    if(!save()) return false;
    const auto target=document.parent_path()/L"Build"/(document.stem().wstring()+L".exe");
    if(!exportGame(project,player,target,err)) return say(wide(err),true);
    exported=target;
    return say(L"已导出单文件游戏  "+target.wstring());
}
bool Session::play(bool fromCurrent) {
    watch();
    std::string error;
    if(!game.start(project,error,fromCurrent)) return say(wide(error),true);
    game.saveFolder(document.empty()?fs::path{}:document.parent_path()/".codex"/"saves"/document.stem());
    game.debugLogic();
    driveEdit={};comparison.reset();
    running=true;paused=false;
    consoleTicks_=consoleLines_=0;
    relayConsole();
    const auto* start=project.scene(game.world().sceneId);
    return say(L"开始运行  "+wide(start?start->sceneName:project.sceneName));
}
void Session::stop() {
    game.stop();
    driveEdit={};comparison.reset();
    running=paused=false;
    say(L"已停止运行");
}
void Session::relayConsole() {
    if(!logSink)return;
    for(const auto& event:game.world().console){
        if(consoleLines_>=64){
            if(consoleLines_==64){
                notifyLog(L"[警告] 运行输出过于频繁，已暂时省略后续消息",false);
                ++consoleLines_;
            }
            break;
        }
        ++consoleLines_;
        auto line=wide(event.text);
        if(line.empty())line=L"无法显示非 UTF-8 消息";
        if(line.starts_with(L"[Graph] "))notifyLog(line,false);
        else notifyLog((event.warning?L"[警告] [Lua] ":L"[Lua] ")+line,false);
    }
}
namespace {
template<class Object>
auto* poweredVehicle(Object& car){
    using Ptr=decltype(&car.behaviors.front());
    for(auto& component:car.behaviors)
        if(component.kind==ComponentKind::Vehicle&&component.enabled&&component.value("drivetrain"))return &component;
    return Ptr{};
}
bool copyTuning(Object3D& target,const Object3D& source){
    auto* dst=poweredVehicle(target);
    const auto* src=poweredVehicle(source);
    if(!dst||!src)return false;
    for(auto key:driveParameters)dst->params[key.key]=src->value(key.key,key.fallback);
    return true;
}
}

bool Session::commitDrive(int id){
    const auto& world=game.world();
    if(!running||driveEdit.owner||world.sceneId!=project.sceneId||game.history().pending>=0)return false;
    auto* dst=project.space.find(id);
    const auto* src=world.space.find(id);
    if(!dst||!src)return false;
    Object3D tuned=*dst;
    if(!copyTuning(tuned,*src))return false;
    if(tuned.behaviors==dst->behaviors)return say(L"参数与工程一致");
    record(snapshot("保留试驾调校"));
    dst->behaviors=std::move(tuned.behaviors);
    return say(L"已写回车辆参数，停止后可撤销");
}

bool Session::compareDrive(int id){
    if(!running||driveEdit.owner||game.world().sceneId!=project.sceneId)return false;
    auto run=std::make_unique<DriveComparison>();
    run->controls=game.driveInputs();
    if(run->controls.empty())return say(L"请从场景起点重新试驾，使用完整的无脚本记录",true);
    run->owner=id;run->scene=project.sceneId;
    // Compare the current tuning on identical initial terrain and driver inputs.
    // Neither trial owns a save folder or advances the editor world.
    auto setup=project;
    auto* dst=setup.space.find(id);
    const auto* src=game.world().space.find(id);
    if(!src||!dst||!copyTuning(*dst,*src))return false;
    auto* vehicle=poweredVehicle(*dst);
    for(int lane=0;lane<2;++lane){
        vehicle->params["diffLock"]=lane;
        auto& trial=run->trials[lane];
        trial=std::make_unique<Game>();
        std::string error;
        if(!trial->start(setup,error,true))return say(wide(error),true);
        run->values[lane].origin=run->values[lane].last=dst->pos;
    }
    comparison=std::move(run);
    return true;
}

void Session::advanceComparison(){
    if(!comparison||!comparison->trials[0])return;
    auto& run=*comparison;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(4);
    do{
        Pad sample=run.controls[run.frame];
        sample.toggleLock=false;
        if(sample.adjustment.owner==run.owner&&(sample.adjustment.field>=0||sample.adjustment.value<=1))
            sample.adjustment={};
        for(int lane=0;lane<2;++lane){
            auto& trial=*run.trials[lane];
            trial.tick(1.f/120,sample);
            const auto& world=trial.world();
            auto* car=world.space.find(run.owner);
            if(!trial.error().empty()||world.sceneId!=run.scene||world.phase!=Phase::Playing||
               !car||!car->visible||!car->drive.initialized||car->drive.locked!=bool(lane)){
                comparison.reset();
                say(L"场景结束、车辆丢失或逻辑修改了差速锁，已取消对照",true);
                return;
            }
            auto& m=run.values[lane];
            auto range=[&](V3 p){return std::hypot(p.x-car->pos.x,p.z-car->pos.z);};
            m.distance+=range(m.last);m.displacement=range(m.origin);m.last=car->pos;
            for(auto& wheel:car->wheels)if(wheel.support){
                m.slip+=std::abs(wheel.longitudinalSlip);++m.contacts;
            }
            m.damage=std::max({car->drive.engine,car->drive.suspension,car->drive.steering});
            if(run.frame+1==run.controls.size()){
                for(float rut:world.space.terrain.rut)m.rut=std::max(m.rut,rut);
                m.slip/=float(std::max(1,m.contacts));
            }
        }
        if(++run.frame==run.controls.size()){
            for(auto& trial:run.trials)trial.reset();
            return;
        }
    }while(std::chrono::steady_clock::now()<deadline);
}

bool Session::step(const Pad& input) {
    if(!running || paused) return false;
    Pad sample=input;
    if(driveEdit.owner){sample.adjustment=driveEdit;driveEdit={};}
    game.tick(1.f/120,sample);
    if(game.logicPaused())paused=true;
    relayConsole();
    if(++consoleTicks_==120)consoleTicks_=consoleLines_=0;
    if(!game.error().empty()&&!failed) say(wide(game.error()),true);
    return true;
}

void Session::sample() {
    project.stars=project.hud=true; project.background=0x081735;
    project.goal=5;project.lives=3;
    project.assets.push_back({"pickup.wav",Kind::Audio,blip()});
    project.assets.push_back({"orbit.lua",Kind::Lua,
        "-- 每个刺球沿自己的轨道移动。修改 95 后保存即可热更新。\n"
        "function update(self, dt)\n"
        "    local speed = 95\n"
        "    self.angle = (self.angle + speed * dt) % 360\n"
        "    self.x = self.x + 52 * math.cos(time * 1.8 + self.id) * dt\n"
        "end\n"});
    create(Shape::Ship);
    selected()->name="巡航飞船"; selected()->y=431;selected()->speed=325;
    int i=0;
    for(Vec2 p:{Vec2{121,206},{310,126},{510,242},{740,124},{845,350}}) {
        create(Shape::Gem);
        auto& e=*selected();
        e.x=p.x;e.y=p.y;e.name="星核 0"+std::to_string(++i);e.sound="pickup.wav";
    }
    i=0;
    for(Vec2 p:{Vec2{265,333},{481,110},{724,286}}) {
        create(Shape::Spikes);
        auto& e=*selected();
        e.x=p.x;e.y=p.y;e.name="巡逻刺球 0"+std::to_string(++i);e.script="orbit.lua";
    }
    selection=1;
}

std::vector<const Scene*> Session::orderedScenes() const {
    std::vector<const Scene*> list{&project};
    for(auto& scene:project.scenes) list.push_back(&scene);
    std::sort(list.begin(),list.end(),[](auto a,auto b){return a->sceneId<b->sceneId;});
    return list;
}

bool Session::selectScene(int id) {
    if(running||!project.activate(id)) return false;
    selection=0;
    return say(L"正在编辑  "+wide(project.sceneName));
}

bool Session::addScene(std::string name,bool copy) {
    if(running||name.empty()||project.scenes.size()>=63) return say(L"名称不能为空，每个项目最多 64 个场景",true);
    int id=1;
    for(const Scene* scene:orderedScenes()) {
        if(scene->sceneName==name) return say(L"请换一个不重复的场景名",true);
        if(scene->sceneId>=id && scene->sceneId<2147483646) id=scene->sceneId+1;
    }
    if(project.scene(id)) {id=1;while(project.scene(id))++id;}
    if(copy&&!canAddEntities(project.entities.size(),true))return false;
    mark((copy?"复制场景 ":"新建场景 ")+name);
    Scene fresh;
    fresh.space.enabled=project.space.enabled;
    if(project.space.scripted){
        fresh.space.scripted=true;fresh.hud=false;fresh.goal=0;
        fresh.space.camera={{0,.5f,0},-25,22,6.4f,48,false};
    }
    if(project.space.adventure){
        fresh.space.adventure=true;fresh.space.camera={{0,.52f,0},0,15,5.15f,56,true};
        fresh.space.speed=5.5f;fresh.space.jump=8.25f;fresh.hud=true;
    }
    if(copy) fresh=static_cast<const Scene&>(project);
    fresh.sceneId=id;fresh.sceneName=std::move(name);
    project.scenes.push_back(std::move(fresh));
    return selectScene(id);
}

bool Session::removeScene() {
    if(running||project.scenes.empty()) return say(L"至少保留一个场景",true);
    const int id=project.sceneId;
    auto jumps=[&](const LogicGraph& graph){
        return std::any_of(graph.nodes.begin(),graph.nodes.end(),[&](const auto& node){
            return node.op==LogicOp::SwitchScene&&double(node.value)==id;
        });
    };
    auto buttonTargets=[&](const std::vector<Entity>& list){
        return std::any_of(list.begin(),list.end(),[&](const Entity& e){return e.target==id;});
    };
    auto refers=[&](const auto& list){
        for(const auto& item:list){
            for(const auto& component:item.behaviors){
                if(jumps(component.logic))return true;
                for(const auto& fn:component.functions)if(jumps(fn.graph))return true;
            }
        }
        return false;
    };
    if(project.entry==id) return say(L"请先将其他场景设为入口",true);
    if(buttonTargets(project.prefabs)||refers(project.prefabs))return say(L"预制体还引用了此场景，请先修改跳转",true);
    for(auto& scene:project.scenes)
        if(scene.onWin==id||scene.onLose==id||buttonTargets(scene.entities)||refers(scene.entities)||
           refers(scene.space.objects)||refers(scene.space.prototypes))
            return say(L"请先移除「"+wide(scene.sceneName)+L"」中的场景跳转",true);
    mark("移除场景 "+project.sceneName);
    project.activate(project.entry);
    std::erase_if(project.scenes,[&](auto& sc){return sc.sceneId==id;});
    selection=0;
    return say(L"已移除场景，可按 Ctrl+Z 撤销");
}
bool Session::makePrefab(std::string name) {
    auto* source=selected();
    if(running||!source) return say(L"请先选择要复用的场景对象",true);
    auto& lib=project.prefabs;
    if(name.empty()||lib.size()>=512) return say(L"名称不能为空，每个项目最多 512 个预制体",true);
    int id=1;
    for(auto& v:lib) if(v.name==name) return say(L"预制体名称已存在",true);
    while(std::any_of(lib.begin(),lib.end(),[&](auto& v){return v.id==id;}))++id;
    mark("创建预制体 "+name);
    Entity model=*source;
    model.id=id;model.prefab=0;model.parent=0;model.name=std::move(name);
    prefab3d::remapTargets(model,{{source->id,id}});
    lib.push_back(std::move(model));
    source->prefab=id;
    return say(L"已创建预制体");
}
bool Session::placePrefab(int id) {
    if(running) return false;
    for(auto& v:project.prefabs) if(v.id==id) {
        if(!canAddEntities())return false;
        if(v.rigid!=Rigid::Off&&std::count_if(project.entities.begin(),project.entities.end(),
           [](auto& e){return e.rigid!=Rigid::Off;})>=256)return say(L"刚体已达上限",true);
        if(v.launcher&&std::any_of(project.entities.begin(),project.entities.end(),
           [](auto& obj){return obj.launcher;}))return say(L"已存在弹射器",true);
        Entity item=v;item.id=nextId();item.prefab=id;item.parent=0;
        prefab3d::remapTargets(item,{{id,item.id}});
        item.name+=" "+std::to_string(item.id);
        if(!prefab3d::rebaseEntity(item,project.width*.5f,project.height*.5f,item.angle))
            return say(L"放置后关节锚点超出范围",true);
        mark("放置预制体 "+v.name);
        selection=item.id;
        project.entities.push_back(std::move(item));
        return say(L"已放置预制体实例");
    }
    return say(L"未找到预制体",true);
}

bool Session::syncPrefab(bool revert) {
    auto* source=selected();
    if(running||!source||!source->prefab)return say(L"请先选中一个预制体实例",true);
    for(auto& v:project.prefabs) if(v.id==source->prefab) {
        const auto& model=revert?v:*source;
        for(auto* scene:orderedScenes()){
            int bodies=0,launchers=0;
            bool layerChange=false;
            auto updated=[&](const Entity& e){return revert?&e==source:e.prefab==v.id;};
            for(const auto& e:scene->entities){
                const auto& next=updated(e)?model:e;
                bodies+=next.rigid!=Rigid::Off;
                launchers+=next.launcher;
                layerChange|=screenSpace(next)!=screenSpace(e);
            }
            if(bodies>256||launchers>1)return say(L"同步后将超出刚体或弹射器数量限制",true);
            if(layerChange){
                auto test=scene->entities;
                for(std::size_t i=0;i<test.size();++i)if(updated(scene->entities[i])){
                    test[i].shape=model.shape;test[i].ui=model.ui;
                }
                std::vector<ParentLink> edges;
                if(!hierarchyOrder(test,edges).empty())return say(L"同步会使父子对象跨越屏幕和世界空间",true);
            }
        }
        Entity definition=model;
        definition.name=v.name;definition.id=v.id;definition.prefab=0;definition.parent=0;
        if(!revert)prefab3d::remapTargets(definition,{{source->id,v.id}});
        std::vector<std::pair<Entity*,Entity>> changes;
        auto stage=[&](Scene& scene){
            for(auto& to:scene.entities){
                if(to.prefab!=v.id||(revert && &to!=source))continue;
                auto& next=changes.emplace_back(&to,definition).second;
                next.prefab=to.prefab;next.name=to.name;next.id=to.id;next.parent=to.parent;
                prefab3d::remapTargets(next,{{v.id,to.id}});
                if(!prefab3d::rebaseEntity(next,to.x,to.y,to.angle))return false;
                next.visible=to.visible;
            }
            return true;
        };
        if(!stage(project)||!std::all_of(project.scenes.begin(),project.scenes.end(),stage))
            return say(L"同步后关节锚点超出范围",true);
        mark(revert?"还原实例":"同步预制体");
        if(!revert)v=std::move(definition);
        for(auto& [to,next]:changes)*to=std::move(next);
        return say(revert?L"已还原当前实例的组件":L"已同步至全部场景，保留实例的位置、朝向、可见性和名称");
    }
    return say(L"预制体不存在",true);
}
bool Session::removePrefab(int id) {
    auto& lib=project.prefabs;
    if(running||std::none_of(lib.begin(),lib.end(),[&](auto& v){return v.id==id;}))return false;
    mark("移除预制体");
    std::erase_if(lib,[&](auto& v){return v.id==id;});
    for(auto& e:project.entities) if(e.prefab==id)e.prefab=0;
    for(auto& scene:project.scenes) for(auto& e:scene.entities) if(e.prefab==id)e.prefab=0;
    return say(L"已移除模板，原实例已保留为普通对象");
}

bool Session::keyframe(Keyframe value,bool erase,bool record) {
    auto e=selected();
    if(running||!e||e->motion!=Motion::Keys)return false;
    if(!(value.t>=0&&value.t<=1&&std::abs(value.dx)<=65535&&std::abs(value.dy)<=65535&&
         std::abs(value.angle)<=3600&&value.scale>=.05f&&value.scale<=10))
        return say(L"位移最多 65535，旋转最多 ±3600°，缩放范围 0.05–10",true);
    auto& keys=e->keys;
    auto it=std::find_if(keys.begin(),keys.end(),[&](auto& k){return std::abs(k.t-value.t)<.0001f;});
    if(erase&&it==keys.end())return say(L"请先在时间轴上选中一个关键帧",true);
    if(!erase&&it==keys.end()&&keys.size()>=64)return say(L"每个轨道最多 64 个关键帧",true);
    if(record)mark(erase?"删除关键帧":"写入关键帧");
    if(erase)keys.erase(it);
    else if(it!=keys.end()){value.t=it->t;*it=value;}
    else keys.insert(std::lower_bound(keys.begin(),keys.end(),value.t,
        [](auto& k,float t){return k.t<t;}),value);
    return say(erase?L"已删除当前帧":L"已写入关键帧");
}

// A normal, editable project. The runtime has no knowledge of the story,
// route, victory rules or any of the art and control positions below.
bool Session::adventure(const fs::path& file) {
    if(fs::exists(file))return say(L"项目已存在，请换一个名称",true);
    Project p;
    p.title=utf8(file.stem().wstring());p.sceneName="开始菜单";
    p.assets.push_back({"pickup.wav",Kind::Audio,blip()});
    p.assets.push_back({"fly.lua",Kind::Lua,
        "-- 飞船随航向转动。在试玩中保存即可看到变化。\n"
        "function update(self, dt)\n"
        "    if key('right') then self.angle = 90\n"
        "    elseif key('left') then self.angle = -90\n"
        "    elseif key('up') then self.angle = 0\n"
        "    elseif key('down') then self.angle = 180 end\n"
        "end\n"});
    auto object=[](Scene& sc,Shape shape,std::string name,float x,float y,float w,float h,
                   unsigned tint,std::string caption="")->Entity&{
        const int id=int(sc.entities.size())+1;
        auto& e=sc.entities.emplace_back();
        e.id=id;e.name=std::move(name);e.x=x;e.y=y;e.w=w;e.h=h;e.shape=shape;e.color=tint;
        e.ui=shape==Shape::Label||shape==Shape::Button||shape==Shape::Panel;
        e.text=std::move(caption);return e;
    };
    const auto backdrop=[](Scene& sc){sc.cinematic=sc.stars=true;sc.background=0x10152f;sc.lives=0;};
    const auto cover=[&](Scene& sc) {
        backdrop(sc);
        auto& ship=object(sc,Shape::Ship,"信使号",688,265,157,181,0x65ffdf);
        ship.angle=26;ship.motion=Motion::Bob;ship.amount=9;ship.period=4;
        auto& spark=object(sc,Shape::Star,"引航星",807,133,35,35,0xffd688);
        spark.motion=Motion::Keys;spark.period=5;
        spark.keys={{0,0,0,0,1},{.28f,38,-27,50,.72f},{.61f,3,-50,112,1.08f},
                    {.82f,-32,-19,162,.87f},{1,0,0,216,1}};
    };
    auto start=[&](Scene& sc,std::string title,float x,float y,int dest,bool secondary=false) {
        auto& b=object(sc,Shape::Button,title,x,y,secondary?149.f:199.f,55,
                       secondary?0x233653:0x78f3db,title);
        b.target=dest;b.resetRun=true;
    };
    cover(p);
    object(p,Shape::Panel,"航线徽标",185,97,193,31,0x173553,"S T A R T I D E    /    0 1");
    object(p,Shape::Label,"游戏标题",232,182,325,100,0xf5faff,"星潮信使");
    object(p,Shape::Label,"任务说明",245,260,347,32,0xcddefb,"穿越两片星云，收集六枚星核");
    start(p,"开始航行",185,348,2);
    object(p,Shape::Label,"操作提示",227,447,305,25,0x9eb5d4,"WASD  /  方向键移动     ·     回车启航");
    // Each instance is persisted, including local placement and name.
    Entity pilot;pilot.shape=Shape::Ship;pilot.id=1;pilot.name="信使号";
    pilot.control=pilot.collider=true;pilot.script="fly.lua";pilot.w=44;pilot.h=51;pilot.speed=235;
    Entity gem;gem.shape=Shape::Gem;gem.id=2;gem.name="星核";gem.w=gem.h=32;gem.color=0xffce67;
    gem.pickup=gem.collider=true;gem.sound="pickup.wav";gem.motion=Motion::Pulse;gem.amount=11;gem.period=1.6f;
    Entity mine;mine.shape=Shape::Spikes;mine.id=3;mine.name="脉冲雷";mine.color=0xff526d;
    mine.w=mine.h=42;mine.collider=mine.hazard=true;mine.motion=Motion::Spin;mine.amount=360;mine.period=4;
    p.prefabs={pilot,gem,mine};
    for(int id:{2,3}) {
        auto& level=p.scenes.emplace_back();
        const bool first=id==2;
        backdrop(level);level.sceneId=id;level.sceneName=first?"蓝湾航道":"暮光跃迁";
        level.hud=true;level.background=first?0x091a33:0x211332;
        level.goal=3;level.lives=2;level.onWin=first?3:4;level.onLose=5;
        level.follow=true;level.zoom=first?1.22f:1.16f;
        auto place=[&](int model,float x,float y)->Entity&{
            auto& e=level.entities.emplace_back(p.prefabs[model-1]);
            e.id=int(level.entities.size());e.x=x;e.y=y;e.prefab=model;
            if(model!=1)e.name+=" "+std::to_string(e.id-1);
            return e;
        };
        if(first) {
            place(1,115,270).angle=90;
            for(float x:{264.f,526.f,852.f})place(2,x,270);
            for(auto [x,y]:{Vec2{115,105},{300,380},{412,166},{574,101},{698,375},{821,156},{157,451}})place(3,x,y);
            auto& a=place(3,390,336);a.motion=Motion::Bob;a.amount=79;a.period=3.8f;
            auto& b=place(3,707,180);b.motion=Motion::Bob;b.amount=114;b.period=3.6f;
        } else {
            place(1,480,472);
            place(2,245,450);place(2,245,167);place(2,720,167);
            for(auto [x,y]:{Vec2{137,253},{320,357},{352,232},{663,386},{675,258},{545,104},{813,187}})place(3,x,y);
            auto& a=place(3,365,305);a.motion=Motion::Slide;a.amount=137;a.period=4.8f;
            auto& b=place(3,552,257);b.motion=Motion::Bob;b.amount=123;b.period=3.6f;
        }
        object(level,Shape::Panel,"关卡名称",480,32,225,35,0x152640,
               first?"01   /   蓝湾航道":"02   /   暮光跃迁");
        object(level,Shape::Panel,"导航提示",480,508,328,34,0x152640,
               first?"向右收集星核    ·    避开红色脉冲雷":"先向左绕过雷区    ·    收集三枚星核");
    }
    for(int id:{4,5}) {
        auto& result=p.scenes.emplace_back();const bool won=id==4;
        result.sceneId=id;result.sceneName=won?"胜利结算":"失败结算";
        cover(result);
        object(result,Shape::Panel,"任务状态",178,90,189,33,0x173553,won?"MISSION   CLEAR":"SIGNAL   LOST");
        object(result,Shape::Label,"结算标题",229,171,321,91,won?0x88ffdb:0xff93a5,won?"投递成功":"航行中断");
        object(result,Shape::Label,"累计星核",207,257,260,40,0xffda8b,"已收集   {score}  /  6   星核");
        object(result,Shape::Label,"累计用时",215,306,262,32,0xd2e4ff,"本次航行用时  {time} 秒");
        start(result,won?"再次启航":"重新挑战",186,399,2);
        start(result,"返回菜单",377,399,1,true);
    }
    std::string err;
    std::error_code ec;fs::create_directories(file.parent_path(),ec);
    if(ec||!saveProject(p,file,err))return say(L"示例保存失败  "+wide(err),true);
    project=std::move(p);initDocument(file);selection=0;
    return say(L"已创建项目  "+file.stem().wstring());
}
} // namespace studio
