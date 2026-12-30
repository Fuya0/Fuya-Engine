struct ScanJob {
    std::future<std::array<std::string,2>> task;
    fs::path document;
    int scene{},target{};
    unsigned revision{};
    std::string base;
    std::string status;
    void start(App& app,const ScanMaps& config,const std::array<std::string,5>& names,bool apply){
        auto& s=app.s;
        if(task.valid()||s.running||(apply&&!paintTarget(app)))return;
        try{
            ScanMaps source=config;
            if(names[0].empty()&&names[1].empty()&&names[2].empty()&&names[3].empty()&&names[4].empty()){
                status="请至少选择一张项目图片";return;
            }
            for(int i=0;i<5;++i)if(!names[i].empty()){
                auto* a=s.project.asset(names[i]);
                if(!a||a->kind!=Kind::Image){status="图片已移除，请重新选择";return;}
                if(i)source.layers[i-1]=a->data;
            }
            document=s.document;scene=s.project.sceneId;revision=s.assetRevision;
            target=apply?app.object3D:0;base=names[0];
            task=std::async(std::launch::async,[in=std::move(source)]{
                if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)))throw std::runtime_error("COM initialization failed");
                struct Scope {~Scope(){CoUninitialize();}} scope;
                return scan::bake(in);
            });
            status="正在生成贴图…";
        }catch(const std::exception& e){status=e.what();}
    }
    void poll(App& app){
        if(!task.valid()||task.wait_for(std::chrono::seconds(0))!=std::future_status::ready||app.s.running)return;
        try{
            auto output=task.get();
            auto& s=app.s;
            auto& p=s.project;
            auto* obj=paintTarget(app);
            if(document!=s.document||scene!=p.sceneId||revision!=s.assetRevision||
               (target&&(!obj||app.object3D!=target))){
                status="场景、资源或目标已变更，本次未写入";return;
            }
            bool normal=!output[0].empty();
            size_t total=output[0].size()+output[1].size();
            for(auto& item:p.assets)total+=item.data.size();
            if(total>512u*1024*1024||p.assets.size()+1+normal>4096){
                status="超过项目资源预算，请降低分辨率";return;
            }
            std::string id;
            auto taken=[&](){
                for(auto suffix:{"-normal.png","-orm.png"}){
                    auto key=id+suffix;
                    for(auto& a:p.assets)if(a.name.size()==key.size()&&matches(a.name,key))return true;
                    if(fs::exists(document.parent_path()/L"assets"/key))return true;
                }
                return false;
            };
            int count=1;
            do{id=std::format("scan-{:03}",count++);}while(taken());
            auto orm=id+"-orm.png",norm=id+"-normal.png";
            p.assets.reserve(p.assets.size()+2);
            if(target){
                s.mark();
                obj->liveSurface=0;obj->authoredMaterial=false;
                obj->metallic=1;obj->roughness=1;
                obj->metalRoughMap=orm;obj->aoMap=orm;
                if(!base.empty()){obj->albedoMap=base;obj->color=0xffffff;}
                if(normal)obj->normalMap=norm;
            }
            app.assetIndex=int(p.assets.size());
            if(normal)p.assets.push_back({norm,Kind::Image,std::move(output[0])});
            p.assets.push_back({orm,Kind::Image,std::move(output[1])});
            ++s.assetRevision;s.dirty=true;
            app.library.folder=Images;app.library.filter=id;
            app.refresh();
            status=id+(target?" 已应用":" 已生成");
            s.say(wide(status)+(target?L"，撤销绑定会保留贴图":L"")+L"。请保存项目");
        }catch(const std::exception& e){status=e.what();app.s.say(L"通道合成失败   "+wide(status),true);}
    }
};
void scanPanel(App& app){
    static ScanMaps config;
    static std::array<std::string,5> names;
    static ScanJob job;
    static fs::path owner;
    if(owner!=app.s.document){owner=app.s.document;names={};job.status.clear();}
    job.poll(app);
    float scale=app.scale,width=ui::GetContentRegionAvail().x;
    bool split=width>650*scale;
    ui::BeginDisabled(job.task.valid());
    if(ui::BeginChild("##scans",{split?width*.48f:0,split?0:ui::GetTextLineHeightWithSpacing()+5*ui::GetFrameHeightWithSpacing()})){
        ui::TextColored(ui::ColorConvertU32ToFloat4(mint),"输入贴图");
        const char* labels[]{"基色","高度","遮蔽","粗糙度","金属度"};
        const char* defaults[]{"沿用当前","沿用法线","白色","常数","常数"};
        for(int i=0;i<5;++i){
            ui::PushID(i);ui::SetNextItemWidth(-72*scale);
            if(ui::BeginCombo(labels[i],names[i].empty()?defaults[i]:names[i].c_str())){
                if(ui::Selectable(defaults[i],names[i].empty()))names[i].clear();
                for(auto& a:app.s.project.assets)
                    if(a.kind==Kind::Image&&ui::Selectable(a.name.c_str(),a.name==names[i]))names[i]=a.name;
                ui::EndCombo();
            }
            ui::SetItemTooltip("%s",i==0?"选用现有基色贴图 (sRGB)":i==1?"读取线性 R 通道，支持 16 位高度图":"读取线性 R 通道");
            if(ui::BeginDragDropTarget()){
                if(auto* payload=ui::AcceptDragDropPayload("FUYA_ASSET")){
                    int iFile=*static_cast<const int*>(payload->Data);auto& assets=app.s.project.assets;
                    if(iFile>=0&&iFile<int(assets.size())&&assets[iFile].kind==Kind::Image)names[i]=assets[iFile].name;
                }
                ui::EndDragDropTarget();
            }
            ui::PopID();
        }
    }
    ui::EndChild();
    if(split)ui::SameLine();
    if(ui::BeginChild("##scanOutputs",{0,0})){
        ui::TextColored(ui::ColorConvertU32ToFloat4(blue),"输出设置");
        ui::PushItemWidth(-91*scale);
        int res=config.edge==512?0:config.edge==1024?1:config.edge==2048?2:3;
        if(ui::Combo("分辨率",&res,"512 × 512\0" "1024 × 1024\0" "2048 × 2048\0" "4096 × 4096\0"))config.edge=512u<<res;
        ui::SetItemTooltip("合成时将输入图像拉伸至所选尺寸");
        if(!names[1].empty()){
            ui::SliderFloat("高度 mm",&config.millimetres,0,100,"%.2f",ImGuiSliderFlags_AlwaysClamp);
            ui::SetItemTooltip("对应每米表面的高度范围");
            ui::Checkbox("平铺",&config.repeat);ui::SameLine();ui::Checkbox("翻转法线 G",&config.invertGreen);
        }
        if(names[3].empty())ui::SliderFloat("粗糙度",&config.roughness,.02f,1,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        else ui::Checkbox("从光滑度转换",&config.gloss);
        if(names[4].empty())ui::SliderFloat("金属度",&config.metallic,0,1,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        ui::PopItemWidth();
        if(ui::Button("生成贴图"))job.start(app,config,names,false);
        ui::SetItemTooltip("生成 ORM 贴图，提供高度图时同时生成法线贴图");
        materialNext("生成并应用");
        ui::BeginDisabled(!paintTarget(app));
        if(ui::Button("生成并应用"))job.start(app,config,names,true);
        ui::EndDisabled();
        if(ui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ui::SetTooltip("%s",paintTarget(app)?"应用生成的贴图并解除实时绑定":"请先选择可应用贴图的 3D 对象");
        if(auto* o=paintTarget(app))ui::TextWrapped("目标    %s",o->name.c_str());
        if(!job.status.empty())ui::TextWrapped("%s",job.status.c_str());
    }
    ui::EndChild();ui::EndDisabled();
}
