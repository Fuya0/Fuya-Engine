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
        if(object)app.select3D(object);
        if(graphNode){focusGraphNode(graphNode);app.revealPanel(GraphView);}
        if(operation)app.go(*operation,arg);
    }
};
bool matches(std::string_view name,const std::string& pattern) {
    const auto lower=[](char c){return c>='A'&&c<='Z'?c+32:int(c);};
    return pattern.empty() || std::search(name.begin(),name.end(),pattern.begin(),pattern.end(),
        [&](char a,char b){return lower(a)==lower(b);})!=name.end();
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
            sampleGltf(model,"idle",.05f,vertices);
            const float extent=std::max({model.extent.x,model.extent.y,model.extent.z,.01f});
            float k=model.extent.y/extent;
            for(auto& v:vertices)v.pos=v.pos*k;
        }else if(file.parsedObj)vertices=*file.parsedObj;
        else if(!parseObj(file.data,vertices,error))return;
        faces=int(vertices.size()/3);
        std::array<ImU32,side*side> colors{};
        std::array<float,side*side> depth;
        depth.fill(-100);
        auto project=[](V3 p){
            const float x=.8f*p.x+.6f*p.z;
            const float z=.6f*p.x-.8f*p.z;
            return V3{(.5f+.62f*x)*side,(.5f+.62f*(.4f*z-.9165f*p.y))*side,.9165f*z+.4f*p.y};
        };
        auto cross=[](V3 a,V3 b){return a.x*b.y-a.y*b.x;};
        // Bound the offline work even for thousands of overlapping faces.
        int stride=std::max(1,(faces+8191)/8192);
        for(int i=0;i<faces;i+=stride){
            const auto* triangle=vertices.data()+3*i;
            auto a=project(triangle[0].pos),b=project(triangle[1].pos),c=project(triangle[2].pos);
            V3 u=b-a,v=c-a,n=triangle->normal;
            const float area=cross(u,v);
            if(std::abs(area)<1e-6f)continue;
            const int l=std::max(0,int(std::min({a.x,b.x,c.x}))),t=std::max(0,int(std::min({a.y,b.y,c.y})));
            const int r=std::min(side-1,int(std::max({a.x,b.x,c.x}))),h=std::min(side-1,int(std::max({a.y,b.y,c.y})));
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
    int count{};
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
            if(!bound(&e,entry))continue;
            ui::PushID(++count);
            const auto text=sc->sceneName+"  /  "+e.name;
            if(ui::MenuItem(text.c_str(),nullptr,false,!app.s.running))
                command={Op::Select,e.id,sc->sceneId};
            ui::PopID();
        }
    }
    for(auto& e:app.s.project.prefabs)if(bound(&e,entry)){
        ++count;ui::TextDisabled("预制体  /  %s",e.name.c_str());
    }
    if(!count)ui::TextDisabled("暂无引用");
    ui::EndMenu();
}

void context(App& app,const Entry& entry,Command& command) {
    auto* e=app.s.selected();
    const bool free=!app.s.running;
    const bool linked=bound(e,entry);
    if(entry.type==Surfaces){
        if(ui::MenuItem("应用到选中对象",nullptr,false,free&&e))command={Op::Paint,entry.id};
    }else if(entry.type==Templates){
        if(ui::MenuItem("放置实例",nullptr,false,free))command={Op::PlacePrefab,entry.id};
        if(ui::MenuItem("同步至全部实例",nullptr,false,free&&linked))command={Op::SyncPrefab};
        if(ui::MenuItem("还原选中实例",nullptr,false,free&&linked))command={Op::RevertPrefab};
        if(ui::MenuItem("解除实例关联",nullptr,false,free&&linked))command={Op::Detach};
    }else{
        if(entry.type==Scripts&&ui::MenuItem("编辑脚本"))command={Op::EditScript,entry.id};
        if(entry.type==Sounds){
            if(ui::MenuItem("试听"))command={Op::PickAsset,entry.id};
            if(ui::MenuItem("停止试听",nullptr,false,free))app.stage.stop();
        }
        if(entry.type==Images&&app.s.project.space.adventure){
            if(ui::BeginMenu("绑定到 3D 材质",free&&paintTarget(app))){
                for(int i=0;i<5;++i)if(ui::MenuItem(mapTitles[i]))assignTexture(app,i,entry.name);
                ui::EndMenu();
            }
            if(ui::MenuItem("制作贴图"))app.revealPanel(Materials);
        }
        if(entry.type==Meshes){
            if(ui::MenuItem("实例化模型",nullptr,false,free&&app.s.project.space.enabled))command={Op::Bind,entry.id};
        }else{
            if(ui::MenuItem("绑定资源",nullptr,false,free&&(e||entry.type==Images)))command={Op::Bind,entry.id};
            if(ui::MenuItem("解除绑定",nullptr,false,free&&linked))command={Op::Unbind,entry.type-1};
        }
        if(ui::MenuItem("复制资源名"))ui::SetClipboardText(entry.name.c_str());
        if(ui::MenuItem("打开工程目录"))command={Op::Folder};
    }
    locate(app,entry,command);
    if(entry.type!=Surfaces){
        ui::Separator();
        if(ui::BeginMenu("从工程移除",free)){
            if(entry.type==Templates){
                ui::TextDisabled("保留实例并解除关联");
                if(ui::MenuItem("移除预制体"))command={Op::RemovePrefab,entry.id};
            }else{
                ui::TextDisabled("保留磁盘文件，清空撤销历史");
                if(ui::MenuItem("移除资源"))command={Op::RemoveAsset};
            }
            ui::EndMenu();
        }
    }
}

void card(App& app,const Entry& item,ImVec2 size,bool row,Command& command) {
    auto& st=app.library;
    auto* e=app.s.selected();
    const bool attached=bound(e,item);
    ui::PushID(item.type);
    ui::PushID(item.id);
    auto* draw=ui::GetWindowDrawList();
    const ImVec2 p=ui::GetCursorScreenPos(),end{p.x+size.x,p.y+size.y};
    const bool activate=ui::InvisibleButton("##tile",size,ImGuiButtonFlags_EnableNav);
    const bool hovered=ui::IsItemHovered();
    const bool doubleClick=hovered&&ui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    if(activate||doubleClick||ui::IsItemClicked()||ui::IsItemClicked(ImGuiMouseButton_Right)){
        st.type=item.type;st.index=item.id;
        if(fileType(item.type))st.lastAsset=app.assetIndex=item.id;
    }
    if(ui::IsItemVisible()){
        const bool selected=st.type==item.type&&st.index==item.id;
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
    }else if(doubleClick){
        if(item.type==Scripts)command={Op::EditScript,item.id};
        if(!app.s.running&&item.type==Images&&paintTarget(app))assignTexture(app,0,item.name);
        else if(!app.s.running&&(item.type==Images||(item.type==Meshes&&app.s.project.space.enabled)))command={Op::Bind,item.id};
        if(item.type==Templates&&!app.s.running)command={Op::PlacePrefab,item.id};
    }else if(activate&&item.type==Sounds)command={Op::PickAsset,item.id};

    if(hovered&&ui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)&&ui::BeginTooltip()){
        ui::TextUnformatted(item.name.c_str());
        ui::TextDisabled("%s",describe(app,item).c_str());
        if(item.type==Images){
            const auto dimensionsPx=dimensions(app.s.project.assets[item.id]);
            const float k=std::min(180.f/dimensionsPx.x,135.f/dimensionsPx.y);
            if(auto srv=app.thumbnail(item.id))
                ui::Image(ImTextureRef(reinterpret_cast<ImTextureID>(srv)),{dimensionsPx.x*k,dimensionsPx.y*k});
        }
        constexpr const char* tips[]{"","双击绑定图片","点击试听","双击编辑脚本","点击应用材质","双击放置实例","双击实例化模型"};
        static_assert(std::size(tips)==CategoryCount);
        if(item.type==Meshes){
            auto p0=ui::GetCursorScreenPos();
            ui::Dummy({136,136});
            thumbnail(app,item.id).draw(ui::GetWindowDrawList(),{p0.x+68,p0.y+68},136);
        }
        if(item.type==Meshes&&!app.s.project.space.enabled)ui::TextDisabled("请先切换到 3D 场景");
        else if(!app.s.running)ui::TextDisabled("%s   ·   可拖入场景",tips[item.type]);
        if(attached)ui::TextColored(ui::ColorConvertU32ToFloat4(mint),"已应用到 %s",e->name.c_str());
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
            card(app,items[index],{width,height},rows,command);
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
    if(ui::Button("+ 导入"))importMany(app);
    ui::SetItemTooltip("Ctrl 或 Shift 多选    /    PNG、PCM WAV、Lua、OBJ 或自包含 glTF/GLB");
    if(width>401&&app.s.project.space.adventure){
        ui::SameLine();
        if(ui::Button("制作贴图"))app.revealPanel(Materials);
        ui::SetItemTooltip("生成可平铺的基色、法线和遮蔽 / 粗糙度 / 金属度贴图");
    }else if(width>515){
        ui::SameLine();
        ui::BeginDisabled(!app.s.selected());
        if(ui::Button("+ Lua"))command={Op::NewScript};
        ui::EndDisabled();
        ui::SetItemTooltip("为选中的对象创建脚本");
    }
    ui::EndDisabled();
    if(!sidebar&&width>270){
        ui::SameLine();
        ui::SetNextItemWidth(111);
        ui::Combo("##group",&st.folder,groups,groupCount);
    }
    if(width>640){
        ui::SameLine();
        if(ui::Button("工程目录"))command={Op::Folder};
    }
    if(width>420){
        ui::SameLine();
        ui::SetNextItemWidth(100);
        ui::Combo("##sort",&st.sort,"默认排序\0名称排序\0类型排序\0");
    }
    if(width>168)ui::SameLine();
    search(st.filter,ui::GetContentRegionAvail().x-ui::GetFrameHeight()-ui::GetStyle().ItemSpacing.x);
    ui::SameLine();
    modeSwitch(st.rows);
    if(width<=270){
        ui::SetNextItemWidth(-1);
        ui::Combo("##compact",&st.folder,groups,groupCount);
    }
}

void details(App& app,const std::vector<Entry>& all,Command& command) {
    auto& st=app.library;
    const auto it=std::find_if(all.begin(),all.end(),[&](const auto& t){return st.type==t.type&&st.index==t.id;});
    ui::AlignTextToFramePadding();
    if(it==all.end()){
        ui::TextDisabled("%s    /    %d 项",groups[st.folder],int(all.size()));
        if(ui::GetContentRegionAvail().x>475){
            ui::SameLine(0,19);
            ui::TextDisabled("拖入场景应用    ·    右键查找引用");
        }
        return;
    }
    const auto& item=*it;
    auto* e=app.s.selected();
    if(item.type==Sounds){
        if(ui::Button("试听"))command={Op::PickAsset,item.id};
        ui::SameLine();
        if(!app.s.running){
            if(ui::Button("停止"))app.stage.stop();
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
            if(ui::Button("实例化模型"))command={Op::Bind,item.id};
            ui::EndDisabled();
        }else if(item.type==Images&&paintTarget(app)){
            if(ui::Button("应用基色"))assignTexture(app,0,item.name);
        }else if(bound(e,item)){
            if(ui::Button("解除绑定"))command={Op::Unbind,item.type-1};
        }else{
            ui::BeginDisabled(!e&&item.type!=Images);
            if(ui::Button("绑定"))command={Op::Bind,item.id};
            ui::EndDisabled();
        }
        ui::SameLine();
    }
    ui::TextDisabled("%s    /    %s",item.name.c_str(),describe(app,item).c_str());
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
    if(ui::Button("编译")||commit)app.applyShader(st.expression);
    ui::SameLine();
    if(ui::Button("脉冲示例"))app.go(Op::Program,2);
    ui::SameLine();
    if(ui::Button("还原")){
        app.go(Op::Program,1);
        st.expression="color";
    }
    ui::EndDisabled();
    if(!app.feedback.empty()){
        ui::PushStyleColor(ImGuiCol_Text,app.shaderError?IM_COL32(255,128,119,255):mint);
        ui::TextWrapped("%s",utf8(app.feedback).c_str());
        ui::PopStyleColor();
    }else ui::TextDisabled("HLSL   /   %zu / 192 B",st.expression.size());
}
} // namespace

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
        if(ui::Button("打开三维预制体工坊"))app.openPrefab3D=true;
        ui::SameLine();ui::TextDisabled("母版部件  %zu / 1024",space.prototypes.size());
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
        if(space.prototypes.empty())ui::TextDisabled("Ctrl 选择多个三维对象，在工坊中提取母版");
        ui::EndDisabled();
        if(!app.s.selected()&&app.s.project.prefabs.empty())return;
        ui::SeparatorText("二维预制体");
    }
    auto& st=app.library;
    auto* selected=app.s.selected();
    const float width=ui::GetContentRegionAvail().x;
    Command command;
    ui::BeginDisabled(app.s.running||!selected);
    if(ui::Button("+ 保存预制体"))command={Op::MakePrefab};
    ui::BeginDisabled(!selected||!selected->prefab);
    ui::SameLine();
    if(width>=540){
        if(ui::Button("同步到全部"))command={Op::SyncPrefab};
        ui::SameLine();
        if(ui::Button("还原实例"))command={Op::RevertPrefab};
        ui::SameLine();
        if(ui::Button("解除关联"))command={Op::Detach};
    }else{
        if(ui::Button("实例操作"))ui::OpenPopup("##actions");
        if(ui::BeginPopup("##actions")){
            if(ui::MenuItem("同步到全部"))command={Op::SyncPrefab};
            if(ui::MenuItem("还原实例"))command={Op::RevertPrefab};
            if(ui::MenuItem("解除关联"))command={Op::Detach};
            ui::EndPopup();
        }
    }
    ui::EndDisabled();
    ui::EndDisabled();
    if(width>350)ui::SameLine();
    search(st.prefabFilter,ui::GetContentRegionAvail().x);
    std::vector<Entry> models;
    for(auto& e:app.s.project.prefabs)
        if(matches(e.name,st.prefabFilter))models.push_back({Templates,e.id,e.name});
    if(ui::BeginChild("##models")){
        if(app.s.project.prefabs.empty())ui::TextDisabled("选中一个场景对象，点击保存预制体");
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
        ui::TextColored(ui::ColorConvertU32ToFloat4(blue),"像素着色器    /    HLSL");
        shader(app);
    }
    ui::EndChild();
    command.run(app);
}
} // namespace studio
