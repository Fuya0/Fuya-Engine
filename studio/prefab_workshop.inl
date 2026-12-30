// Included by newspace.cpp in namespace studio. The preview uses the same
// D3D11 draw path and material graph as runtime, without loading game scripts.
namespace {
struct Workshop {
    int model{},selected{};
    float bearing{-28},elevation{19},distance{1},yaw{},factor{1};
    V3 position{};
    bool ground{true},isError{},showInstance{};
    std::string label,rename,filter,status;
    std::unique_ptr<Project> external;
    void note(std::string message,bool failed=false){status=std::move(message);isError=failed;}
    void setModel(const Space& m,int key){
        auto* p=prefab3d::master(m,key);
        model=p?key:0;rename=p?p->prefab.label:std::string{};
        selected=0;showInstance=false;distance=1;
    }
    void chooseInstance(const Space& m,int id){
        auto* o=m.find(id);
        if(!o||o->prefab.model!=model)return;
        auto* root=m.find(o->prefab.instance);
        if(!root)return;
        selected=id;position=root->pos;yaw=root->prefab.yaw;factor=root->prefab.scale;
        ground=false;showInstance=true;
    }
};
struct AssemblyBounds {
    V3 lo{1.e7f,1.e7f,1.e7f},hi{-1.e7f,-1.e7f,-1.e7f};
    void include(const Object3D& obj){
        V3 a=obj.pos-obj.size*.5f,b=obj.pos+obj.size*.5f;
        lo={std::min(lo.x,a.x),std::min(lo.y,a.y),std::min(lo.z,a.z)};
        hi={std::max(hi.x,b.x),std::max(hi.y,b.y),std::max(hi.z,b.z)};
    }
    V3 center()const{return (hi+lo)*.5f;}
    float radius()const{return std::max(.35f,.5f*std::hypot(hi.x-lo.x,hi.y-lo.y,hi.z-lo.z));}
};
void workshopPreview(App& app,Workshop& w,int instance){
    auto& project=app.s.project;auto& scene=project.space;
    Space view;view.enabled=true;view.adventure=true;view.surfaces=scene.surfaces;
    view.camera.follow=false;view.light=1.29f;view.sun={-.47f,.7f,-.5f};
    AssemblyBounds bounds;
    auto& parts=instance?scene.objects:scene.prototypes;
    for(auto& part:parts)if(part.prefab.model==w.model&&part.prefab.instance==instance){
        auto& obj=view.objects.emplace_back(part);obj.streamed=false;
        bounds.include(obj);
    }
    if(view.objects.empty())return;
    V3 extent=bounds.hi-bounds.lo,center=bounds.center();
    float radius=bounds.radius();
    for(auto& obj:view.objects)obj.pos=obj.pos-center;
    view.camera.target={};view.camera.yaw=w.bearing;view.camera.pitch=w.elevation;
    view.camera.distance=radius*2.88f*w.distance;view.camera.fov=50;
    auto& stand=view.objects.emplace_back();
    stand.id=-900;stand.pos={0,bounds.lo.y-center.y-radius*.078f,0};stand.shape=Mesh3D::Cylinder;
    stand.size={2.35f*radius,.15f*radius,2.35f*radius};stand.color=0x324259;
    unsigned tw=unsigned(std::clamp(ui::GetContentRegionAvail().x,64.f,1400.f));
    float ratio=float(project.width)/float(project.height);
    unsigned th=unsigned(std::clamp(tw/ratio,1.f,1600.f));
    auto* tex=app.c.renderLayer(6014,tw,th,{.07f,.1f,.15f,1},[&]{
        app.c.transform(float(tw)/project.width,0,0);
        app.c.spatial(project,view,app.artClock,0);
    });
    ui::Image((ImTextureID)(uintptr_t)tex,{float(tw),float(th)});
    if(ui::IsItemHovered()){
        auto& io=ui::GetIO();
        if(ui::IsMouseDragging(0)){
            w.bearing=std::remainder(w.bearing-io.MouseDelta.x*.45f,360.f);
            w.elevation=std::clamp(w.elevation+io.MouseDelta.y*.42f,-80.f,80.f);
        }
        if(io.MouseWheel)w.distance=std::clamp(w.distance*std::pow(.88f,io.MouseWheel),.4f,3.f);
    }
    if(!ui::IsMouseDragging(0))ui::SetItemTooltip("拖动旋转，滚轮缩放");
    ui::TextDisabled("尺寸   %.2f × %.2f × %.2f m",extent.x,extent.y,extent.z);
}
}
void App::prefabWorkshop(){
    auto& project=s.project;auto& m=project.space;
    const char* title="三维预制体###prefab3d";
    static Workshop w;
    if(s.running||!m.enabled)openPrefab3D=false;
    bool visible=ui::IsPopupOpen(title);
    if(!visible&&!openPrefab3D)return;
    if(!visible){
        w=Workshop{};w.position=orbit.target;w.ground=m.terrain.valid();
        auto* o=m.find(object3D);
        int key=prefabFocus?prefabFocus:o?o->prefab.model:0;
        if(!prefab3d::master(m,key)&&!m.prototypes.empty())key=m.prototypes.front().prefab.model;
        w.setModel(m,key);w.chooseInstance(m,object3D);
        prefabFocus=0;ui::OpenPopup(title);
    }
    auto* vp=ui::GetMainViewport();
    ui::SetNextWindowSize({std::min(vp->Size.x*.94f,1230*scale),std::min(vp->Size.y*.92f,748*scale)},ImGuiCond_Appearing);
    ui::SetNextWindowPos(vp->GetCenter(),ImGuiCond_Appearing,{.5f,.5f});
    if(!ui::BeginPopupModal(title,&openPrefab3D,ImGuiWindowFlags_NoDocking)){if(!openPrefab3D)w.external.reset();return;}
    if(!openPrefab3D||ui::IsKeyPressed(ImGuiKey_Escape)){
        openPrefab3D=false;w.external.reset();ui::CloseCurrentPopup();ui::EndPopup();return;
    }
    const ImVec4 mint{.29f,.9f,.77f,1},blue{.5f,.77f,1,1},amber{1,.71f,.35f,1};
    auto setSelection=[&](int id){
        select3D(id);group3D=prefab3d::members(m,id);
        w.chooseInstance(m,id);
    };
    auto transaction=[&](auto edit,const char* success){
        Space copy=m;
        if(!edit(copy)||!validPrefabs(copy)){w.note("操作未生效。请检查选择、名称、尺寸或场景容量。",true);return false;}
        s.mark();m=std::move(copy);w.note(success);return true;
    };
    ui::TextColored(mint,"场景     %s",project.sceneName.c_str());
    ui::SameLine(0,16*scale);ui::TextDisabled("对象  %zu / 1024     母版部件  %zu / 1024",m.objects.size(),m.prototypes.size());
    ui::SameLine(0,16*scale);
    if(ui::Button("返回场景"))openPrefab3D=false;
    ui::Separator();
    float width=ui::GetContentRegionAvail().x;
    float height=std::max(130.f,ui::GetContentRegionAvail().y-38*scale);
    float left=std::min(252*scale,width*.245f),right=std::min(330*scale,width*.305f);
    ui::BeginChild("##masterLibrary",{left,height},ImGuiChildFlags_Borders);
    ui::TextColored(blue,"母版库");
    ui::SetNextItemWidth(-1);ui::InputTextWithHint("##findModel","按名称搜索",&w.filter);
    for(auto& o:m.prototypes)if(o.prefab.model==o.id&&o.prefab.label.find(w.filter)!=std::string::npos){
        ui::PushID(o.id);
        int copies=0;
        for(auto& item:m.objects)if(item.prefab.model==o.id&&item.id==item.prefab.instance)++copies;
        if(ui::Selectable((o.prefab.label+"   ·   "+std::to_string(copies)).c_str(),w.model==o.id,ImGuiSelectableFlags_NoAutoClosePopups)){
            w.setModel(m,o.id);w.chooseInstance(m,object3D);
        }
        ui::PopID();
    }
    ui::Spacing();ui::SeparatorText("从场景提取");
    std::set<int> ids=group3D;if(object3D)ids.insert(object3D);
    bool eligible=!ids.empty()&&ids.size()<=256;
    for(int id:ids){
        auto* obj=m.find(id);
        if(!obj||obj->prefab.model||!prefab3d::allowed(obj->role))eligible=false;
    }
    ui::Text("已选  %zu  件",ids.size());
    ui::SetNextItemWidth(-1);ui::InputTextWithHint("##captureLabel","输入新母版名称",&w.label);
    ui::BeginDisabled(!eligible||!prefab3d::available(m,w.label));
    if(ui::Button("创建母版并关联",{-1,0})){
        int key=0;
        if(transaction([&](Space& scene){key=prefab3d::capture(scene,ids,w.label);return key!=0;},"已提取母版，原对象保留为首个实例。")){
            w.setModel(m,key);w.chooseInstance(m,*ids.begin());w.label.clear();
        }
    }
    ui::EndDisabled();
    if(ui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled|ImGuiHoveredFlags_ForTooltip))
        ui::SetTooltip("Ctrl 多选装饰、灯光、墙或机关，最多 256 件。\n先解包已关联的部件，再输入新母版名称。");
    ui::Spacing();ui::SeparatorText("跨场景复用");
    if(ui::Button("选择来源工程…",{-1,0})){
        auto file=choose(window,true,s.document.parent_path());
        if(!file.empty()){
            auto source=std::make_unique<Project>();std::string error;
            if(loadProject(*source,file,error)){w.external=std::move(source);w.note("选择下方的源母版即可复制到本关。");}
            else w.note(error,true);
        }
    }
    const Project* donor=nullptr;const Scene* from=nullptr;int importId=0;
    auto sources=[&](const Project& p,const Scene& other){
        for(auto& part:other.space.prototypes)if(part.id==part.prefab.model){
            ui::PushID(&part);
            if(ui::Selectable((other.sceneName+" / "+part.prefab.label).c_str(),false,ImGuiSelectableFlags_NoAutoClosePopups)){
                donor=&p;from=&other;importId=part.id;
            }
            ui::SetItemTooltip("复制 %s、组件、逻辑图和引用的脚本、材质、模型、贴图与音效",part.prefab.label.c_str());
            ui::PopID();
        }
    };
    for(auto& other:project.scenes)sources(project,other);
    if(w.external){
        ui::TextColored(blue,"%s",w.external->title.c_str());
        sources(*w.external,*w.external);for(auto& other:w.external->scenes)sources(*w.external,other);
        if(ui::SmallButton("关闭来源工程")&&!donor)w.external.reset();
    }
    if(donor&&from){
        auto name=prefab3d::master(from->space,importId)->prefab.label;
        if(!prefab3d::available(m,name)){
            int i=1;do{name="导入母版 "+std::to_string(i++);}while(!prefab3d::available(m,name));
        }
        // Stage just the current scene and asset table. Undo retains imported
        // files, exactly like the editor's existing texture workflow.
        Project candidate;candidate.space=m;candidate.assets=project.assets;
        std::string error;
        int key=prefab3d::copyModel(candidate,*donor,from->space,importId,name,error,donor==&project);
        if(!key)w.note(error,true);
        else{
            s.mark();m=std::move(candidate.space);
            if(candidate.assets.size()!=project.assets.size()){
                project.assets=std::move(candidate.assets);++s.assetRevision;
            }
            w.setModel(m,key);w.note("母版已复制到本关。撤销保留导入的资源。");
        }
    }
    ui::EndChild();ui::SameLine();
    ui::BeginChild("##assembly",{std::max(84.f,width-left-right-ui::GetStyle().ItemSpacing.x*2),height},ImGuiChildFlags_Borders);
    if(auto* root=prefab3d::master(m,w.model)){
        ui::TextColored(mint,"%s",root->prefab.label.c_str());
        auto* selected=m.find(w.selected);
        int instance=selected&&selected->prefab.model==w.model?selected->prefab.instance:0;
        if(instance){ui::SameLine();ui::Checkbox("预览实例",&w.showInstance);}
        ui::SameLine();if(ui::SmallButton("重置视角")){w.bearing=-28;w.elevation=19;w.distance=1;}
        workshopPreview(*this,w,w.showInstance?instance:0);
        ui::SeparatorText("母版部件");
        ui::SetItemTooltip("选择部件可设置覆盖。删除单个部件会解包整个实例。");
        for(auto& part:m.prototypes)if(part.prefab.model==w.model){
            int id=0;
            if(instance)for(auto& obj:m.objects)
                if(obj.prefab.part==part.id&&obj.prefab.instance==instance){id=obj.id;break;}
            ui::PushID(part.id);
            std::string text=part.name+"   /   "+roles[int(part.role)];
            if(part.id==w.model)text+="   ·   根";
            if(id&&m.find(id)->prefab.locks)text+="   ·   覆盖";
            ui::BeginDisabled(!id);
            if(ui::Selectable(text.c_str(),w.selected==id&&id,ImGuiSelectableFlags_NoAutoClosePopups)){
                w.selected=id;select3D(id);
            }
            ui::EndDisabled();ui::PopID();
        }
        ui::SeparatorText("场景实例");
        for(auto& item:m.objects)if(item.prefab.model==w.model&&item.id==item.prefab.instance){
            ui::PushID(&item);
            if(ui::Selectable(std::format("实例 #{:03}     X {:.1f}    Y {:.1f}    Z {:.1f}",item.id,item.pos.x,item.pos.y,item.pos.z).c_str(),
                               item.id==instance,ImGuiSelectableFlags_NoAutoClosePopups)){
                setSelection(item.id);
            }
            ui::PopID();
        }
    }else ui::TextWrapped("从场景选取对象创建母版，或从其他关卡和工程复制。");
    ui::EndChild();ui::SameLine();
    ui::BeginChild("##operations",{0,height},ImGuiChildFlags_Borders);
    if(prefab3d::master(m,w.model)){
        ui::TextColored(blue,"场景布置");
        ui::SetNextItemWidth(-1);
        float xyz[]{w.position.x,w.position.y,w.position.z};
        if(ui::DragFloat3("##pos",xyz,.1f,-1.e6f,1.e6f,"%.2f"))w.position={xyz[0],xyz[1],xyz[2]};
        ui::SetItemTooltip("场景位置 X、Y、Z。贴地时忽略 Y。");
        if(ui::Button("取视图中心")){w.position=orbit.target;w.ground=m.terrain.valid();}
        ui::SameLine();ui::BeginDisabled(!m.terrain.valid());ui::Checkbox("贴地",&w.ground);ui::EndDisabled();
        ui::SliderFloat("朝向",&w.yaw,-180,180,"%.1f°");
        ui::DragFloat("缩放",&w.factor,.01f,.01f,100.f,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        auto at=w.position;
        if(w.ground&&m.terrain.valid())at.y=m.terrain.height(at.x,at.z)+prefab3d::footOffset(m,w.model)*w.factor;
        bool overlaps=std::any_of(m.objects.begin(),m.objects.end(),[&](auto& obj){
            return obj.prefab.model==w.model&&obj.id==obj.prefab.instance&&obj.pos==at;
        });
        if(overlaps)ui::TextColored(amber,"当前位置已有同类实例");
        if(ui::Button("放置新实例",{-1,0})){
            int placed=0;
            if(transaction([&](Space& scene){placed=prefab3d::place(scene,w.model,at,w.yaw,w.factor);return placed!=0;},"已放置关联实例。"))
                setSelection(placed);
        }
        auto* pick=m.find(w.selected);
        bool linked=pick&&pick->prefab.model==w.model;
        ui::BeginDisabled(!linked);
        if(ui::Button("应用变换")&&transaction([&](Space& scene){return prefab3d::reposition(scene,w.selected,at,w.yaw,w.factor);},"已应用实例变换。"))
            setSelection(w.selected);
        ui::SameLine();if(ui::Button("聚焦实例")){
            setSelection(w.selected);
            AssemblyBounds bounds;
            for(auto& item:m.objects)if(group3D.contains(item.id))bounds.include(item);
            orbit.follow=false;orbit.target=bounds.center();
            orbit.distance=std::clamp(2.8f*bounds.radius(),3.f,500.f);
            openPrefab3D=false;
        }
        ui::EndDisabled();
        ui::SeparatorText("覆盖与同步");
        pick=m.find(w.selected);
        if(linked){
            int object=w.selected;
            ui::TextColored(mint,"%s   #%d",pick->name.c_str(),object);
            ui::TextDisabled("同步时保留勾选属性");
            auto protect=[&](const char* titleText,unsigned bit){
                bool on=(pick->prefab.locks&bit)!=0;
                if(ui::Checkbox(titleText,&on)){s.mark();pick->prefab.locks^=bit;}
                ui::SetItemTooltip("该属性仅在当前实例生效，更新和同步母版时均忽略它");
            };
            protect("局部变换",prefab3d::Transform);ui::SameLine();protect("材质",prefab3d::Material);
            protect("名称与可见性",prefab3d::Identity);ui::SameLine();protect("组件",prefab3d::Component);
            if(ui::Button("更新母版并同步本关实例",{-1,0})){
                transaction([&](Space& scene){return prefab3d::sync(scene,object,true);},"已同步本关全部实例，保留受保护的覆盖。");
            }
            if(ui::Button("清除整组覆盖"))transaction([&](Space& scene){return prefab3d::sync(scene,object,false);},"已清除覆盖，保留整组位置、旋转和缩放。");
            ui::SetItemTooltip("恢复母版属性，保留整组位置、旋转和缩放");
            if(ui::Button("解包实例")&&transaction([&](Space& scene){return prefab3d::unlinkInstance(scene,object);},"已转为独立场景对象。"))w.selected=0;
            ui::SameLine();if(ui::Button("编辑部件")){
                select3D(object);spaceOp(Op::Center);revealPanel(Properties);openPrefab3D=false;
            }
        }else ui::TextWrapped("选择场景实例以管理覆盖。");
        ui::SeparatorText("母版管理");
        ui::SetNextItemWidth(-90*scale);ui::InputText("##rename",&w.rename);
        ui::SameLine();ui::BeginDisabled(!prefab3d::available(m,w.rename,w.model));
        if(ui::Button("重命名")){
            s.mark();for(auto& part:m.prototypes)if(part.id==w.model)part.prefab.label=w.rename;
            w.note("母版名称已更新。");
        }
        ui::EndDisabled();
        if(ui::Button("导出母版")){
            auto folder=s.document.parent_path()/L"Prefabs";
            auto stamp="Assembly-"+std::to_string(w.model)+"-"+std::to_string(GetTickCount64());
            auto path=folder/stamp/"Assembly.fuya";std::string error;
            if(prefab3d::exportModel(project,w.model,path,error))w.note("已导出 Prefabs / "+stamp+" / Assembly.fuya 和资源目录。");
            else w.note(error,true);
        }
        ui::SameLine();if(ui::Button("打开导出目录")){
            auto path=s.document.parent_path()/L"Prefabs";
            std::error_code ec;
            if(fs::is_directory(path,ec))reveal(window,path);else w.note("请先导出母版。",true);
        }
        if(ui::Button("删除母版并解包全部实例",{-1,0})){
            if(transaction([&](Space& scene){return prefab3d::remove(scene,w.model);},"已删除母版，场景对象保留。"))
                w.setModel(m,m.prototypes.empty()?0:m.prototypes.front().prefab.model);
        }
    }else ui::TextDisabled("尚未选择母版");
    ui::EndChild();
    if(!w.status.empty())ui::TextColored(w.isError?amber:mint,"%s",w.status.c_str());
    if(!openPrefab3D){w.external.reset();ui::CloseCurrentPopup();}
    ui::EndPopup();
}
