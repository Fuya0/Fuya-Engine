// Project browser helpers. Native multi-selection only reads the files
// explicitly chosen by the author. Import and replace share a single filter.
std::vector<fs::path> pickFiles(App& app,const wchar_t* title){
    if(app.s.running)return {};
    std::vector<wchar_t> names(65536);
    const auto directory=app.s.document.parent_path();
    OPENFILENAMEW dlg{};
    dlg.lStructSize=sizeof(dlg);dlg.hwndOwner=app.window;
    dlg.lpstrTitle=title;
    dlg.lpstrInitialDir=directory.c_str();dlg.lpstrFile=names.data();dlg.nMaxFile=DWORD(names.size());
    dlg.lpstrFilter=L"支持的资源\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.wav;*.mp3;*.lua;*.obj;*.gltf;*.glb;*.fbx\0"
        L"图片\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0音频\0*.wav;*.mp3\0"
        L"模型\0*.obj;*.glb;*.gltf;*.fbx\0脚本\0*.lua\0\0";
    dlg.Flags=OFN_EXPLORER|OFN_ALLOWMULTISELECT|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetOpenFileNameW(&dlg)){
        if(CommDlgExtendedError())app.s.say(L"无法读取选择，请分批导入。",true);
        return {};
    }
    fs::path first=names.data();
    const wchar_t* p=names.data()+first.native().size()+1;
    std::vector<fs::path> paths;
    if(!*p)paths.push_back(first);
    else for(;*p;p+=std::wcslen(p)+1)paths.push_back(first/p);
    return paths;
}

using MapSlot=std::string Object3D::*;
constexpr MapSlot slots[]{&Object3D::albedoMap,&Object3D::normalMap,&Object3D::metalRoughMap,
                          &Object3D::aoMap,&Object3D::emissiveMap};
constexpr const char* mapTitles[]{"基色","法线","金属 / 粗糙","遮蔽","自发光"};
Object3D* paintTarget(App& app){
    auto& space=app.s.project.space;
    auto* obj=space.find(app.object3D);
    return space.enabled&&obj&&obj->role!=Role3D::Light?obj:nullptr;
}
void assignTexture(App& app,int slot,const std::string& name){
    auto* obj=paintTarget(app);
    if(app.s.running||!obj||obj->*slots[slot]==name)return;
    app.s.mark();
    obj->liveSurface=0;obj->*slots[slot]=name;
    if(!name.empty()){
        if(slot==0)obj->color=0xffffff;
        if(slot==2){obj->authoredMaterial=false;obj->metallic=1;obj->roughness=1;}
        if(slot==4&&obj->glow==0)obj->glow=1;
    }
    app.s.say(wide(obj->name)+L"    /    "+wide(mapTitles[slot])+L"    "+(name.empty()?L"已移除贴图":wide(name)));
}

struct TileStyle {
    int kind{};
    float base[3]{.17f,.38f,.44f};
    float trim[3]{.97f,.70f,.28f};
    float depth{.58f},rough{.38f},metal{.78f},repeat{1};
    static TileStyle preset(int k){
        if(k==1)return {1,{.34f,.29f,.24f},{.84f,.74f,.56f},.75f,.84f,0,3};
        if(k==2)return {2,{.24f,.08f,.04f},{.87f,.52f,.23f},.37f,.65f,0,2};
        if(k==3)return {3,{.05f,.16f,.30f},{.30f,.93f,.90f},.49f,.30f,.15f,1};
        return {};
    }
    // Periodic functions on a unit square ensure the derivatives match at seams.
    float field(float u,float v)const{
        constexpr float tau=6.28318530718f;
        float x=u*tau,y=v*tau;
        auto band=[](float d,float k){return std::clamp(1.f-std::abs(d)*k,0.f,1.f);};
        switch(kind){
            case 1:{
                float brick=u*2+float(int(v*4)&1)*.5f;
                float grout=std::min(std::abs(std::sin(brick*tau*.5f)),std::abs(std::sin(y*2)));
                return std::min(1.f,grout*4)*(.83f+.08f*std::sin(3*x-4*y)+.08f*std::sin(13*x+9*y));
            }
            case 2:{
                float ring=std::sin(4*x+std::sin(y)+.25f*std::cos(2*y+3*x));
                return .5f+.28f*ring+.14f*std::sin(12*ring+x)+.07f*std::cos(24*x+2*y);
            }
            case 3:return .22f+.78f*band(std::sin(x+.54f*std::sin(y))+std::cos(2*y+.35f*std::cos(3*x)),4);
            default:{
                float dx=std::abs(u-.5f),dy=std::abs(v-.5f);
                return std::max({band(std::hypot(dx,dy)-.305f,41),band(std::max(dx,dy)-.445f,60),
                                  band(dx+dy-.23f,22),band(std::hypot(dx-.36f,dy-.36f)-.027f,50)});
            }
        }
    }
    // Channels are RGB, tangent-space XYZ and packed occlusion/roughness/metallic.
    std::array<V3,3> texel(float u,float v)const{
        constexpr float offset=1.f/256;
        float h=field(u,v);
        float x=(field(u-offset,v)-field(u+offset,v))*depth*4;
        float y=(field(u,v+offset)-field(u,v-offset))*depth*4;
        float k=.5f/std::sqrt(1+x*x+y*y);
        V3 a{base[0],base[1],base[2]},b{trim[0],trim[1],trim[2]};
        return {a+(b-a)*h,V3{.5f+x*k,.5f+y*k,.5f+k},
                V3{1-depth*(1-h)*.47f,rough*(1-.3f*h),metal*(.45f+.55f*h)}};
    }
};

std::array<Asset,3> makeTiles(const TileStyle& style,const std::string& id){
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))
        throw std::runtime_error("WIC unavailable");
    constexpr UINT n=256;
    std::array<std::vector<BYTE>,3> buffers;
    for(auto& pixels:buffers)pixels.reserve(n*n*3);
    for(unsigned y=0;y<n;++y)for(unsigned x=0;x<n;++x){
        auto maps=style.texel((x+.5f)/n,(y+.5f)/n);
        for(size_t i=0;i<maps.size();++i){
            for(float v:{maps[i].z,maps[i].y,maps[i].x})
                buffers[i].push_back(BYTE(std::clamp(v*255+.5f,0.f,255.f)));
        }
    }
    std::array<Asset,3> result;
    const char* suffix[]{"-base.png","-normal.png","-orm.png"};
    for(int i=0;i<3;++i)result[i]={id+suffix[i],Kind::Image,pngTile(*factory.Get(),buffers[i],n)};
    return result;
}

auto makeTiles(const SurfaceGraph& graph,const std::string& id){return bakeSurface(graph,id);}
bool bakeTile(App& app,const auto& style,bool apply){
    auto& s=app.s;
    auto& p=s.project;
    auto* obj=paintTarget(app);
    if(s.running||(apply&&!obj))return false;
    if(p.assets.size()>4093)return s.say(L"至少需要 3 个空余资源位置",true);
    try{
        std::string id;
        auto taken=[&]{
            for(auto suffix:{"-base.png","-normal.png","-orm.png","-emission.png"}){
                auto name=id+suffix;
                for(auto& a:p.assets)if(a.name.size()==name.size()&&matches(a.name,name))return true;
                if(fs::exists(s.document.parent_path()/L"assets"/name))return true;
            }
            return false;
        };
        int index=1;
        do{id=std::format("material-{:03}",index++);}while(taken());
        auto maps=makeTiles(style,id);
        if(p.assets.size()+maps.size()>4096)return s.say(L"没有足够的空余资源位置",true);
        size_t bytes{};
        for(auto& a:p.assets)bytes+=a.data.size();
        for(auto& a:maps)bytes+=a.data.size();
        if(bytes>512u*1024*1024)return s.say(L"资源总量超过 512 MiB",true);
        p.assets.reserve(p.assets.size()+maps.size());
        if(apply){
            s.mark();
            if constexpr(std::is_same_v<std::decay_t<decltype(style)>,SurfaceGraph>)bindSurface(*obj,style,maps);
            else{
                obj->liveSurface=0;obj->authoredMaterial=false;obj->color=0xffffff;
                obj->metallic=1;obj->roughness=1;obj->uvScale=style.repeat;
                obj->albedoMap=maps[0].name;obj->normalMap=maps[1].name;
                obj->metalRoughMap=obj->aoMap=maps[2].name;
            }
        }
        app.assetIndex=int(p.assets.size());
        for(auto& map:maps)p.assets.push_back(std::move(map));
        ++s.assetRevision;s.dirty=true;
        app.library.folder=Images;app.library.filter=id;
        app.refresh();
        return s.say(wide(id)+L" 已生成 "+std::to_wstring(maps.size())+L" 张 PNG"+(apply?L"，撤销绑定会保留贴图":L"")+L"。请保存项目");
    }catch(const std::exception& e){return s.say(L"贴图生成失败："+wide(e.what()),true);}
}
void tilePreview(const TileStyle& style,float side){
    constexpr int grid=54;
    auto p=ui::GetCursorScreenPos();
    ui::Dummy({side,side});
    auto* dl=ui::GetWindowDrawList();
    auto point=[&](int x,int y){return ImVec2{std::floor(p.x+x*side/grid),std::floor(p.y+y*side/grid)};};
    for(int y=0;y<grid;++y)for(int x=0;x<grid;++x){
        auto maps=style.texel((x+.5f)/grid,(y+.5f)/grid);
        auto n=maps[1]*2-V3{1,1,1};
        float light=.5f+.58f*(n.z*.72f-n.x*.48f+n.y*.5f);
        V3 c=maps[0]*(light*maps[2].x);
        dl->AddRectFilled(point(x,y),point(x+1,y+1),ui::ColorConvertFloat4ToU32({c.x,c.y,c.z,1}));
    }
    dl->AddRect(p,{p.x+side,p.y+side},line,4);
}

void materialNext(const char* label){
    const auto& style=ui::GetStyle();
    float right=ui::GetCursorScreenPos().x+ui::GetContentRegionAvail().x;
    float end=ui::GetItemRectMax().x+style.ItemSpacing.x+2*style.FramePadding.x+ui::CalcTextSize(label).x;
    if(end<=right)ui::SameLine();
}

void assignMaps(App& app){
    const auto* o=paintTarget(app);
    if(!o){
        ui::TextWrapped("选择可应用贴图的 3D 对象");
        return;
    }
    ui::TextWrapped("目标    %s",o->name.c_str());
    if(o->liveSurface)ui::TextWrapped("更改贴图将解除实时绑定");
    for(int i=0;i<5;++i){
        const auto& value=o->*slots[i];
        ui::PushID(i);
        ui::SetNextItemWidth(-94*app.scale);
        if(ui::BeginCombo(mapTitles[i],value.empty()?"未绑定":value.c_str())){
            if(ui::Selectable("移除贴图",value.empty()))assignTexture(app,i,{});
            for(const auto& a:app.s.project.assets)if(a.kind==Kind::Image){
                if(ui::Selectable(a.name.c_str(),value==a.name))assignTexture(app,i,a.name);
            }
            ui::EndCombo();
        }
        ui::SetItemTooltip("%s",i==2?"G 通道为粗糙度，B 通道为金属度":"可从资源库拖入 PNG");
        if(ui::BeginDragDropTarget()){
            if(auto* payload=ui::AcceptDragDropPayload("FUYA_ASSET")){
                int index=*static_cast<const int*>(payload->Data);
                auto& files=app.s.project.assets;
                if(index>=0&&index<int(files.size())&&files[index].kind==Kind::Image)
                    assignTexture(app,i,files[index].name);
            }
            ui::EndDragDropTarget();
        }
        ui::PopID();
    }
}

void classicTiles(App& app){
    static TileStyle style;
    auto scale=app.scale;
    auto available=ui::GetContentRegionAvail();
    const bool split=available.x>758*scale;
    const float left=split?std::min(536*scale,available.x*.61f):available.x;
    ui::PushStyleVar(ImGuiStyleVar_FramePadding,{6*scale,2*scale});
    ui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{6*scale,3*scale});
    ui::BeginDisabled(app.s.running);
    if(ui::BeginChild("##recipe",{left,split?0.f:251*scale})){
        ui::TextColored(ui::ColorConvertU32ToFloat4(blue),"256 × 256");
        ui::SameLine();
        // Leave space for both actions even when the dock is shallow.
        float actions=ui::CalcTextSize("生成贴图").x+ui::CalcTextSize("生成并应用").x
            +4*ui::GetStyle().FramePadding.x+2*ui::GetStyle().ItemSpacing.x;
        bool inlineActions=ui::GetContentRegionAvail().x>actions+130*scale;
        ui::SetNextItemWidth(inlineActions?-actions:-1.f);
        int kind=style.kind;
        if(ui::Combo("##surfaceTemplate",&kind,"鎏金纹章\0砌石\0木纹\0冰脉\0"))style=TileStyle::preset(kind);
        if(inlineActions)ui::SameLine();
        if(ui::Button("生成贴图"))bakeTile(app,style,false);
        ui::SetItemTooltip("生成基色、法线和 ORM 贴图\nORM 通道依次为遮蔽、粗糙度、金属度");
        materialNext("生成并应用");
        ui::BeginDisabled(!paintTarget(app));
        if(ui::Button("生成并应用"))bakeTile(app,style,true);
        ui::EndDisabled();
        if(ui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
            if(auto* o=paintTarget(app))ui::SetTooltip("替换 %s 的贴图并解除实时绑定",o->name.c_str());
            else ui::SetTooltip("请先选择可应用贴图的 3D 对象");
        }
        const bool sideBySide=left>=360*scale;
        float side=std::min(154*scale,std::max(90*scale,left*.29f));
        if(sideBySide){tilePreview(style,side);ui::SameLine();}
        ui::BeginGroup();
        ui::PushItemWidth(-76*scale);
        ui::ColorEdit3("底色",style.base,ImGuiColorEditFlags_DisplayHex);
        ui::ColorEdit3("纹饰",style.trim,ImGuiColorEditFlags_DisplayHex);
        ui::SliderFloat("深度",&style.depth,0,1,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        ui::SliderFloat("粗糙度",&style.rough,.05f,1,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        ui::SliderFloat("金属度",&style.metal,0,1,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        ui::SliderFloat("平铺",&style.repeat,.1f,16,"%.1f",ImGuiSliderFlags_AlwaysClamp);
        ui::PopItemWidth();
        ui::EndGroup();
        if(!sideBySide)tilePreview(style,side);
    }
    ui::EndChild();
    if(split)ui::SameLine();
    if(ui::BeginChild("##channels"))assignMaps(app);
    ui::EndChild();
    ui::EndDisabled();
    ui::PopStyleVar(2);
}


#include "scan_panel.inl"
#include "surface_board.inl"
