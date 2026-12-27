// A shared sampler drives both the two skeleton monitors and the 3D preview.
// The diagnostic pointers live for one frame. No playback state is serialized.
struct MotionLab {
    bool active{},sourceMap{},bypass{},dragMarked{};
    int target{1},page{},drag{-1};
};
MotionLab motionLab;
constexpr const char* handles13[]{"注视","左手","右手","左脚","右脚"};
constexpr const char* bones13[]{"骨盆","躯干","头部","左肩","左肘","左腕","右肩","右肘","右腕",
    "左髋","左膝","左踝","右髋","右膝","右踝"};
void poseCards(App& a,Object3D& o,const BodyReport& result,float height){
    const float fs=ui::GetFontSize();
    auto* draw=ui::GetWindowDrawList();
    const float width=std::max(8*fs,avail()),gap=.64f*fs,cw=.5f*(width-gap);
    const auto start=ui::GetCursorScreenPos();
    auto& lab=motionLab;
    ui::InvisibleButton("##duet",{width,height});
    auto mouse=ui::GetIO().MousePos;
    const auto shade=rgb(0x142234);
    const auto note=rgb(0x99afc5);
    const bool source=!o.body.source.empty()&&result.matched>0;
    for(int i=0;i<2;++i){
        const auto& ids=i||!source?result.target:result.source;
        const auto& pose=i?result.after:source?result.reference:result.before;
        float x=start.x+i*(cw+gap),y=start.y,cx=x+cw*.5f;
        float scale=std::max(.1f,std::min(height-2.9f*fs,cw*1.18f));
        float cy=y+height*.54f;
        auto project=[&](V3 p){return ImVec2{cx+(p.x+.36f*p.z)*scale,cy-(p.y+.095f*p.z)*scale};};
        auto local=[&](RigGoal g){return project({g.x,g.y,g.z});};
        auto color=i?green:amber;
        draw->PushClipRect({x,y},{x+cw,y+height},true);
        draw->AddRectFilled({x,y},{x+cw,y+height},rgb(0x101b2a),6);
        draw->AddRect({x,y},{x+cw,y+height},rgb(0x32465d),6);
        for(int j=-4;j<=4;++j){
            float v=float(j)*.1f*scale;
            draw->AddLine({x+3,cy+v},{x+cw-3,cy+v},shade);
            draw->AddLine({cx+v,y+1.8f*fs},{cx+v,y+height-1.1f*fs},shade);
        }
        auto title=i?"目标  /  IK":source?"动作源":"输入姿态";
        draw->AddText({x+.65f*fs,y+.39f*fs},color,title);
        auto titleWidth=ui::CalcTextSize(title).x;
        auto& mesh=i||!source?o.mesh:o.body.source;
        if(ui::CalcTextSize(mesh.c_str()).x+titleWidth+2.6f*fs<cw)
            draw->AddText({x+cw-.66f*fs-ui::CalcTextSize(mesh.c_str()).x,y+.39f*fs},note,mesh.c_str());
        float floorY=cy+scale*.5f;
        draw->AddEllipse({cx,floorY},{cw*.32f,fs*.41f},rgb(0x37516a));
        draw->AddLine({x+4,floorY},{x+cw-4,floorY},rgb(0x365068));
        constexpr int parents[]{-1,0,1,1,3,4,1,6,7,0,9,10,0,12,13};
        auto skeleton=[&](const std::array<V3,15>& p,bool ghost){
            for(int j=1;j<15;++j){
                if(ids[j]<0||ids[parents[j]]<0)continue;
                auto u=project(p[parents[j]]),v=project(p[j]);
                auto tint=ghost?rgb(0x5d7894,135):color;
                draw->AddLine(u,v,tint,ghost?1.4f:2.6f);
            }
            if(ghost)return;
            for(int j=0;j<15;++j)if(ids[j]>=0){
                auto v=project(p[j]);
                float r=j==2?std::clamp(.046f*scale,4.f,11.f):std::clamp(.016f*scale,2.6f,4.5f);
                draw->AddCircleFilled(v,r,color,16);
                draw->AddCircleFilled(v,r*.52f,rgb(0x10253c),14);
            }
        };
        if(i)skeleton(result.before,true);
        skeleton(pose,false);
        if(i){
            int hot=-1;
            float best=.86f*fs;
            for(int k=0;k<5;++k){
                auto& goal=o.body.goals[k];auto v=local(goal);
                float dist=std::hypot(v.x-mouse.x,v.y-mouse.y);
                if(dist<best&&ui::IsItemHovered()){hot=k;best=dist;}
                if(goal.weight<=0&&lab.target!=k)continue;
                auto ink=k==lab.target?white:violet;
                if(ids[k*3+2]>=0)draw->AddLine(project(pose[k*3+2]),v,rgb(0xb596ff,150),1.5f);
                float r=(k==lab.target?.48f:.35f)*fs;
                draw->AddQuad({v.x,v.y-r},{v.x+r,v.y},{v.x,v.y+r},{v.x-r,v.y},ink,1.8f);
                if(k==lab.target)draw->AddCircle(v,r+3,blue,18,1.6f);
            }
            if(hot>=0)ui::SetTooltip("拖动%s目标，调整 X、Y",handles13[hot]);
            if(ui::IsItemClicked()){
                lab.drag=hot;lab.dragMarked=false;
                if(hot>=0){lab.target=hot;lab.page=0;}
            }
            if(!ui::IsItemActive())lab.drag=-1;
            if(lab.drag>=0&&ui::IsMouseDragging(0,1)){
                if(!lab.dragMarked){a.s.mark();lab.dragMarked=true;}
                auto& g=o.body.goals[lab.drag];
                g.x=std::clamp((mouse.x-cx)/scale-.36f*g.z,-2.f,2.f);
                g.y=std::clamp((cy-mouse.y)/scale-.095f*g.z,-2.f,2.f);
                if(g.weight==0)g.weight=1;
            }
        }
        draw->PopClipRect();
    }
}
void rigField(const char* name){
    ui::AlignTextToFramePadding();ui::TextColored(muted,"%s",name);
    ui::SameLine(4.43f*ui::GetFontSize());ui::SetNextItemWidth(-1);
}
void rigSlider(Session& s,const char* name,float& value,float lo=0,float hi=1){
    ui::PushID(name);rigField(name);
    float next=value;
    bool edit=ui::SliderFloat("##field",&next,lo,hi,"%.3f",ImGuiSliderFlags_AlwaysClamp);
    bool mark=firstEdit();
    if(edit&&std::isfinite(next)){
        if(mark)s.mark();
        value=std::clamp(next,lo,hi);
    }
    ui::PopID();
}
void endpointControls(App& a,Object3D& o,const BodyReport& result){
    auto& lab=motionLab;auto& r=o.body;
    rigField("目标");
    ui::Combo("##goal",&lab.target,handles13,5);
    int i=lab.target;
    auto& g=r.goals[i];
    ui::PushID(i);
    rigSlider(a.s,"权重",g.weight);
    rigSlider(a.s,"X",g.x,-1,1);
    rigSlider(a.s,"Y",g.y,-1,1);
    rigSlider(a.s,"Z",g.z,-1.2f,1.2f);
    ui::PopID();
    if(i<3){
        rigSlider(a.s,"躯干跟随",r.reach);
        ui::SetItemTooltip("先调整躯干，再求解手臂与视线");
    }else ui::TextWrapped("脚部目标权重大于零时会叠加在贴地姿态上。");
    if(i>0&&result.solved[i]){
        auto diff=result.after[i*3+2]-V3{g.x,g.y,g.z};
        float mm=1000*o.size.y*std::hypot(diff.x,diff.y,diff.z);
        ui::TextColored(mint,"末端距离  %.1f mm",mm);
        ui::SetItemTooltip("当前姿态与目标的距离受权重和肢体长度影响");
    }
}
void sourceControls(App& a,Object3D& o,const GltfModel* donor){
    auto& s=a.s;auto& r=o.body;
    rigField("动作源");
    if(ui::BeginCombo("##donor",r.source.empty()?"无":r.source.c_str())){
        if(ui::Selectable("无",r.source.empty())){
            s.mark();r.source.clear();r.clip.clear();r.sourceMap=inferJoints;rig.reset();
        }
        for(auto& f:s.project.assets){
            if(f.kind!=Kind::Mesh||f.name==o.mesh||!gltfName(f.name))continue;
            if(ui::Selectable(f.name.c_str(),f.name==r.source)&&f.name!=r.source){
                s.mark();r.source=f.name;r.clip.clear();r.sourceMap=inferJoints;rig.reset();
            }
        }
        ui::EndCombo();
    }
    if(donor&&!donor->clips.empty()){
        rigField("动作");
        if(ui::BeginCombo("##clip",r.clip.empty()?donor->clips.front().name.c_str():r.clip.c_str())){
            for(auto& clip:donor->clips)if(ui::Selectable(clip.name.c_str(),clip.name==r.clip)){
                s.mark();r.clip=clip.name;rig.reset();
            }
            ui::EndCombo();
        }
        rigSlider(s,"传递权重",r.mix);
    }else ui::TextWrapped("导入含骨骼与动画的独立 GLB，即可用它驱动当前角色。");
    rigSlider(s,"IK 强度",r.strength);
    int id=r.state;
    rigField("应用状态");
    if(ui::Combo("##slot",&id,motionLabels,8)){s.mark();r.state=id;rig.reset();}
    ui::TextDisabled("只覆盖该状态，保留其他动作");
}
void bindingControls(App& a,BodyRig& r,const BodyReport& result,const GltfModel& model,const GltfModel* donor){
    auto& lab=motionLab;
    ui::Checkbox("编辑源骨架",&lab.sourceMap);
    auto* m=lab.sourceMap?donor:&model;
    if(!m){ui::TextDisabled("请先在动作源里选择模型");return;}
    auto& indices=lab.sourceMap?r.sourceMap:r.targetMap;
    auto& mapped=lab.sourceMap?result.source:result.target;
    auto label=[&](int index){
        if(index<0||index>=int(m->nodeNames.size()))return std::string("未绑定");
        return std::format("{}   {}",index,m->nodeNames[index]);
    };
    for(int i=0;i<15;++i){
        ui::PushID(i);
        rigField(bones13[i]);
        std::string name=indices[i]<0?"自动 · "+label(mapped[i]):label(indices[i]);
        if(ui::BeginCombo("##joint",name.c_str())){
            if(ui::Selectable("自动识别",indices[i]<0)){a.s.mark();indices[i]=-1;}
            for(int j=0;j<int(m->nodeNames.size());++j)if(ui::Selectable(label(j).c_str(),j==indices[i])){
                a.s.mark();indices[i]=j;
            }
            ui::EndCombo();
        }
        ui::PopID();
    }
    if(ui::Button("还原自动映射",{-1,0})){a.s.mark();indices=inferJoints;}
}
void bodyPanel(App& a,Object3D& o,const GltfModel& model){
    auto& s=a.s;auto& lab=motionLab;
    float fs=ui::GetFontSize(),total=avail();
    auto& r=o.body;
    bool enabled=r.enabled;
    if(ui::Checkbox("启用",&enabled)){s.mark();r.enabled=enabled;}
    ui::SameLine();ui::Checkbox("原动作对照",&lab.bypass);
    ui::SetItemTooltip("仅临时关闭场景预览中的重定向和全身 IK");
    Object3D test=o;
    test.motion=Motion3D(r.state);test.clip=stateName(o,r.state);
    test.animationSpeed=1;test.animTime=rig.clock;
    BodyReport result;
    GltfBlend sample{test.clip,rig.clock,true};
    sample.bodyReport=&result;
    bindTracks(sample,test);bindFooting(sample,test,s.project.space);
    bindRetarget(sample,test,s.project);
    auto* donor=sample.donor;
    auto* action=resolvedClip(model,test.clip);
    if(donor)for(auto& clip:donor->clips)if(r.clip.empty()||r.clip==clip.name){action=&clip;break;}
    float duration=action?std::max(.001f,action->duration):1.f;
    if(rig.playing)rig.clock=std::fmod(rig.clock+std::min(ui::GetIO().DeltaTime,.1f)*o.animationSpeed*o.states[r.state].rate,duration);
    sample.time=std::clamp(rig.clock,0.f,duration);
    std::vector<GltfBone> palette;
    gltfPalette(model,sample,palette);
    if(total>30*fs){
        ui::SameLine();ui::TextColored(result.transferred?mint:muted,"匹配  %u / 15",result.matched);
    }
    if(total>44*fs){
        ui::SameLine();ui::TextColored(muted,"%s   /   %s",motionLabels[r.state],action?action->name.c_str():"静止姿态");
    }
    bool side=total>=42*fs;
    float height=std::max(14.7f*fs,ui::GetContentRegionAvail().y);
    if(ui::BeginChild("##wholeBody",{side?total-17.8f*fs:0,height})){
        poseCards(a,o,result,std::max(10.7f*fs,ui::GetContentRegionAvail().y-ui::GetFrameHeightWithSpacing()-3));
        ui::SetNextItemWidth(-1);
        if(ui::SliderFloat("##phase",&rig.clock,0,duration,"%.3f s",ImGuiSliderFlags_AlwaysClamp))rig.playing=false;
    }
    ui::EndChild();if(side)ui::SameLine();
    if(ui::BeginChild("##poseSettings",{0,side?height:18*fs},ImGuiChildFlags_Borders)){
        float w=slot(3);
        constexpr const char* pages[]{"目标","动作源","映射"};
        for(int n=0;n<3;++n){
            if(n)ui::SameLine();
            bool lit=n==lab.page;
            if(lit)ui::PushStyleColor(ImGuiCol_Button,rgb(0x216495));
            if(ui::Button(pages[n],{w,0}))lab.page=n;
            if(lit)ui::PopStyleColor();
        }
        if(lab.page==0)endpointControls(a,o,result);
        if(lab.page==1)sourceControls(a,o,donor);
        if(lab.page==2)bindingControls(a,r,result,model,donor);
    }
    ui::EndChild();
}
