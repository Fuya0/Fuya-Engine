// Included inside the animation panel's anonymous namespace.
// These stands exist only in a transient Scene preview, never in the project.
struct FootPreview {
    int mode{1}; // scene, split step, ramp
    float step{.2f},slope{18};
    bool active{},bypass{},mapping{};
};
FootPreview feet;
void footingStand(Object3D& actor,Space& preview){
    if(!feet.mode)return;
    actor.pos.y+=.31f;
    float yaw=actor.rotation.y,angle=yaw*.01745329252f;
    float width=std::max(.62f,actor.size.y*.45f);
    auto floor=actor.pos-V3{0,actor.size.y*.5f,0};
    V3 axis{std::cos(angle),0,-std::sin(angle)};
    int id=preview.nextId();
    auto board=[&](float side,float h,float w,float slope,unsigned color){
        Object3D stand;
        stand.id=id++;stand.name="IK Preview";stand.role=Role3D::Platform;
        stand.color=color;stand.rotation={0,yaw,slope};
        stand.size={w,.13f,width*1.38f};
        float a=slope*.01745329252f;
        V3 normal=axis*(-std::sin(a))+V3{0,std::cos(a),0};
        stand.pos=floor+axis*side+V3{0,h,0}-normal*.065f;
        preview.objects.push_back(std::move(stand));
    };
    if(feet.mode==1){
        board(-width*.5f,0,width,0,0x496279);
        board(width*.5f,feet.step,width,0,0x3a8b86);
    }else board(0,0,width*2,feet.slope,0x486b7e);
}
void footDiagram(const FootReport& report,const Object3D& o,float height){
    float fs=ui::GetFontSize(),width=avail(),gap=.55f*fs;
    float cw=(width-gap)*.5f;
    auto origin=ui::GetCursorScreenPos();auto* d=ui::GetWindowDrawList();
    ui::Dummy({width,height});
    float angle=o.rotation.y*.01745329252f;
    float c=std::cos(angle),sn=std::sin(angle);
    float footBase=o.pos.y-o.size.y*.5f;
    for(int which=0;which<2;++which){
        float x=origin.x+which*(cw+gap),y=origin.y;
        auto base=which?green:amber;
        ImVec2 lo{x,y},hi{x+cw,y+height};
        d->PushClipRect(lo,hi,true);
        d->AddRectFilled(lo,hi,rgb(0x101a28),6);
        d->AddRect(lo,hi,rgb(0x32445a),6);
        d->AddText({x+.7f*fs,y+.5f*fs},base,which?"IK   贴地姿态":"FK   原动作");
        float center=x+cw*.5f,ground=y+height-2.7f*fs;
        float sy=std::max(1.f,(height-5.3f*fs)/(.49f*o.size.y));
        float sx=std::min(sy*1.85f,cw/(o.size.y*.46f));
        auto project=[&](V3 p){
            auto v=p-o.pos;
            // A shallow oblique projection keeps the bend of each knee visible.
            float horizontal=v.x*c-v.z*sn+.36f*(v.x*sn+v.z*c);
            return ImVec2{center+horizontal*sx,ground-(p.y-footBase)*sy};
        };
        for(int n=0;n<=5;++n){
            float yy=ground-n*sy*o.size.y*.08f;
            d->AddLine({x+4,yy},{x+cw-4,yy},rgb(0x213246));
        }
        d->AddLine({center,y+2*fs},{center,ground},rgb(0x34465a));
        std::array<ImVec2,2> hips{};
        for(int i=0;i<2;++i){
            auto& leg=report.legs[i];
            auto& joints=which?leg.after:leg.before;
            ImVec2 p=project(joints[0]),q=project(joints[1]),r=project(joints[2]);
            hips[i]=p;
            if(leg.found){
                auto level=project(leg.ground);
                float tilt=(leg.normal.x*c-leg.normal.z*sn)/std::max(.3f,leg.normal.y);
                float radius=cw*.148f;
                auto line=[&](float u){return ImVec2{level.x+u,level.y+tilt*u*sy/sx};};
                d->AddLine(line(-radius),line(radius),rgb(0x91a4ba),2.2f);
                auto up=which?leg.up:V3{0,1,0};
                auto sole=project(joints[2]-up*leg.sole);
                d->AddLine(r,sole,base,3);
                float width2=.57f*radius;
                float rise=(up.x*c-up.z*sn)/std::max(.3f,up.y)*width2*sy/sx;
                d->AddLine({sole.x-width2,sole.y-rise},{sole.x+width2,sole.y+rise},base,4);
                float error=which?leg.afterError:leg.beforeError;
                if(std::abs(error)>.005f){
                    d->AddLine(sole,level,rgb(0xff795f),2.5f);
                    d->AddCircleFilled(level,3,rgb(0xff795f));
                }
                auto text=std::format("{} {:+.1f}",i?"R":"L",error*1000.f);
                d->AddText({x+cw*(i?.75f:.25f)-ui::CalcTextSize(text.c_str()).x*.5f,y+height-1.55f*fs},
                    std::abs(error)>.005f?rgb(0xff997f):green,text.c_str());
            }
            d->AddLine(p,q,base,3.1f);d->AddLine(q,r,base,3.1f);
            for(auto node:{p,q,r}){
                d->AddCircleFilled(node,.36f*fs,base);d->AddCircleFilled(node,.17f*fs,rgb(0x10202f));
            }
        }
        d->AddLine(hips[0],hips[1],base,2.3f);
        d->PopClipRect();
    }
}
void footingControls(App& a,Object3D& o,const GltfModel& model,const FootReport& report){
    auto& config=o.footing;
    auto& s=a.s;
    auto enable=config.enabled;
    if(ui::Checkbox("启用贴地",&enable)){s.mark();config.enabled=enable;}
    ui::SameLine();ui::Checkbox("关节映射",&feet.mapping);
    auto field=[](const char* label){
        ui::AlignTextToFramePadding();ui::TextColored(muted,"%s",label);
        ui::SameLine(ui::GetFontSize()*4.65f);ui::SetNextItemWidth(-1);
    };
    if(feet.mapping){
        constexpr const char* labels[]{"左大腿","左膝","左踝","右大腿","右膝","右踝"};
        auto name=[&](int j){
            if(j<0||j>=int(model.nodeNames.size()))return std::string("未找到");
            return std::format("{}  {}",j,model.nodeNames[j]);
        };
        for(int i=0;i<6;++i){
            ui::PushID(i);field(labels[i]);
            int id=config.joints[i];
            auto shown=id<0?std::string("自动 · ")+name(report.nodes[i]):name(id);
            if(ui::BeginCombo("##node",shown.c_str())){
                if(ui::Selectable("自动识别",id<0)){s.mark();config.joints[i]=-1;}
                for(int j=0;j<int(model.nodeNames.size());++j)if(ui::Selectable(name(j).c_str(),id==j)){
                    s.mark();config.joints[i]=j;
                }
                ui::EndCombo();
            }
            ui::PopID();
        }
        if(ui::Button("全部自动识别",{-1,0})){s.mark();config.joints.fill(-1);}
    }else{
        auto slider=[&](const char* label,float& value,float lo,float hi,const char* fmt){
            field(label);float v=value;
            ui::PushID(label);
            bool changed=ui::SliderFloat("##slider",&v,lo,hi,fmt,ImGuiSliderFlags_AlwaysClamp);
            bool first=firstEdit();
            if(changed&&std::isfinite(v)){
                if(first)s.mark();
                value=std::clamp(v,lo,hi);
            }
            ui::PopID();
        };
        slider("权重",config.strength,0,1,"%.2f");
        slider("探测范围",config.step,.01f,2.f,"%.2f m");
        slider("骨盆限幅",config.pelvis,0,1,"%.2f m");
        slider("鞋底补偿",config.offset,-.3f,.3f,"%+.3f m");
        slider("倾角上限",config.tilt,0,75,"%.1f°");
        ui::TextColored(report.mapped?mint:muted,"%s",report.mapped?"双腿绑定有效":"需检查关节映射");
    }
}
void footPanel(App& a,Object3D& o,const GltfModel& model){
    float fs=ui::GetFontSize(),total=avail();
    if(rig.playing)rig.clock+=std::min(.1f,ui::GetIO().DeltaTime)*o.states[0].rate*o.animationSpeed;
    constexpr const char* modes[]{"场景地面","台阶测试","坡面测试"};
    ui::SetNextItemWidth(std::min(total*.41f,8.f*fs));
    ui::Combo("##support",&feet.mode,modes,3);
    if(feet.mode){
        ui::SameLine();ui::SetNextItemWidth(std::min(total*.32f,11.f*fs));
        if(feet.mode==1)ui::SliderFloat("##rise",&feet.step,.01f,.4f,"台阶 %.2f m",ImGuiSliderFlags_AlwaysClamp);
        else ui::SliderFloat("##slope",&feet.slope,-37,37,"坡面 %.1f°",ImGuiSliderFlags_AlwaysClamp);
    }
    if(total>27*fs)ui::SameLine();
    ui::Checkbox("原动作对照",&feet.bypass);
    ui::SetItemTooltip("临时在场景视图中停用 IK，不会改变角色的保存设置");
    Object3D test=o;test.footing.enabled=true;
    test.motion=Motion3D::Idle;test.animTime=rig.clock;test.clip=stateName(o,0);test.animationSpeed=1;
    Space dummy;
    footingStand(test,dummy);
    FootReport report;
    GltfBlend sample{test.clip,rig.clock,true};
    bindTracks(sample,test);bindFooting(sample,test,feet.mode?dummy:a.s.project.space,&report);
    std::vector<GltfBone> palette;
    gltfPalette(model,sample,palette);
    bool side=total>=39.f*fs;
    float height=std::max(13*fs,ui::GetContentRegionAvail().y);
    if(ui::BeginChild("##ikReadout",{side?total-17.f*fs:0,height})){
        if(report.mapped){
            footDiagram(report,test,std::max(10.f*fs,ui::GetContentRegionAvail().y-1.8f*fs));
            auto& legs=report.legs;
            if(!legs[0].found||!legs[1].found)ui::TextColored(muted,"脚下未命中地面，检查探测范围");
            else ui::TextColored(muted,"误差 mm    骨盆 %+.1f mm    %s",report.pelvisShift*1000.f,
                feet.mode?"临时测试台":"实际场景");
        }else{
            ui::TextWrapped("模型缺少有效的双腿关节链。请在「关节映射」选择每条腿的大腿、膝盖和脚踝。");
            ui::TextWrapped("缺少独立踝关节的旧模型可继续播放原有动作。");
        }
    }
    ui::EndChild();
    if(side)ui::SameLine();
    if(ui::BeginChild("##footParameters",{0,side?height:16*fs},ImGuiChildFlags_Borders))
        footingControls(a,o,model,report);
    ui::EndChild();
}
