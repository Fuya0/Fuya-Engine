#include "library.hpp"
#include "surface_tiles.hpp"
#include "detail_maps.hpp"
#include <future>
#include <chrono>
#include "surface_preview.hpp"
#include "editor.hpp"
#include "fuya/gltf.hpp"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <cwchar>
#include <commdlg.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <string_view>

namespace studio {
void focusGraphNode(int id);
namespace {
namespace ui = ImGui;
constexpr ImU32 blue=IM_COL32(84,156,255,255), mint=IM_COL32(84,216,187,255);
constexpr ImU32 ink=IM_COL32(219,227,239,255), muted=IM_COL32(148,163,184,255);
constexpr ImU32 line=IM_COL32(53,63,78,255), canvas=IM_COL32(19,23,30,255);
constexpr ImU32 accents[]{blue,IM_COL32(180,156,255,255),mint,blue,IM_COL32(242,177,100,255),IM_COL32(96,195,246,255),IM_COL32(108,215,252,255)};
enum Category { All, Images, Sounds, Scripts, Surfaces, Templates, Meshes, CategoryCount };
constexpr int category(Kind kind){return kind==Kind::Mesh?Meshes:1+int(kind);}
constexpr bool fileType(int type){return (type>=Images&&type<=Scripts)||type==Meshes;}
constexpr const char* groups[]{"全部资源","图片","音频","脚本","材质","预制体","模型"};
static_assert(std::size(groups)==CategoryCount&&std::size(accents)==CategoryCount);
constexpr const char* materials[]{"纯色","拉丝合金","等离子","反应堆","能量玻璃"};
struct Entry {
    int type{}, id{};
    std::string name;
};
struct Command {
    std::optional<Op> operation;
    int arg{};
    int scene{};
    int object{};
    int graphNode{};
    int spatialPrefab{};
    void run(App& app) const {
        if(scene)app.go(Op::SceneSelect,scene);
        if(scene&&app.s.project.sceneId!=scene)return;
        if(spatialPrefab){app.prefabFocus=spatialPrefab;app.openPrefab3D=true;return;}
        if(object){app.select3D(object);app.revealPanel(Properties);}
        if(graphNode){focusGraphNode(graphNode);app.revealPanel(GraphView);}
        if(operation)app.go(*operation,arg);
    }
};
bool matches(std::string_view name,const std::string& pattern) {
    const auto lower=[](char c){return c>='A'&&c<='Z'?c+32:int(c);};
    return pattern.empty() || std::search(name.begin(),name.end(),pattern.begin(),pattern.end(),
        [&](char a,char b){return lower(a)==lower(b);})!=name.end();
}

void openTileEditor(App& app){
    app.library.focusTiles=true;
    app.revealPanel(Materials);
}
#include "material_studio.inl"

// The importer has validated chunk lengths and the PCM format. Skip ancillary
// chunks rather than assuming a 44-byte header. Limit work on very long clips.
WavePreview waveform(const std::string& data) {
    WavePreview wave;
    const std::string_view src=data;
    const auto read=[&](size_t at,size_t bytes){
        unsigned value{};
        std::memcpy(&value,src.data()+at,bytes);
        return value;
    };
    unsigned step{},byteRate{};
    for(size_t at=12;at+8<=src.size();){
        const auto tag=src.substr(at,4);
        const auto bytes=read(at+4,4);
        at+=8;
        if(bytes>src.size()-at)break;
        if(tag=="fmt "&&bytes>=16){
            wave.hz=read(at+4,4);
            byteRate=read(at+8,4);
            step=read(at+14,2)/8;
        }
        if(tag=="data"&&(step==1||step==2)&&wave.hz){
            wave.seconds=float(bytes)/std::max(1u,byteRate);
            const auto samples=bytes/step;
            for(size_t i=0;i<wave.peaks.size();++i){
                const size_t begin=i*samples/wave.peaks.size(),end=(i+1)*samples/wave.peaks.size();
                const size_t stride=std::max<size_t>(1,(end-begin)/128);
                for(size_t j=begin;j<end;j+=stride){
                    const auto v=read(at+j*step,step);
                    const float amplitude=step==1?(int(v)-128)/128.f:float(static_cast<short>(v))/32768.f;
                    wave.peaks[i]=std::max(wave.peaks[i],std::abs(amplitude));
                }
            }
            break;
        }
        at+=bytes+(bytes&1u);
    }
    return wave;
}

// AssetRevision invalidates both the statistics and thumbnail. Cache compact
// scanline spans only, so even a large mesh takes bounded memory between frames.
struct MeshPreview {
    static constexpr int side=56;
    struct Span {int first,last,y;ImU32 tint;};
    std::vector<Span> pixels;
    unsigned joints{},parts{},textures{};
    V3 extent{1,1,1};
    std::vector<GltfClip> clips;
    int faces{};
    bool ready{};

    void bake(const Asset& file){
        ready=true;
        std::vector<Vertex3D> vertices;
        std::string error;
        if(gltfName(file.name)){
            GltfModel model;
            if(file.parsedGltf)model=*file.parsedGltf;
            else if(!parseGltf(file.data,model,error))return;
            joints=model.joints;parts=unsigned(model.parts.size());textures=unsigned(model.images.size());
            clips=model.clips;extent=model.extent;
            sampleGltf(model,"idle",.05f,vertices);
        }else if(file.parsedObj)vertices=*file.parsedObj;
        else if(!parseObj(file.data,vertices,error))return;
        faces=int(vertices.size()/3);
        std::array<ImU32,side*side> colors{};
        std::array<float,side*side> depth;
        depth.fill(-1.e30f);
        // Fit the sampled pose, including the actual shape of a tilted building.
        float left=1.e30f,top=1.e30f,right=-1.e30f,bottom=-1.e30f;
        for(auto& vertex:vertices){
            auto p=vertex.pos;
            const float x=.866025f*p.x+.5f*p.z;
            const float z=.5f*p.x-.866025f*p.z;
            const float y=.28f*z-.96f*p.y;
            if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(z))return;
            vertex.pos={x,y,.96f*z+.28f*p.y};
            left=std::min(left,x);right=std::max(right,x);
            top=std::min(top,y);bottom=std::max(bottom,y);
        }
        const float k=(side-5)/std::max({right-left,bottom-top,1.e-6f});
        for(auto& vertex:vertices){
            auto& p=vertex.pos;
            p.x=(p.x-(left+right)*.5f)*k+side*.5f;
            p.y=(p.y-(top+bottom)*.5f)*k+side*.5f;
        }
        auto cross=[](V3 a,V3 b){return a.x*b.y-a.y*b.x;};
        // Visit every triangle on dense scans. Bound projected coverage rather
        // than skipping faces; most triangles here cover less than one pixel.
        int budget=24*1024*1024;
        for(int i=0;i<faces&&budget>0;++i){
            const auto* triangle=vertices.data()+3*i;
            auto a=triangle[0].pos,b=triangle[1].pos,c=triangle[2].pos;
            V3 u=b-a,v=c-a,n=triangle->normal;
            const float area=cross(u,v);
            if(std::abs(area)<1e-6f)continue;
            const int l=std::max(0,int(std::min({a.x,b.x,c.x}))),t=std::max(0,int(std::min({a.y,b.y,c.y})));
            const int r=std::min(side-1,int(std::max({a.x,b.x,c.x}))),h=std::min(side-1,int(std::max({a.y,b.y,c.y})));
            budget-=(r-l+1)*(h-t+1);
            const float light=std::clamp(.5f+.5f*(.82f*n.y-.47f*n.x-.31f*n.z),0.f,1.f);
            const int level=int(std::round(10*light));
            const auto tint=IM_COL32(45+14*level,91+14*level,127+12*level,255);
            for(int y=t;y<=h;++y)for(int x=l;x<=r;++x){
                auto p=V3{x+.5f,y+.5f,0}-a;
                float f=cross(p,v)/area,g=cross(u,p)/area;
                if(f<0||g<0||f+g>1)continue;
                float z=a.z+u.z*f+v.z*g;
                int at=y*side+x;
                if(z>depth[at]){depth[at]=z;colors[at]=tint;}
            }
        }
        for(int y=0;y<side;++y)for(int x=0;x<side;){
            const int first=x;
            ImU32 tint=colors[y*side+x++];
            while(x<side&&colors[y*side+x]==tint)++x;
            if(tint)pixels.push_back({first,x,y,tint});
        }
    }
    void draw(ImDrawList* list,ImVec2 center,float size)const{
        auto x0=center.x-size*.5f,y0=center.y-size*.5f,k=size/side;
        for(auto& span:pixels){
            const auto x=std::round(x0+k*span.first),y=std::round(y0+k*span.y);
            const auto right=std::round(x0+k*span.last),bottom=std::round(y0+k*(span.y+1));
            if(right>x&&bottom>y)list->AddRectFilled({x,y},{right,bottom},span.tint);
        }
    }
};
std::vector<MeshPreview> meshes;
const MeshPreview& thumbnail(App& app,int index){
    auto& cached=meshes[index];
    if(!cached.ready)cached.bake(app.s.project.assets[index]);
    return cached;
}

void sync(App& app) {
    auto& st=app.library;
    if(st.document!=app.s.document){
        auto expand=st.expandSurface,landscape=st.focusLandscape;
        st={};st.expandSurface=expand;st.focusLandscape=landscape;
        st.document=app.s.document;
    }
    auto& assets=app.s.project.assets;
    if(st.revision!=app.s.assetRevision){
        st.waves.assign(assets.size(),{});
        meshes.assign(assets.size(),{});
        for(size_t i=0;i<assets.size();++i)
            if(assets[i].kind==Kind::Audio)st.waves[i]=waveform(assets[i].data);
        st.revision=app.s.assetRevision;
        std::erase_if(st.selection,[&](const auto& name){return !app.s.project.asset(name);});
        if(fileType(st.type))st.index=-1;
        st.lastAsset=-1;
    }
    if(st.lastAsset!=app.assetIndex){
        st.lastAsset=app.assetIndex;
        if(app.assetIndex>=0&&app.assetIndex<int(assets.size())){
            st.type=category(assets[app.assetIndex].kind);
            st.index=app.assetIndex;
        }
    }
}

std::string bytesLabel(size_t bytes) {
    if(bytes>=1048576)return std::format("{:.1f} MB",float(bytes)/1048576);
    if(bytes>=1024)return std::format("{:.1f} KB",float(bytes)/1024);
    return std::to_string(bytes)+" B";
}
ImVec2 dimensions(const Asset& a) {
    if(a.data.size()<24||a.kind!=Kind::Image)return {1,1};
    const auto* p=reinterpret_cast<const unsigned char*>(a.data.data());
    return {float(p[18]*256+p[19]),float(p[22]*256+p[23])};
}
const Entity* model(const Project& p,int id) {
    for(auto& e:p.prefabs)if(e.id==id)return &e;
    return nullptr;
}
bool bound(const Entity* e,const Entry& item) {
    if(!e)return false;
    switch(item.type){
    case Images:return e->image==item.name;
    case Sounds:return e->sound==item.name;
    case Scripts:return e->script==item.name;
    case Templates:return e->prefab==item.id;
    case Surfaces:return !screenSpace(*e)&&(e->shape==Shape::Box||e->shape==Shape::Ball)&&int(e->surface)==item.id;
    default:return false;
    }
}
std::string describe(App& app,const Entry& item) {
    const auto& p=app.s.project;
    if(item.type==Surfaces)return item.id?"D3D11  /  HLSL":"基础颜色";
    if(item.type==Templates){
        const Entity* e=model(p,item.id);
        if(!e)return {};
        int instances{};
        for(const auto* sc:app.s.orderedScenes())
            for(const auto& obj:sc->entities)if(obj.prefab==e->id)++instances;
        return std::format("{}   ·   {} 个实例",utf8(kindName(e->shape)),instances);
    }
    const auto& file=p.assets[item.id];
    auto length=bytesLabel(file.data.size());
    if(item.type==Images){
        const ImVec2 size=dimensions(file);
        return std::format("PNG   {} × {}   ·   {}",int(size.x),int(size.y),length);
    }
    if(item.type==Sounds){
        auto& w=app.library.waves[item.id];
        return std::format("WAV   {:.1f} kHz   ·   {:.2f} s   ·   {}",float(w.hz)/1000,w.seconds,length);
    }
    if(item.type==Meshes)
        return std::format("{}   {} 三角面   ·   {}",gltfName(file.name)?"glTF":"OBJ",thumbnail(app,item.id).faces,length);
    return "Lua   ·   "+length;
}

void label(ImDrawList* draw,ImVec2 pos,const std::string& name,float width,ImU32 color,bool center=false) {
    if(width<=3)return;
    float size=ui::CalcTextSize(name.c_str()).x;
    if(center&&size<width)pos.x+=std::floor((width-size)*.5f);
    draw->PushClipRect(pos,{pos.x+width,pos.y+ui::GetFontSize()+2},true);
    draw->AddText(pos,color,name.c_str());
    draw->PopClipRect();
}
void image(ImDrawList* draw,void* texture,ImVec2 center,ImVec2 size) {
    const float w=size.x*.5f,h=size.y*.5f;
    draw->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(texture)),{center.x-w,center.y-h},{center.x+w,center.y+h});
}
void codeGlyph(ImDrawList* draw,ImVec2 c,float size) {
    const float r=size*.38f;
    for(float dir:{-1.f,1.f}){
        const float start=c.x+dir*r*.55f,end=c.x+dir*r;
        draw->AddLine({start,c.y-r*.43f},{end,c.y},blue,2);
        draw->AddLine({end,c.y},{start,c.y+r*.43f},blue,2);
    }
    draw->AddLine({c.x+r*.21f,c.y-r*.75f},{c.x-r*.21f,c.y+r*.75f},blue,2);
}
void preview(App& app,const Entry& item,ImDrawList* draw,ImVec2 c,ImVec2 area) {
    if(area.x<5||area.y<5)return;
    const float size=std::min(area.x,area.y);
    if(item.type==Meshes){thumbnail(app,item.id).draw(draw,c,size);return;}
    if(item.type==Scripts){codeGlyph(draw,c,size);return;}
    if(item.type==Sounds){
        auto& peaks=app.library.waves[item.id].peaks;
        const int count=std::clamp(int(area.x/3),5,int(peaks.size()));
        const float spacing=area.x/count;
        for(int i=0;i<count;++i){
            float rise=1;
            for(int j=i*int(peaks.size())/count;j<(i+1)*int(peaks.size())/count;++j)
                rise=std::max(rise,std::sqrt(peaks[j])*area.y*.46f);
            float x=std::floor(c.x-area.x*.5f+(i+.5f)*spacing);
            draw->AddRectFilled({x-1,c.y-rise},{x+1,c.y+rise},mint,1);
        }
        return;
    }
    const auto& p=app.s.project;
    int png=-1,material=-1;
    const auto* object=item.type==Templates?model(p,item.id):nullptr;
    if(item.type==Images)png=item.id;
    if(item.type==Surfaces)material=item.id;
    if(object){
        if(object->shape==Shape::Sprite)
            for(int i=0;i<int(p.assets.size());++i)if(p.assets[i].name==object->image)png=i;
        if(object->surface!=Surface::Flat)material=int(object->surface);
    }
    if(png>=0){
        const auto img=dimensions(p.assets[png]);
        const float scale=std::min(area.x/std::max(1.f,img.x),area.y/std::max(1.f,img.y));
        if(auto srv=app.thumbnail(png)){image(draw,srv,c,{img.x*scale,img.y*scale});return;}
    }
    if(material>=0)if(auto srv=app.swatch(material)){image(draw,srv,c,{size,size});return;}
    if(object){
        const auto rgb=object->color;
        const ImU32 color=IM_COL32(rgb>>16,(rgb>>8)&255,rgb&255,255);
        const float k=size*.42f/std::max({object->w,object->h,1.f});
        if(object->shape==Shape::Ball)draw->AddCircleFilled(c,size*.42f,color);
        else draw->AddRectFilled({c.x-k*object->w,c.y-k*object->h},{c.x+k*object->w,c.y+k*object->h},color,3);
    }else draw->AddCircleFilled(c,size*.42f,muted);
}

void locate(App& app,const Entry& entry,Command& command) {
    if(!ui::BeginMenu("查找引用"))return;
    if(ui::IsWindowAppearing())updateReferences(app.tools.catalog,app.s);
    int count{};
    auto locateComponents=[&](const auto& owner,const std::string& label,Command destination){
        if(entry.type!=Scripts&&entry.type!=Sounds)return;
        visitComponentAssets(owner.behaviors,[&](const auto& key,std::size_t slot,int node,std::string_view function){
            if(key!=entry.name)return;
            ui::PushID(++count);
            const auto text=label+componentUsage(slot,node,function);
            if(destination.scene){
                if(ui::MenuItem(text.c_str(),nullptr,false,!app.s.running))command=destination;
            }else ui::TextDisabled("%s",text.c_str());
            ui::PopID();
        });
    };
    for(const auto* sc:app.s.orderedScenes()){
        if(entry.type==Images&&(sc->space.terrain.grass==entry.name||sc->space.terrain.rock==entry.name)){
            ui::PushID(++count);
            if(ui::MenuItem((sc->sceneName+"  /  地形").c_str(),nullptr,false,!app.s.running))
                command={std::nullopt,0,sc->sceneId};
            ui::PopID();
        }
        if(entry.type==Meshes&&sc->space.frontier.canopy==entry.name){
            ui::PushID(++count);
            if(ui::MenuItem((sc->sceneName+"  /  植被树冠").c_str(),nullptr,false,!app.s.running))
                command={Op::Select,0,sc->sceneId};
            ui::PopID();
        }
        if(auto* resource=app.tools.catalog.find(entry.name)){
            for(auto& ref:resource->links)if(ref.scene==sc->sceneId&&ref.usage==Usage::Prefab){
                ui::PushID(++count);
                if(ui::MenuItem(ref.label.c_str(),nullptr,false,!app.s.running))
                    command={std::nullopt,0,ref.scene,0,0,ref.object};
                ui::PopID();
            }
        }
        if(entry.type==Sounds)if(auto* audio=app.tools.catalog.find(entry.name)){
            for(auto& ref:audio->links)if(ref.scene==sc->sceneId&&ref.usage==Usage::Spatial&&!ref.object){
                ui::PushID(++count);
                if(ui::MenuItem(ref.label.c_str(),nullptr,false,!app.s.running))command={Op::Select,0,ref.scene};
                ui::PopID();
            }
        }
        if(entry.type==Sounds)for(auto& object:sc->space.objects)for(auto& track:object.tracks)for(auto& event:track.events){
            if(event.kind!=3||event.sound!=entry.name)continue;
            ui::PushID(++count);
            if(ui::MenuItem((sc->sceneName+"  /  "+object.name+" · 动画事件").c_str(),nullptr,false,!app.s.running))
                command={std::nullopt,0,sc->sceneId,object.id};
            ui::PopID();
        }
        if(entry.type==Scripts||entry.type==Sounds)for(const auto& o:sc->space.objects)
            locateComponents(o,sc->sceneName+"  /  "+o.name,{std::nullopt,0,sc->sceneId,o.id});
        if(entry.type==Meshes||entry.type==Images)for(const auto& o:sc->space.objects){
            if(o.mesh!=entry.name&&o.body.source!=entry.name&&o.albedoMap!=entry.name&&o.normalMap!=entry.name&&o.aoMap!=entry.name&&
               o.metalRoughMap!=entry.name&&o.emissiveMap!=entry.name)continue;
            ui::PushID(++count);
            const auto text=sc->sceneName+"  /  "+o.name;
            if(ui::MenuItem(text.c_str(),nullptr,false,!app.s.running))
                command={std::nullopt,0,sc->sceneId,o.id};
            ui::PopID();
        }
        if(entry.type==Sounds)for(const auto& n:sc->graph.nodes){
            if(n.op!=GraphOp::Sound||n.text!=entry.name)continue;
            ui::PushID(++count);
            const auto text=sc->sceneName+"  /  逻辑图  #"+std::to_string(n.id);
            if(ui::MenuItem(text.c_str(),nullptr,false,!app.s.running))
                command={std::nullopt,0,sc->sceneId,0,n.id};
            ui::PopID();
        }
        for(const auto& e:sc->entities){
            locateComponents(e,sc->sceneName+"  /  "+e.name,{Op::Select,e.id,sc->sceneId});
            if(!bound(&e,entry))continue;
            ui::PushID(++count);
            const auto text=sc->sceneName+"  /  "+e.name;
            if(ui::MenuItem(text.c_str(),nullptr,false,!app.s.running))
                command={Op::Select,e.id,sc->sceneId};
            ui::PopID();
        }
    }
    for(auto& e:app.s.project.prefabs){
        locateComponents(e,"预制体  /  "+e.name,{});
        if(bound(&e,entry)){
            ++count;ui::TextDisabled("预制体  /  %s",e.name.c_str());
        }
    }
    if(!count)ui::TextDisabled("暂无引用");
    ui::EndMenu();
}

Object3D* behaviorTarget(App& app){
    auto& space=app.s.project.space;
    return space.enabled&&!space.adventure&&app.object3D?space.find(app.object3D):nullptr;
}
const char* bindLabel(int type,const Entity* e){
    if(type==Images)return e?"绑定图片":"创建精灵";
    return type==Sounds?"绑定音效":"绑定脚本";
}

void context(App& app,const Entry& entry,Command& command) {
    auto* e=app.s.selected();
    const bool free=!app.s.running;
    const bool linked=bound(e,entry);
    if(entry.type==Surfaces){
        if(ui::MenuItem("应用到选中对象",nullptr,false,free&&e))command={Op::Paint,entry.id};
    }else if(entry.type==Templates){
        if(ui::MenuItem("放置实例",nullptr,false,free))command={Op::PlacePrefab,entry.id};
        if(ui::MenuItem("同步到全部实例",nullptr,false,free&&linked))command={Op::SyncPrefab};
        if(ui::MenuItem("还原选中实例",nullptr,false,free&&linked))command={Op::RevertPrefab};
        if(ui::MenuItem("解除实例关联",nullptr,false,free&&linked))command={Op::Detach};
    }else{
        if(ui::MenuItem("预览","Space")){app.library.inspect=entry.name;app.library.openPreview=true;}
        if(entry.type!=Scripts){
            if(ui::MenuItem("替换文件…",nullptr,false,free)){app.library.replace=entry.name;app.library.restoreLast=false;}
            if(ui::MenuItem("恢复上一版本…",nullptr,false,free)){app.library.replace=entry.name;app.library.restoreLast=true;}
            ui::Separator();
        }
        if(entry.type==Scripts&&ui::MenuItem("编辑脚本"))command={Op::EditScript,entry.id};
        if(entry.type==Sounds){
            if(ui::MenuItem("试听"))command={Op::PickAsset,entry.id};
            if(ui::MenuItem("停止试听",nullptr,false,free))app.stage.stop();
        }
        if(entry.type==Images&&(app.s.project.space.adventure||app.s.project.space.scripted)){
            if(ui::BeginMenu("绑定到 3D 材质",free&&paintTarget(app))){
                for(int i=0;i<5;++i)if(ui::MenuItem(mapTitles[i]))assignTexture(app,i,entry.name);
                ui::EndMenu();
            }
            if(ui::MenuItem("打开贴图制作",nullptr,false,free))openTileEditor(app);
        }
        if(entry.type==Meshes){
            if(ui::MenuItem("添加到场景",nullptr,false,free&&app.s.project.space.enabled))command={Op::Bind,entry.id};
        }else if(entry.type==Scripts&&behaviorTarget(app)){
            if(ui::MenuItem("添加脚本组件",nullptr,false,free&&behaviorTarget(app)->behaviors.size()<16))command={Op::Bind,entry.id};
            ui::SetItemTooltip("将场景切换到自由脚本模式");
        }else{
            if(ui::MenuItem(bindLabel(entry.type,e),nullptr,false,free&&(e||entry.type==Images)))command={Op::Bind,entry.id};
            if(ui::MenuItem("解除绑定",nullptr,false,free&&linked))command={Op::Unbind,entry.type-1};
        }
        if(ui::MenuItem("复制资源名"))ui::SetClipboardText(entry.name.c_str());
        if(ui::MenuItem("打开项目目录"))command={Op::Folder};
    }
    locate(app,entry,command);
    if(entry.type!=Surfaces){
        ui::Separator();
        if(ui::BeginMenu("从项目移除",free)){
            if(entry.type==Templates){
                ui::TextDisabled("保留实例并解除关联");
                if(ui::MenuItem("移除预制体"))command={Op::RemovePrefab,entry.id};
            }else{
                ui::TextDisabled("保留磁盘文件，可按 Ctrl+Z 撤销");
                if(ui::MenuItem("移除资源"))command={Op::RemoveAsset};
            }
            ui::EndMenu();
        }
    }
}

void card(App& app,const Entry& item,ImVec2 size,bool row,Command& command,const std::vector<Entry>& visible) {
    auto& st=app.library;
    auto* e=app.s.selected();
    const bool componentAsset=item.type==Scripts||item.type==Sounds;
    auto* target=componentAsset?behaviorTarget(app):nullptr;
    const bool attached=target?usesComponentAsset(target->behaviors,item.name):
        bound(e,item)||(componentAsset&&e&&usesComponentAsset(e->behaviors,item.name));
    ui::PushID(item.type);
    ui::PushID(item.id);
    auto* draw=ui::GetWindowDrawList();
    const ImVec2 p=ui::GetCursorScreenPos(),end{p.x+size.x,p.y+size.y};
    const bool activate=ui::InvisibleButton("##tile",size,ImGuiButtonFlags_EnableNav);
    const bool hovered=ui::IsItemHovered();
    const bool doubleClick=hovered&&ui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    const auto& io=ui::GetIO();
    const bool multi=fileType(item.type)&&(io.KeyCtrl||io.KeyShift);
    const bool right=ui::IsItemClicked(ImGuiMouseButton_Right);
    // Process the press only once. InvisibleButton also activates on release.
    if(ui::IsItemClicked()||right||(activate&&ui::IsItemFocused()&&!hovered)){
        st.type=item.type;st.index=item.id;
        if(fileType(item.type)){
            st.lastAsset=app.assetIndex=item.id;
            if(!right||!st.selection.contains(item.name)){
                if(io.KeyShift&&!right&&!st.anchor.empty()){
                    auto a=std::find_if(visible.begin(),visible.end(),[&](const Entry& e){return fileType(e.type)&&e.name==st.anchor;});
                    auto b=visible.begin()+(&item-visible.data());
                    if(!io.KeyCtrl)st.selection.clear();
                    if(a==visible.end())a=b;
                    if(b<a)std::swap(a,b);
                    for(;a<=b;++a)if(fileType(a->type))st.selection.insert(a->name);
                }else{
                    if(right||!io.KeyCtrl)st.selection.clear();
                    if(!st.selection.erase(item.name))st.selection.insert(item.name);
                    else{
                        st.index=st.lastAsset=app.assetIndex=-1;
                        for(auto& other:visible)if(fileType(other.type)&&st.selection.contains(other.name)){
                            st.type=other.type;st.index=st.lastAsset=app.assetIndex=other.id;break;
                        }
                    }
                    st.anchor=item.name;
                }
            }
        }else{st.selection.clear();st.anchor.clear();}
    }
    if(ui::IsItemVisible()){
        const bool selected=fileType(item.type)?st.selection.contains(item.name):st.type==item.type&&st.index==item.id;
        const auto accent=accents[item.type];
        const ImU32 bg=selected?IM_COL32(37,67,104,255):hovered?IM_COL32(45,56,72,255):IM_COL32(32,39,50,255);
        draw->AddRectFilled(p,end,bg,4);
        float font=ui::GetFontSize();
        if(row){
            preview(app,item,draw,{p.x+22,p.y+size.y*.5f},{31,size.y-5});
            float y=p.y+(size.y-font)*.5f;
            float width=size.x>430?size.x*.42f:size.x-112;
            label(draw,{p.x+48,y},item.name,width,ink);
            if(size.x>430)label(draw,{p.x+54+width,y},describe(app,item),size.x-width-125,muted);
            label(draw,{end.x-63,y},groups[item.type],60,accent);
        }else{
            float bottom=end.y-font-8;
            draw->AddRectFilled({p.x+1,p.y+1},{end.x-1,bottom},canvas,4,ImDrawFlags_RoundCornersTop);
            preview(app,item,draw,{p.x+size.x*.5f,(p.y+bottom)*.5f},{size.x-18,bottom-p.y-8});
            if(item.type==Templates){
                // Isometric prefab mark distinguishes a template from its material.
                const float x=p.x+12,y=p.y+12;
                const ImVec2 a{x,y-6},b{x+6,y-3},c{x,y+1},d{x-6,y-3};
                draw->AddQuadFilled(a,b,c,d,accent);
                draw->AddQuadFilled(d,c,{x,y+7},{x-6,y+3},IM_COL32(62,138,201,255));
                draw->AddQuadFilled(c,b,{x+6,y+3},{x,y+7},IM_COL32(47,99,160,255));
            }
            if(attached)draw->AddCircleFilled({end.x-9,p.y+9},3,mint);
            label(draw,{p.x+4,bottom+4},item.name,size.x-8,ink,true);
        }
        if(selected&&st.selection.size()>1&&fileType(item.type)){
            const float x=p.x+(row?9.f:13.f),y=p.y+(row?size.y*.5f:13.f);
            draw->AddCircleFilled({x,y},7,blue);
            draw->AddLine({x-3,y},{x-1,y+2},IM_COL32_WHITE,1.6f);
            draw->AddLine({x-1,y+2},{x+3,y-2},IM_COL32_WHITE,1.6f);
        }
        if(!row||selected||hovered)draw->AddRect(p,end,selected?blue:hovered?muted:line,4,0,selected?1.6f:1.f);
        if(hovered)ui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if(!app.s.running&&ui::BeginDragDropSource()){
        const auto type=item.type==Templates?"FUYA_PREFAB":item.type==Surfaces?"FUYA_MATERIAL":"FUYA_ASSET";
        ui::SetDragDropPayload(type,&item.id,sizeof(int));
        ui::Text("%s   /   %s",groups[item.type],item.name.c_str());
        ui::EndDragDropSource();
    }
    if(item.type==Surfaces){
        if(activate&&!app.s.running&&e)command={Op::Paint,item.id};
    }else if(doubleClick&&!multi){
        if(item.type==Scripts)command={Op::EditScript,item.id};
        if(!app.s.running&&item.type==Images&&paintTarget(app))assignTexture(app,0,item.name);
        else if(!app.s.running&&(item.type==Images||(item.type==Meshes&&app.s.project.space.enabled)))command={Op::Bind,item.id};
        if(item.type==Templates&&!app.s.running)command={Op::PlacePrefab,item.id};
    }else if(activate&&!multi&&item.type==Sounds)command={Op::PickAsset,item.id};

    if(hovered&&ui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)&&ui::BeginTooltip()){
        ui::TextUnformatted(item.name.c_str());
        ui::TextDisabled("%s",describe(app,item).c_str());
        if(item.type==Images){
            const auto dimensionsPx=dimensions(app.s.project.assets[item.id]);
            const float k=std::min(180.f/dimensionsPx.x,135.f/dimensionsPx.y);
            if(auto srv=app.thumbnail(item.id))
                ui::Image(ImTextureRef(reinterpret_cast<ImTextureID>(srv)),{dimensionsPx.x*k,dimensionsPx.y*k});
        }
        if(item.type==Meshes){
            auto p0=ui::GetCursorScreenPos();
            ui::Dummy({136,136});
            thumbnail(app,item.id).draw(ui::GetWindowDrawList(),{p0.x+68,p0.y+68},136);
        }
        if(item.type==Sounds)ui::TextDisabled("单击试听");
        else if(item.type==Scripts)ui::TextDisabled("%s",app.s.project.space.enabled&&!app.s.project.space.adventure?
            "双击编辑，拖到 3D 对象上挂载":"双击编辑脚本");
        else if(!app.s.running){
            if(item.type==Images)ui::TextDisabled("双击%s",paintTarget(app)?"设为基色贴图":bindLabel(item.type,e));
            if(item.type==Meshes)ui::TextDisabled("%s",app.s.project.space.enabled?"双击添加到场景":"切换到 3D 场景后可添加模型");
            if(item.type==Templates)ui::TextDisabled("双击放置实例");
            if(item.type==Surfaces)ui::TextDisabled("%s",e?"单击应用材质":"选择方块或圆球后应用材质");
        }
        if(fileType(item.type))ui::TextDisabled("空格预览   Ctrl / Shift 多选");
        ui::TextDisabled("右键查找引用");
        if(attached)ui::TextColored(ui::ColorConvertU32ToFloat4(mint),"已应用到 %s",target?target->name.c_str():e->name.c_str());
        ui::EndTooltip();
    }
    if(ui::BeginPopupContextItem("##menu")){
        context(app,item,command);
        ui::EndPopup();
    }
    ui::PopID();ui::PopID();
}

void grid(App& app,const std::vector<Entry>& items,bool rows,Command& command,float desired=99.f,float maxH=109.f) {
    if(items.empty()){
        ui::TextDisabled("当前分类没有匹配项");
        return;
    }
    const float gap=6;
    const auto size=ui::GetContentRegionAvail();
    const int columns=rows?1:std::max(1,int((size.x+gap)/(desired+gap)));
    const float width=std::max(1.f,std::floor((size.x+gap)/columns)-gap);
    const float height=rows?std::max(32.f,ui::GetFrameHeight()):std::clamp(size.y-1,66.f,maxH);
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{gap,gap});
    ImGuiListClipper clip;
    clip.Begin((int(items.size())+columns-1)/columns,height+gap);
    while(clip.Step())for(int row=clip.DisplayStart;row<clip.DisplayEnd;++row){
        for(int col=0;col<columns;++col){
            int index=row*columns+col;
            if(index>=int(items.size()))break;
            if(col)ui::SameLine();
            card(app,items[index],{width,height},rows,command,items);
        }
    }
    ui::PopStyleVar();
}

void folders(LibraryState& st,const std::array<int,CategoryCount>& counts,int groupCount) {
    const float h=std::max(ui::GetFontSize()+3,std::min(28.f,(ui::GetContentRegionAvail().y-8)/groupCount));
    for(int i=0;i<groupCount;++i){
        const auto p=ui::GetCursorScreenPos();
        const float w=std::max(1.f,ui::GetContentRegionAvail().x-8);
        ui::PushID(i);
        if(ui::InvisibleButton("##folder",{w,h},ImGuiButtonFlags_EnableNav))st.folder=i;
        auto draw=ui::GetWindowDrawList();
        auto x=p.x+(i?19.f:6.f),y=p.y+std::floor(h*.5f);
        if(st.folder==i||ui::IsItemHovered())
            draw->AddRectFilled(p,{p.x+w,p.y+h},st.folder==i?IM_COL32(40,65,98,255):line,4);
        draw->AddRectFilled({x,y-6},{x+7,y-1},accents[i],1.5f);
        draw->AddRectFilled({x,y-4},{x+15,y+6},accents[i],1.5f);
        label(draw,{x+21,y-ui::GetFontSize()*.5f},groups[i],w-56,st.folder==i?ink:muted);
        auto number=std::to_string(counts[i]);
        draw->AddText({p.x+w-ui::CalcTextSize(number.c_str()).x-7,y-ui::GetFontSize()*.5f},muted,number.c_str());
        ui::PopID();
    }
}
void search(std::string& filter,float width) {
    ui::SetNextItemWidth(std::max(45.f,width));
    ui::InputTextWithHint("##search","搜索名称",&filter,ImGuiInputTextFlags_EscapeClearsAll);
}
void modeSwitch(bool& rows){
    auto p=ui::GetCursorScreenPos();
    const float h=ui::GetFrameHeight();
    if(ui::InvisibleButton("##mode",{h,h},ImGuiButtonFlags_EnableNav))rows=!rows;
    auto* d=ui::GetWindowDrawList();
    const auto color=ui::IsItemHovered()?blue:muted;
    const float x=p.x+h*.5f,y=p.y+h*.5f;
    if(rows){
        for(int i:{-1,1})for(int j:{-1,1})
            d->AddRectFilled({x+4*i-3,y+4*j-3},{x+4*i+3,y+4*j+3},color,1);
    }else for(int i:{-1,0,1})
        d->AddLine({x-8,y+5*i},{x+8,y+5*i},color,2);
    ui::SetItemTooltip("%s",rows?"切换到网格":"切换到列表");
}

std::vector<Entry> collect(App& app) {
    auto& p=app.s.project;
    std::vector<Entry> all;
    all.reserve(p.assets.size()+p.prefabs.size()+5);
    for(int i=0;i<int(p.assets.size());++i)all.push_back({category(p.assets[i].kind),i,p.assets[i].name});
    for(int i=0;i<5;++i)all.push_back({Surfaces,i,materials[i]});
    for(const auto& e:p.prefabs)all.push_back({Templates,e.id,e.name});
    return all;
}
void toolbar(App& app,Command& command,bool sidebar,int groupCount) {
    auto& st=app.library;
    const float width=ui::GetContentRegionAvail().x;
    ui::BeginDisabled(app.s.running);
    if(ui::Button("导入资源"))importProjectFiles(app,pickFiles(app,L"导入资源"));
    ui::SetItemTooltip("图片   PNG / JPEG / BMP / TIFF\n音频   WAV / MP3\n模型   OBJ / FBX（静态）/ glTF / GLB\n脚本   Lua\nCtrl 或 Shift 可多选");
    ui::SameLine();
    if(ui::Button("批量"))st.openBatch=true;
    ui::SetItemTooltip("Ctrl / Shift 多选，Ctrl+A 全选筛选结果");
    ui::EndDisabled();
    if(!st.imports.empty()&&width>450){
        ui::SameLine();
        if(ui::Button(st.replacementReport?"替换记录":"导入记录"))st.openReport=true;
    }
    ui::BeginDisabled(app.s.running);
    if(width>525&&app.s.project.space.adventure){
        ui::SameLine();
        if(ui::Button("制作贴图"))openTileEditor(app);
        ui::SetItemTooltip("生成可平铺的基色、法线和遮蔽 / 粗糙度 / 金属度贴图");
    }else if(width>565){
        ui::SameLine();
        auto* target=behaviorTarget(app);
        ui::BeginDisabled(target?target->behaviors.size()>=16:!app.s.selected());
        if(ui::Button("新建脚本"))command={Op::NewScript};
        ui::EndDisabled();
        ui::SetItemTooltip("为选中对象创建并绑定 Lua 脚本");
    }
    ui::EndDisabled();
    if(!sidebar&&width>310){
        ui::SameLine();
        ui::SetNextItemWidth(111);
        ui::Combo("##group",&st.folder,groups,groupCount);
    }
    if(width>770){
        ui::SameLine();
        if(ui::Button("打开项目目录"))command={Op::Folder};
    }
    if(width>(sidebar?500:690)){
        ui::SameLine();
        ui::SetNextItemWidth(100);
        ui::Combo("##sort",&st.sort,"默认排序\0名称排序\0类型排序\0");
    }
    const float room=ui::GetCursorScreenPos().x+width-ui::GetItemRectMax().x;
    if(room>=5*ui::GetFontSize()+ui::GetFrameHeight()+2*ui::GetStyle().ItemSpacing.x)ui::SameLine();
    search(st.filter,ui::GetContentRegionAvail().x-ui::GetFrameHeight()-ui::GetStyle().ItemSpacing.x);
    ui::SameLine();
    modeSwitch(st.rows);
    if(width<=310){
        ui::SetNextItemWidth(-1);
        ui::Combo("##compact",&st.folder,groups,groupCount);
    }
}

void details(App& app,const std::vector<Entry>& all,Command& command) {
    auto& st=app.library;
    const auto it=std::find_if(all.begin(),all.end(),[&](const auto& t){return st.type==t.type&&st.index==t.id;});
    ui::AlignTextToFramePadding();
    if(st.selection.size()>1){
        size_t bytes{};
        for(auto& asset:app.s.project.assets)if(st.selection.contains(asset.name))bytes+=asset.data.size();
        if(ui::Button("批量管理"))st.openBatch=true;
        ui::SameLine();
        if(ui::Button("清除选择")){st.selection.clear();st.index=app.assetIndex=st.lastAsset=-1;}
        ui::SameLine();ui::TextDisabled("选中 %zu 项    /    %s",st.selection.size(),bytesLabel(bytes).c_str());
        return;
    }
    if(it==all.end()){
        ui::TextDisabled("%s    /    %d 项",groups[st.folder],int(all.size()));
        return;
    }
    const auto& item=*it;
    auto* e=app.s.selected();
    if(fileType(item.type)){
        if(ui::Button("预览")){st.inspect=item.name;st.openPreview=true;}
        ui::SetItemTooltip("空格预览，左右键切换资源");
        if(!app.s.running&&item.type!=Scripts){
            ui::SameLine();
            if(ui::Button("替换…")){st.replace=item.name;st.restoreLast=false;}
            ui::SetItemTooltip("保留文件名与引用，右键可恢复上一版本");
        }
        ui::SameLine();
    }
    if(item.type==Sounds){
        if(ui::Button("试听"))command={Op::PickAsset,item.id};
        ui::SameLine();
        if(!app.s.running){
            if(ui::Button("停止试听"))app.stage.stop();
            ui::SameLine();
        }
    }
    if(item.type==Scripts){
        if(ui::Button("编辑脚本"))command={Op::EditScript,item.id};
        ui::SameLine();
    }
    if(!app.s.running){
        if(item.type==Templates){
            if(ui::Button("放置实例"))command={Op::PlacePrefab,item.id};
        }else if(item.type==Surfaces){
            ui::BeginDisabled(!e);
            if(ui::Button("应用材质"))command={Op::Paint,item.id};
            ui::EndDisabled();
        }else if(item.type==Meshes){
            ui::BeginDisabled(!app.s.project.space.enabled);
            if(ui::Button("添加到场景"))command={Op::Bind,item.id};
            ui::EndDisabled();
        }else if(item.type==Images&&paintTarget(app)){
            if(ui::Button("设为基色贴图"))assignTexture(app,0,item.name);
        }else if(item.type==Scripts&&behaviorTarget(app)){
            ui::BeginDisabled(behaviorTarget(app)->behaviors.size()>=16);
            if(ui::Button("添加脚本组件"))command={Op::Bind,item.id};
            ui::SetItemTooltip("将场景切换到自由脚本模式");
            ui::EndDisabled();
        }else if(bound(e,item)){
            if(ui::Button("解除绑定"))command={Op::Unbind,item.type-1};
        }else{
            ui::BeginDisabled(!e&&item.type!=Images);
            if(ui::Button(bindLabel(item.type,e)))command={Op::Bind,item.id};
            ui::EndDisabled();
        }
        ui::SameLine();
    }
    ui::TextDisabled("%s    /    %s",item.name.c_str(),describe(app,item).c_str());
}

void selectVisible(App& app,const std::vector<Entry>& shown,bool unused){
    auto& st=app.library;st.selection.clear();st.anchor.clear();st.index=st.lastAsset=app.assetIndex=-1;
    for(auto& item:shown)if(fileType(item.type)){
        if(unused){
            auto* entry=app.tools.catalog.find(item.name);
            if(!entry||!entry->links.empty())continue;
        }
        if(st.index<0){st.type=item.type;st.index=st.lastAsset=app.assetIndex=item.id;st.anchor=item.name;}
        st.selection.insert(item.name);
    }
}

void batchPopup(App& app,const std::vector<Entry>& shown){
    auto& st=app.library;auto& cat=app.tools.catalog;
    if(st.openBatch){
        st.openBatch=false;
        if(!scanCatalog(cat,app.s)){app.s.say(L"资源库扫描失败  "+wide(cat.error),true);return;}
        ui::OpenPopup("##batch");
    }
    if(!ui::BeginPopup("##batch"))return;
    ui::TextDisabled("选择项目文件");
    if(ui::Button("全选筛选结果"))selectVisible(app,shown,false);
    ui::SetItemTooltip("Ctrl+A");
    ui::SameLine();
    if(ui::Button("只选未引用"))selectVisible(app,shown,true);
    ui::SameLine();
    if(ui::Button("取消选择"))selectVisible(app,{},false);
    std::vector<std::string> ids;
    std::vector<int> unused;
    std::vector<std::string> media;
    size_t bytes{};
    for(auto& item:shown)if(fileType(item.type)&&st.selection.contains(item.name)){
        if(auto* entry=cat.find(item.name);entry&&entry->index==item.id){
            ids.push_back(entry->id);bytes+=entry->bytes;
            if(entry->kind!=Kind::Lua)media.push_back(entry->name);
            if(entry->links.empty()&&entry->state==AssetHealth::Ready)unused.push_back(item.id);
        }
    }
    ui::Separator();
    ui::TextColored(ui::ColorConvertU32ToFloat4(mint),"当前筛选中选中 %zu 项   ·   %s",ids.size(),bytesLabel(bytes).c_str());
    ui::BeginDisabled(ids.empty()||app.s.running);
    ui::SetNextItemWidth(200*app.scale);
    ui::InputTextWithHint("##name","集合名",&st.group);
    ui::SameLine();
    ui::BeginDisabled(st.group.empty()||st.group.size()>96);
    if(ui::Button("归入集合")){
        if(organizeAssets(cat,ids,st.group)){
            app.s.say(L"已归入集合  "+wide(st.group));ui::CloseCurrentPopup();
        }else app.s.say(wide(cat.error),true);
    }
    ui::EndDisabled();
    if(ui::Button("从集合移出")){
        if(organizeAssets(cat,ids,{})){app.s.say(L"已从集合移出");ui::CloseCurrentPopup();}
        else app.s.say(wide(cat.error),true);
    }
    ui::SameLine();
    ui::BeginDisabled(unused.empty());
    if(ui::Button(std::format("移除未引用 ({})…",unused.size()).c_str())){
        auto prompt=L"从项目中移除 "+std::to_wstring(unused.size())+
            L" 个未引用的文件？\n\n保留 assets 目录中的文件。脚本按名称动态加载的资源，请先确认是否仍需保留。";
        if(MessageBoxW(app.window,prompt.c_str(),L"Fuya Engine  ·  移除未引用资源",MB_OKCANCEL|MB_ICONQUESTION|MB_DEFBUTTON2)==IDOK&&
           app.closeScript()&&scanCatalog(cat,app.s,true)){
            std::sort(unused.rbegin(),unused.rend());
            int removed{};
            // Only remove saved, unchanged files. Session does a second check
            // of scene, prefab, graph and material references for each one.
            for(int i:unused){
                if(i>=int(app.s.project.assets.size()))continue;
                const auto& name=app.s.project.assets[i].name;
                auto* current=cat.find(name);
                if(current&&st.selection.contains(name)&&current->state==AssetHealth::Ready&&
                   current->links.empty()&&app.s.removeResource(i))++removed;
            }
            app.assetIndex=-1;app.refresh();sync(app);
            scanCatalog(cat,app.s);
            app.s.say(L"已移除 "+std::to_wstring(removed)+L" 项，磁盘文件保留");
            ui::CloseCurrentPopup();
        }
    }
    ui::EndDisabled();
    ui::TextDisabled("只移除已保存且无引用的文件，保留磁盘副本");
    ui::Separator();
    ui::BeginDisabled(media.empty());
    if(ui::Button("按文件名批量替换…",{-1,0})){
        auto paths=pickFiles(app,L"选择与项目中同名的媒体文件");
        const auto prompt=L"在选中的 "+std::to_wstring(media.size())+L" 项中匹配 "+
            std::to_wstring(paths.size())+L" 个来源，按转换后的文件名替换？\n\n"
            L"成功的文件将即时生效，原版本备份到 .codex\\asset-history。\n"
            L"不匹配、重复和校验失败的文件会跳过。";
        if(!paths.empty()&&MessageBoxW(app.window,prompt.c_str(),L"Fuya Engine  ·  批量替换",
                MB_OKCANCEL|MB_ICONQUESTION|MB_DEFBUTTON2)==IDOK){
            auto report=replaceByName(cat,app.s,media,paths);
            if(!report.empty()){
                st.imports.clear();size_t changed{};
                for(auto& row:report){
                    if(row.changed)++changed;
                    st.imports.push_back({utf8(row.file.filename().wstring()),std::move(row.message),row.changed});
                }
                st.replacementReport=st.openReport=true;
                if(changed)app.refresh();
                app.s.say(L"已替换 "+std::to_wstring(changed)+L" / "+std::to_wstring(paths.size())+L" 项");
                ui::CloseCurrentPopup();
            }else app.s.say(L"批量替换失败，请检查资源库",true);
        }
    }
    ui::SetItemTooltip("保留 ID 和引用，JPG 匹配同名 PNG，MP3 匹配 WAV，FBX 匹配 OBJ");
    ui::EndDisabled();ui::EndDisabled();
    ui::EndPopup();
}

void reportModal(App& app){
    auto& st=app.library;
    const char* title=st.replacementReport?"替换记录###import-log":"导入记录###import-log";
    // revealPanel requests focus on two consecutive frames. Opening during
    // that transition lets the second SetNextWindowFocus close the modal.
    if(st.openReport&&app.focusFrames==0&&!(app.guideFocus>0&&app.openPanel[Guide])){
        st.openReport=false;ui::OpenPopup(title);
    }
    if(!ui::IsPopupOpen(title))return;
    auto* vp=ui::GetMainViewport();
    ui::SetNextWindowPos(vp->GetCenter(),ImGuiCond_Appearing,{.5f,.5f});
    ui::SetNextWindowSize({std::min(695*app.scale,.90f*vp->Size.x),std::min(405*app.scale,.80f*vp->Size.y)},ImGuiCond_Appearing);
    bool open=true;
    if(!ui::BeginPopupModal(title,&open,ImGuiWindowFlags_NoDocking))return;
    auto count=std::count_if(st.imports.begin(),st.imports.end(),[](auto& r){return r.success;});
    ui::Text("%s %d 项    跳过 %d 项",st.replacementReport?"替换":"导入",int(count),int(st.imports.size()-count));
    const auto height=std::max(80.f,ui::GetContentRegionAvail().y-ui::GetFrameHeightWithSpacing());
    if(ui::BeginTable("##results",3,ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY|ImGuiTableFlags_Resizable,{0,height})){
        ui::TableSetupColumn("来源",ImGuiTableColumnFlags_WidthStretch,.35f);
        ui::TableSetupColumn("状态",ImGuiTableColumnFlags_WidthFixed,ui::GetFontSize()*3);
        ui::TableSetupColumn("项目文件 / 跳过原因",ImGuiTableColumnFlags_WidthStretch,.65f);
        ui::TableSetupScrollFreeze(0,1);ui::TableHeadersRow();
        for(const auto& row:st.imports){
            ui::TableNextRow();ui::TableNextColumn();ui::TextWrapped("%s",row.source.c_str());
            ui::TableNextColumn();ui::TextColored(ui::ColorConvertU32ToFloat4(row.success?mint:IM_COL32(250,167,102,255)),
                "%s",row.success?(st.replacementReport?"替换":row.source==row.result?"导入":"转换"):"跳过");
            ui::TableNextColumn();ui::TextWrapped("%s",row.result.c_str());
        }
        ui::EndTable();
    }
    if(ui::Button("关闭")||ui::IsKeyPressed(ImGuiKey_Escape))ui::CloseCurrentPopup();
    ui::EndPopup();
}

struct Inspection {
    std::string name;
    unsigned revision{};
    float yaw{-156},pitch{8},zoom{1},x{},y{},time{};
    int clip{},theme{};
    bool playing{true},turn{};
};

void inspectCanvas(App& app,const Entry& item,Inspection& v,ImVec2 area){
    const auto& p=app.s.project;
    const auto& file=p.assets[item.id];
    if(item.type==Scripts){
        if(ui::BeginChild("##source",area,ImGuiChildFlags_Borders,ImGuiWindowFlags_HorizontalScrollbar))
            ui::TextUnformatted(file.data.data(),file.data.data()+file.data.size());
        ui::EndChild();return;
    }
    auto at=ui::GetCursorScreenPos();
    auto* draw=ui::GetWindowDrawList();
    auto end=ImVec2{at.x+area.x,at.y+area.y};
    ui::InvisibleButton("##media",area);
    if(item.type==Sounds){
        draw->AddRectFilled(at,end,canvas,5);
        preview(app,item,draw,{at.x+.5f*area.x,at.y+.5f*area.y},{area.x-28,area.y*.75f});
        return;
    }
    auto& io=ui::GetIO();
    if(ui::IsItemHovered()){
        ui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if(io.MouseWheel)v.zoom=std::clamp(v.zoom*std::pow(1.14f,io.MouseWheel),.25f,6.f);
    }
    if(ui::IsItemActive()&&ui::IsMouseDragging(0)){
        if(item.type==Meshes){
            v.turn=false;v.yaw=std::remainder(v.yaw-io.MouseDelta.x*.44f,360.f);
            v.pitch=std::clamp(v.pitch+io.MouseDelta.y*.42f,-84.f,84.f);
        }else{
            v.x=std::clamp(v.x+io.MouseDelta.x,-area.x*v.zoom*.5f,area.x*v.zoom*.5f);
            v.y=std::clamp(v.y+io.MouseDelta.y,-area.y*v.zoom*.5f,area.y*v.zoom*.5f);
        }
    }
    auto w=unsigned(std::clamp(area.x,1.f,2048.f)),h=unsigned(std::clamp(area.y,1.f,1400.f));
    auto* texture=app.c.renderLayer(6015,w,h,{.090f,.108f,.14f,1},[&]{
        if(item.type==Images){
            for(unsigned y=0;y<h;y+=24)for(unsigned x=(y/24%2)*24;x<w;x+=48)
                app.c.rect(float(x),float(y),24,24,{.135f,.16f,.20f,1});
            const auto px=dimensions(file);
            float scale=std::min(w/px.x,h/px.y)*v.zoom;
            app.c.sprite(fuya::ImageView{0xf600000000000000ULL+(std::uint64_t(app.s.assetRevision)<<12)+item.id,file.data},
                (w-px.x*scale)*.5f+v.x,(h-px.y*scale)*.5f+v.y,px.x*scale,px.y*scale);
            return;
        }
        // Present the actual mesh through the scene renderer, in an isolated
        // viewport. No temporary entities enter the user's project or history.
        Space view;view.enabled=true;view.adventure=true;view.studioBackdrop=true;view.theme=v.theme;
        view.sun={.62f,.72f,.67f};view.light=1.62f;
        auto& camera=view.camera;
        if(v.turn)v.yaw=std::remainder(v.yaw+io.DeltaTime*22,360.f);
        auto scale=std::max(float(w)/p.width,float(h)/p.height);
        camera.target={};camera.yaw=v.yaw;camera.pitch=v.pitch;camera.follow=false;
        camera.fov=42;camera.distance=3.57f*(p.height*scale/std::min(w,h))/v.zoom;
        const auto& meta=thumbnail(app,item.id);
        auto& obj=view.objects.emplace_back();
        obj.id=1;obj.shape=Mesh3D::Model;obj.mesh=item.name;
        float height=2.f/std::max({1.f,meta.extent.x,meta.extent.z});
        obj.size={height,height,height};obj.color=gltfName(item.name)?0xffffff:0x8caabc;
        if(!meta.clips.empty()){
            auto& clip=meta.clips[v.clip];obj.clip=clip.name;
            if(v.playing)v.time=std::fmod(v.time+io.DeltaTime,std::max(.001f,clip.duration));
            obj.animTime=v.time;
        }
        if(camera.pitch>=0){
            auto& floor=view.objects.emplace_back();
            floor.id=2;floor.shape=Mesh3D::Cylinder;
            floor.pos={0,-height*.5f-.085f,0};floor.size={3,.16f,3};floor.color=0x475974;
        }
        app.c.transform(scale,(w-p.width*scale)*.5f,(h-p.height*scale)*.5f);
        app.c.spatial(p,view,0);
    });
    draw->AddImage(ImTextureRef(reinterpret_cast<ImTextureID>(texture)),at,end);
}

void inspectModal(App& app,const std::vector<Entry>& shown){
    auto& st=app.library;
    const char* title="资源预览###media-preview";
    if(st.openPreview&&app.focusFrames==0&&!(app.guideFocus>0&&app.openPanel[Guide])){
        st.openPreview=false;ui::OpenPopup(title);
    }
    if(!ui::IsPopupOpen(title))return;
    auto* vp=ui::GetMainViewport();
    ui::SetNextWindowPos(vp->GetCenter(),ImGuiCond_Appearing,{.5f,.5f});
    ui::SetNextWindowSize({std::min(912*app.scale,.92f*vp->Size.x),std::min(670*app.scale,.90f*vp->Size.y)},ImGuiCond_Appearing);
    bool open=true;
    if(!ui::BeginPopupModal(title,&open,ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoScrollWithMouse))return;
    std::vector<Entry> files;
    for(auto& i:shown)if(fileType(i.type))files.push_back(i);
    if(std::none_of(files.begin(),files.end(),[&](auto& i){return i.name==st.inspect;})){
        files.clear();
        for(auto& i:collect(app))if(fileType(i.type))files.push_back(i);
    }
    auto it=std::find_if(files.begin(),files.end(),[&](auto& i){return i.name==st.inspect;});
    if(it==files.end()){ui::CloseCurrentPopup();ui::EndPopup();return;}
    const bool nav=ui::IsWindowFocused()&&!ui::GetIO().WantTextInput;
    int index=int(it-files.begin()),count=int(files.size());
    ui::BeginDisabled(count<=1);
    if(ui::Button("上一项")||(nav&&ui::IsKeyPressed(ImGuiKey_LeftArrow)))index=(index+count-1)%count;
    ui::SameLine();ui::TextDisabled("%d / %d",index+1,count);ui::SameLine();
    if(ui::Button("下一项")||(nav&&ui::IsKeyPressed(ImGuiKey_RightArrow)))index=(index+1)%count;
    ui::EndDisabled();
    const auto& item=files[index];
    if(st.inspect!=item.name&&!app.s.running)app.stage.stop();
    st.inspect=item.name;
    static Inspection v;
    if(v.name!=st.inspect||v.revision!=app.s.assetRevision||ui::IsWindowAppearing()){
        v={};v.name=item.name;v.revision=app.s.assetRevision;
    }
    ui::SameLine();ui::TextColored(ui::ColorConvertU32ToFloat4(mint),"%s",item.name.c_str());
    auto metadata=describe(app,item);
    const bool mesh=item.type==Meshes;
    const MeshPreview* info=mesh?&thumbnail(app,item.id):nullptr;
    if(info&&gltfName(item.name))metadata+=std::format("    /    {} 材质段    {} 贴图    {} 关节    {} 动作",
        info->parts,info->textures,info->joints,info->clips.size());
    ui::TextDisabled("%s",metadata.c_str());
    const bool motion=info&&!info->clips.empty();
    const auto size=ui::GetContentRegionAvail();
    inspectCanvas(app,item,v,{std::max(20.f,size.x),std::max(75.f,size.y-ui::GetFrameHeightWithSpacing()*(motion?3:2)-18*app.scale)});
    if(motion){
        if(ui::Button(v.playing?"暂停":"播放"))v.playing=!v.playing;
        ui::SameLine();ui::SetNextItemWidth(std::min(260.f*app.scale,size.x*.37f));
        if(ui::BeginCombo("##clip",info->clips[v.clip].name.c_str())){
            for(int i=0;i<int(info->clips.size());++i){
                ui::PushID(i);
                if(ui::Selectable(info->clips[i].name.c_str(),v.clip==i)){v.clip=i;v.time=0;v.playing=true;}
                ui::PopID();
            }
            ui::EndCombo();
        }
        ui::SameLine();ui::SetNextItemWidth(-1);
        if(ui::SliderFloat("##playhead",&v.time,0.f,std::max(.001f,info->clips[v.clip].duration),"%.2f s",ImGuiSliderFlags_AlwaysClamp))
            v.playing=false;
    }
    if(mesh||item.type==Images){
        if(ui::Button("复位")){v.zoom=1;v.x=v.y=0;v.yaw=-156;v.pitch=8;v.turn=false;}
        if(mesh){
            ui::SameLine();ui::Checkbox("自动旋转",&v.turn);
            ui::SameLine();ui::SetNextItemWidth(104*app.scale);
            ui::Combo("##light",&v.theme,"日光\0黄昏\0夜间\0");
        }
        ui::SameLine();ui::TextDisabled("%.0f%%    %s",100.f*v.zoom,mesh?"拖动旋转，滚轮缩放":"拖动平移，滚轮缩放");
    }else if(item.type==Sounds){
        if(ui::Button("试听"))app.go(Op::PickAsset,item.id);
        ui::SameLine();if(ui::Button("停止试听"))app.stage.stop();
    }else ui::TextDisabled("Lua  /  只读预览");
    ui::Separator();
    if(item.type!=Scripts&&!app.s.running){
        if(ui::Button("替换文件…")){st.replace=item.name;st.restoreLast=false;}
        ui::SameLine();
        if(ui::Button("恢复上一版本…")){st.replace=item.name;st.restoreLast=true;}
        ui::SameLine();
    }
    if(ui::Button("关闭")||ui::IsKeyPressed(ImGuiKey_Escape,false))open=false;
    if(!open){
        if(!app.s.running&&item.type==Sounds)app.stage.stop();
        ui::CloseCurrentPopup();
    }
    ui::EndPopup();
}

void shader(App& app) {
    auto* obj=app.s.selected();
    auto& st=app.library;
    if(!obj||screenSpace(*obj)||(obj->shape!=Shape::Box&&obj->shape!=Shape::Ball)){
        ui::TextDisabled("选择场景中的方块或圆球");
        return;
    }
    if(obj->surface==Surface::Flat){
        ui::TextDisabled("先应用一种着色材质");
        return;
    }
    if(st.scene!=app.s.project.sceneId||st.entity!=obj->id||st.original!=obj->shader){
        st.scene=app.s.project.sceneId;st.entity=obj->id;
        st.original=obj->shader;st.expression=obj->shader.empty()?"color":obj->shader;
    }
    ui::BeginDisabled(app.s.running);
    ui::SetNextItemWidth(-1);
    bool commit=ui::InputText("##expression",&st.expression,ImGuiInputTextFlags_EnterReturnsTrue);
    ui::SetItemTooltip("RGB 表达式，最多 192 字节\ncolor   tint   uv   time   roughness   emission");
    if(ui::Button("编译并应用")||commit)app.applyShader(st.expression);
    const auto nextAction=[](const char* text){
        const float right=ui::GetCursorScreenPos().x+ui::GetContentRegionAvail().x;
        if(ui::GetItemRectMax().x+ui::GetStyle().ItemSpacing.x+ui::CalcTextSize(text).x+2*ui::GetStyle().FramePadding.x<=right)
            ui::SameLine();
        return ui::Button(text);
    };
    if(nextAction("应用脉冲"))app.go(Op::Program,2);
    if(nextAction("恢复默认")){
        app.go(Op::Program,1);
        st.expression="color";
    }
    ui::EndDisabled();
    if(!app.feedback.empty()){
        ui::PushStyleColor(ImGuiCol_Text,app.shaderError?IM_COL32(255,128,119,255):mint);
        ui::TextWrapped("%s",utf8(app.feedback).c_str());
        ui::PopStyleColor();
    }else ui::TextDisabled("%zu / 192 B",st.expression.size());
}
} // namespace

void importProjectFiles(App& app,const std::vector<std::filesystem::path>& paths){
    if(paths.empty()||app.s.document.empty())return;
    if(app.s.running){app.s.say(L"停止试玩后再导入资源",true);return;}
    sync(app);
    auto& st=app.library;
    st.imports.clear();st.selection.clear();st.anchor.clear();
    size_t count{};
    for(const auto& path:paths){
        auto name=utf8(path.filename().wstring());
        if(app.s.addResource(path)){
            ++count;
            auto& asset=app.s.project.assets.back();
            st.imports.push_back({name,asset.name,true});
            st.selection.insert(asset.name);st.anchor=asset.name;
        }else st.imports.push_back({name,utf8(app.s.message),false});
    }
    if(count){
        app.assetIndex=int(app.s.project.assets.size())-1;
        st.folder=All;st.filter.clear();
        app.refresh();sync(app);
    }
    const bool partial=count!=paths.size();
    st.replacementReport=false;st.openReport=partial;
    if(paths.size()>1)app.s.say(L"已导入 "+std::to_wstring(count)+L" / "+std::to_wstring(paths.size())+L" 项",partial);
    else if(count&&st.imports.back().source!=st.imports.back().result)
        app.s.say(L"已转换并导入  "+wide(st.imports.back().result));
    app.revealPanel(Resources);
}

void previewProjectAsset(App& app,int index){
    if(index<0||size_t(index)>=app.s.project.assets.size())return;
    sync(app);
    auto& st=app.library;
    st.inspect=app.s.project.assets[index].name;
    st.openPreview=true;
    app.revealPanel(Resources);
}

void replaceProjectAsset(App& app,int index,bool previous){
    if(app.s.running||index<0||size_t(index)>=app.s.project.assets.size())return;
    auto& cat=app.tools.catalog;
    if(!scanCatalog(cat,app.s)){app.s.say(L"资源库扫描失败  "+wide(cat.error),true);return;}
    auto* entry=cat.find(app.s.project.assets[index].name);
    if(!entry||entry->kind==Kind::Lua)return;
    const auto selected=*entry;
    fs::path source;
    if(previous){
        source=previousAsset(cat,selected);
        if(source.empty()){app.s.say(L"此资源还没有历史版本");return;}
    }else{
        std::vector<wchar_t> path(32768);
        OPENFILENAMEW dlg{};
        dlg.lStructSize=sizeof(dlg);dlg.hwndOwner=app.window;dlg.lpstrTitle=L"替换项目资源";
        dlg.lpstrFile=path.data();dlg.nMaxFile=DWORD(path.size());
        dlg.lpstrFilter=selected.kind==Kind::Image?L"图片\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0\0":
            selected.kind==Kind::Audio?L"音频\0*.wav;*.mp3\0\0":
            gltfName(selected.name)?L"glTF 模型\0*.glb;*.gltf\0\0":L"静态模型\0*.obj;*.fbx\0\0";
        dlg.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
        if(!GetOpenFileNameW(&dlg))return;
        source=path.data();
    }
    const auto prompt=(previous?L"恢复上一版本  "+wide(selected.name):
        L"将 "+wide(selected.name)+L" 替换为 "+source.filename().wstring())+
        L"？\n\n项目内的 "+std::to_wstring(selected.links.size())+
        L" 处引用会同步更新。\n原文件名保持不变，旧版本将备份到 .codex\\asset-history。";
    if(MessageBoxW(app.window,prompt.c_str(),L"Fuya Engine  ·  替换资源",MB_OKCANCEL|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDOK)return;
    if(!replaceAsset(cat,app.s,selected,source)){
        MessageBoxW(app.window,app.s.message.c_str(),L"无法替换资源",MB_OK|MB_ICONWARNING);
        return;
    }
    app.assetIndex=index;app.refresh();
}

void showProjectAsset(App& app,int index){
    if(index<0||index>=int(app.s.project.assets.size()))return;
    app.go(Op::PickAsset,index);
    app.library.lastAsset=-1;
    sync(app);
    // A previous category or search must not hide the newly selected asset.
    app.library.folder=All;
    app.library.filter=app.s.project.assets[index].name;
    app.library.selection={app.library.filter};
    app.library.anchor=app.library.filter;
    app.revealPanel(Resources);
}

void drawLibrary(App& app) {
    sync(app);
    auto& st=app.library;
    Command command;
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{6,5});
    const auto size=ui::GetContentRegionAvail();
    const float font=ui::GetFontSize();
    const auto& assets=app.s.project.assets;
    const bool show3D=app.s.project.space.enabled||std::any_of(assets.begin(),assets.end(),[](const auto& a){return a.kind==Kind::Mesh;});
    const int groupCount=show3D?CategoryCount:Meshes;
    if(st.folder>=groupCount)st.folder=All;
    const bool sidebar=size.x>=590&&size.y>=groupCount*(font+4)+ui::GetFrameHeight()+10;
    toolbar(app,command,sidebar,groupCount);
    // A file dialog can add resources in this frame. Build thumbnail slots
    // before the first card asks for its texture, waveform or mesh.
    if(st.revision!=app.s.assetRevision)sync(app);
    auto all=collect(app);
    if(sidebar){
        std::array<int,CategoryCount> counts{};
        counts[0]=int(all.size());
        for(auto& item:all)++counts[item.type];
        const float sideWidth=std::max(132.f,font*8.6f);
        ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{3,1});
        if(ui::BeginChild("##folders",{sideWidth,0})){
            folders(st,counts,groupCount);
            const auto p=ui::GetWindowPos();
            float x=p.x+ui::GetWindowWidth()-2;
            ui::GetWindowDrawList()->AddLine({x,p.y},{x,p.y+ui::GetWindowHeight()},line);
        }
        ui::EndChild();
        ui::PopStyleVar();
        ui::SameLine();
    }
    std::erase_if(all,[&](const Entry& i){return (st.folder&&st.folder!=i.type)||!matches(i.name,st.filter);});
    if(st.sort)std::stable_sort(all.begin(),all.end(),[&](const Entry& a,const Entry& b){
        if(st.sort==2&&a.type!=b.type)return a.type<b.type;
        return a.name<b.name;
    });
    st.focused=ui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    if(st.focused&&!ui::GetIO().WantTextInput&&!app.s.running&&!ui::IsPopupOpen("",ImGuiPopupFlags_AnyPopup)){
        if(ui::GetIO().KeyCtrl&&ui::IsKeyPressed(ImGuiKey_A,false))selectVisible(app,all,false);
        if(ui::IsKeyPressed(ImGuiKey_Space,false)&&fileType(st.type)&&st.index>=0&&st.index<int(assets.size())){
            st.inspect=assets[st.index].name;st.openPreview=true;
        }
    }
    if(ui::BeginChild("##browser")){
        const auto remaining=ui::GetContentRegionAvail();
        const bool footer=remaining.y>ui::GetFrameHeightWithSpacing()+81&&remaining.x>340;
        const float height=footer?remaining.y-ui::GetFrameHeightWithSpacing():0;
        if(ui::BeginChild("##tiles",{0,height}))grid(app,all,st.rows,command,std::max(90.f,font*5.8f));
        ui::EndChild();
        if(footer)details(app,all,command);
    }
    ui::EndChild();
    ui::PopStyleVar();
    inspectModal(app,all);
    reportModal(app);
    batchPopup(app,all);
    if(!st.replace.empty()){
        auto it=std::find_if(assets.begin(),assets.end(),[&](const auto& file){return file.name==st.replace;});
        if(it!=assets.end())replaceProjectAsset(app,int(it-assets.begin()),st.restoreLast);
        st.replace.clear();
    }
    const int old=int(app.s.project.assets.size());
    command.run(app);
    if(int(app.s.project.assets.size())>old){
        st.folder=0;st.filter.clear();
    }
}

void drawPrefabs(App& app) {
    sync(app);
    auto& space=app.s.project.space;
    if(space.enabled){
        ui::BeginDisabled(app.s.running);
        if(ui::Button("打开 3D 预制体工坊"))app.openPrefab3D=true;
        ui::SetItemTooltip("按住 Ctrl 多选对象，在工坊中提取母版");
        if(ui::GetContentRegionAvail().x>22*ui::GetFontSize())ui::SameLine();
        ui::TextDisabled("母版部件  %zu / 1024",space.prototypes.size());
        ui::Separator();
        for(auto& root:space.prototypes)if(root.id==root.prefab.model){
            ui::PushID(root.id);
            int total=0;
            for(auto& obj:space.objects)if(obj.prefab.model==root.id&&obj.id==obj.prefab.instance)++total;
            if(ui::Selectable((root.prefab.label+"      /      "+std::to_string(total)+" 个实例").c_str())){
                app.prefabFocus=root.id;app.openPrefab3D=true;
            }
            ui::PopID();
        }
        ui::EndDisabled();
        if(!app.s.selected()&&app.s.project.prefabs.empty())return;
        ui::SeparatorText("二维预制体");
    }
    auto& st=app.library;
    auto* selected=app.s.selected();
    const float width=ui::GetContentRegionAvail().x;
    Command command;
    ui::BeginDisabled(app.s.running||!selected);
    if(ui::Button("保存为预制体"))command={Op::MakePrefab};
    ui::BeginDisabled(!selected||!selected->prefab);
    ui::SameLine();
    if(width>=540){
        if(ui::Button("同步到全部实例"))command={Op::SyncPrefab};
        ui::SameLine();
        if(ui::Button("还原实例"))command={Op::RevertPrefab};
        ui::SameLine();
        if(ui::Button("解除关联"))command={Op::Detach};
    }else{
        if(ui::Button("实例操作"))ui::OpenPopup("##actions");
        if(ui::BeginPopup("##actions")){
            if(ui::MenuItem("同步到全部实例"))command={Op::SyncPrefab};
            if(ui::MenuItem("还原实例"))command={Op::RevertPrefab};
            if(ui::MenuItem("解除关联"))command={Op::Detach};
            ui::EndPopup();
        }
    }
    ui::EndDisabled();
    ui::EndDisabled();
    if(ui::GetCursorScreenPos().x+width-ui::GetItemRectMax().x>6*ui::GetFontSize())ui::SameLine();
    search(st.prefabFilter,ui::GetContentRegionAvail().x);
    std::vector<Entry> models;
    for(auto& e:app.s.project.prefabs)
        if(matches(e.name,st.prefabFilter))models.push_back({Templates,e.id,e.name});
    if(ui::BeginChild("##models")){
        if(app.s.project.prefabs.empty())ui::TextDisabled("选择对象后可保存为预制体");
        else grid(app,models,false,command,111);
    }
    ui::EndChild();
    command.run(app);
}

void drawMaterials(App& app) {
    sync(app);
    if(app.s.project.space.enabled){materialStudio(app);return;}
    Command command;
    const auto size=ui::GetContentRegionAvail();
    std::vector<Entry> gallery;
    for(int i=0;i<5;++i)gallery.push_back({Surfaces,i,materials[i]});
    const bool horizontal=size.x>=700;
    if(ui::BeginChild("##surfaces",{horizontal?size.x-std::clamp(size.x*.35f,276.f,390.f):0,
                                     horizontal?0.f:std::clamp(size.y*.5f,82.f,125.f)})){
        grid(app,gallery,false,command,75,132);
    }
    ui::EndChild();
    if(horizontal)ui::SameLine();
    if(ui::BeginChild("##program")){
        ui::TextColored(ui::ColorConvertU32ToFloat4(blue),"HLSL 像素着色器");
        shader(app);
    }
    ui::EndChild();
    command.run(app);
}
} // namespace studio
