// Animation workbench. All edits target authored tracks. The playhead and
// the outgoing preview state are only applied to the Scene panel's copy.
namespace {
constexpr const char* motionLabels[]{"待机","跑动","攻击","受击","倒下","疾跑","跳跃","闪避"};
constexpr const char* eventLabels[]{"足尘","弧光","迸发","音效"};
constexpr ImU32 amber=IM_COL32(252,188,99,255),violet=IM_COL32(189,148,255,255);
struct RigWorkbench {
    int scene{-1},object{-1},frame{-10},state{1},from{-1},key{-1},event{-1};
    float clock{},outgoing{},age{};
    bool playing{true},dragging{},moved{},solo{};
    std::string mesh;
    void reset(float at=0){
        from=key=event=-1;clock=at;age=0;dragging=moved=false;
    }
};
RigWorkbench rig;
std::string_view stateName(const Object3D& o,int index){
    const auto& name=o.states[index].name;
    return name.empty()?std::string_view(defaultClips[index]):std::string_view(name);
}
void plotRig(App& a,const ChoreoTrack& tr,float duration,bool live,float clock,float height){
    const float font=ui::GetFontSize();
    auto d=ui::GetWindowDrawList();
    auto p=ui::GetCursorScreenPos();
    const float width=std::max(12.f*font,avail()),left=p.x+font*4.5f,right=p.x+width-font;
    const float top=p.y+2.4f*font,bottom=p.y+height-3.f*font,events=bottom+1.8f*font;
    auto x=[&](float t){return left+(right-left)*t;};
    auto y=[&](float w){return bottom-(bottom-top)*w;};
    auto key=[&](int i){auto& k=tr.keys[size_t(i)];return ImVec2{x(k.phase),y(k.weight)};};
    auto marker=[&](int i){return ImVec2{x(tr.events[size_t(i)].phase),events};};
    auto label=[&](float x0,float y0,ImU32 c,const char* text){d->AddText({x0,y0-.5f*font},c,text);};
    ui::InvisibleButton("##rigCurve",{width,height},ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight);
    bool hover=ui::IsItemHovered();
    auto mouse=ui::GetIO().MousePos;
    float phase=std::clamp((mouse.x-left)/(right-left),0.f,1.f);
    float weight=std::clamp((bottom-mouse.y)/(bottom-top),0.f,1.f);
    int hk=-1,he=-1;
    float best=.68f*font;
    auto hit=[&](ImVec2 at){
        float dist=std::hypot(mouse.x-at.x,mouse.y-at.y);
        if(dist<best){best=dist;return true;}
        return false;
    };
    if(hover){
        for(int i=0;i<int(tr.keys.size());++i)if(hit(key(i)))hk=i;
        for(int i=0;i<int(tr.events.size());++i)if(hit(marker(i)))he=i;
    }
    d->AddRectFilled(p,{p.x+width,p.y+height},rgb(0x101721),5);
    d->AddRectFilled({left,top},{right,bottom},rgb(0x182536),3);
    label(p.x+.5f*font,p.y+font,grey,"秒");
    label(p.x+.5f*font,top,green,"100%");
    label(p.x+.5f*font,(top+bottom)*.5f,grey,"权重");
    label(p.x+.5f*font,bottom,grey,"0%");
    label(p.x+.5f*font,events,amber,"事件");
    int ticks=width>36*font?8:4;
    for(int i=0;i<=ticks;++i){
        float t=float(i)/ticks,spot=x(t);
        d->AddLine({spot,top-.45f*font},{spot,bottom+.36f*font},rgb(0x344156));
        if(i%2&&width<50*font)continue;
        auto time=std::format("{:.2f}",duration*t);
        float tw=ui::CalcTextSize(time.c_str()).x;
        label(std::min(spot-.5f*tw,p.x+width-tw-4),p.y+font,grey,time.c_str());
    }
    for(int i=1;i<=3;++i)d->AddLine({left,y(i*.25f)},{right,y(i*.25f)},rgb(0x304355,153));
    d->AddLine({left,events},{right,events},rgb(0x4b392e),2.f);
    for(int i=0;i<96;++i){
        float t0=i/96.f,t1=(i+1)/96.f;
        auto at=[&](float t){return ImVec2{x(t),y(poseWeight(tr,t))};};
        auto b=at(t0),c=at(t1);
        if(!tr.layer.empty())d->AddQuadFilled(b,c,{c.x,bottom},{b.x,bottom},rgb(0x2dbca7,36));
        d->AddLine(b,c,tr.layer.empty()?grey:green,2.f);
    }
    for(int i=0;i<int(tr.keys.size());++i){
        auto at=key(i);
        float r=(hk==i||rig.key==i)?.44f*font:.33f*font;
        d->AddCircleFilled(at,r+2,rgb(0x102336));
        d->AddCircleFilled(at,r,rig.key==i||hk==i?white:green);
        if(tr.keys[i].rotation!=std::array<float,3>{})d->AddCircle(at,r+3,violet,14,1.5f);
    }
    for(int i=0;i<int(tr.events.size());++i){
        auto at=marker(i);
        float r=(he==i||rig.event==i)?.53f*font:.4f*font;
        d->AddLine({at.x,top},{at.x,events-r},rgb(0xffad62,75));
        d->AddQuadFilled({at.x,at.y-r},{at.x+r,at.y},{at.x,at.y+r},{at.x-r,at.y},
            he==i||rig.event==i?white:tr.events[i].kind==3?violet:amber);
    }
    float tick=x(std::clamp(clock/duration,0.f,1.f));
    d->AddLine({tick,top-.55f*font},{tick,p.y+height-4},blue,2);
    d->AddTriangleFilled({tick-6,top-.65f*font},{tick+6,top-.65f*font},{tick,top},blue);
    if(live)return;
    if(hk>=0){
        auto& k=tr.keys[hk];auto& v=k.rotation;
        ui::SetTooltip("%.3f s    %.0f%%\nX %.1f°    Y %.1f°    Z %.1f°",k.phase*duration,k.weight*100,v[0],v[1],v[2]);
    }
    else if(he>=0)ui::SetTooltip("%.3f s    %s",tr.events[he].phase*duration,eventLabels[tr.events[he].kind]);
    else if(hover&&mouse.x>=left&&mouse.x<=right)
        d->AddLine({mouse.x,top},{mouse.x,bottom},rgb(0x91bcff,150));
    if(ui::IsItemClicked(ImGuiMouseButton_Left)){
        rig.playing=false;rig.from=-1;rig.dragging=true;rig.moved=false;
        rig.key=hk;rig.event=he;
        if(hk>=0)rig.clock=tr.keys[hk].phase*duration;
        else if(he>=0)rig.clock=tr.events[he].phase*duration;
        else rig.clock=phase*duration;
    }
    if(!ui::IsItemActive()||!ui::IsMouseDown(0))rig.dragging=false;
    if(!rig.dragging||!ui::IsMouseDragging(0,1))return;
    if(rig.event<0&&rig.key<0){rig.clock=phase*duration;return;}
    if(!rig.moved){a.s.mark();rig.moved=true;}
    // The actual track exists if the handle came from this curve.
    auto& o=*a.s.project.space.find(rig.object);
    for(auto& edit:o.tracks)if(edit.state==rig.state){
        if(rig.key>=0&&rig.key<int(edit.keys.size())){
            int k=rig.key;
            float lo=k?edit.keys[k-1].phase+.0001f:0;
            float hi=k+1<int(edit.keys.size())?edit.keys[k+1].phase-.0001f:1;
            if(lo<=hi)edit.keys[k].phase=std::clamp(phase,lo,hi);
            edit.keys[k].weight=weight;
            rig.clock=edit.keys[k].phase*duration;
        }
        if(rig.event>=0&&rig.event<int(edit.events.size())){
            edit.events[rig.event].phase=std::min(.99999f,phase);
            rig.clock=edit.events[rig.event].phase*duration;
        }
    }
}
void numeric(Session& s,const char* id,float& value,float maxVal){
    float next=value;
    bool changed=ui::DragFloat(id,&next,.01f,0,maxVal,"%.2f",ImGuiSliderFlags_AlwaysClamp);
    bool start=firstEdit();
    if(changed&&std::isfinite(next)){
        if(start)s.mark();
        value=std::clamp(next,0.f,maxVal);
    }
}
void trackInspector(App& a,Object3D& o,const GltfModel& model,ChoreoTrack& tr,float duration){
    auto& s=a.s;auto& state=o.states[rig.state];
    auto row=[](const char* name){
        ui::AlignTextToFramePadding();ui::TextColored(muted,"%s",name);
        ui::SameLine(4.8f*ui::GetFontSize());ui::SetNextItemWidth(-1);
    };
    row("主动作");
    if(ui::BeginCombo("##base",resolvedClip(model,stateName(o,rig.state))->name.c_str())){
        for(auto& action:model.clips)if(ui::Selectable(action.name.c_str(),action.name==state.name)){
            s.mark();state.name=action.name;tr.duration=std::clamp(action.duration,.001f,3600.f);
            rig.reset();
        }
        ui::EndCombo();
    }
    row("速率");
    numeric(s,"##rate",state.rate,8);
    row("过渡秒");
    numeric(s,"##fade",state.fade,3);
    row("叠加");
    if(ui::BeginCombo("##layer",tr.layer.empty()?"关闭":tr.layer.c_str())){
        if(ui::Selectable("关闭",tr.layer.empty())){s.mark();tr.layer.clear();}
        for(auto& action:model.clips)if(ui::Selectable(action.name.c_str(),action.name==tr.layer)){
            s.mark();tr.layer=action.name;
        }
        ui::EndCombo();
    }
    auto nodeName=[&](int i){
        if(i<0)return std::string("全身");
        if(i>=int(model.nodeNames.size()))return std::string("节点丢失");
        return std::format("{}   {}",i,model.nodeNames[i]);
    };
    row("遮罩根");
    if(ui::BeginCombo("##node",nodeName(tr.root).c_str())){
        for(int i=-1;i<int(model.nodeNames.size());++i)if(ui::Selectable(nodeName(i).c_str(),i==tr.root)){
            s.mark();tr.root=i;
        }
        ui::EndCombo();
    }
    ui::SetItemTooltip("叠加层只影响此节点及全部后代，选择关键帧可修正该节点局部 XYZ 角度");
    row("叠加速率");numeric(s,"##speed",tr.speed,8);
    row("缓动");
    int ease=tr.easing;
    constexpr const char* curve[]{"平滑","线性","缓入","缓出"};
    if(ui::Combo("##ease",&ease,curve,4)){s.mark();tr.easing=ease;}
    ui::SetItemTooltip("同时作用于状态过渡与关键帧插值");
    if(std::abs(tr.duration-duration)>.0001f){
        ui::TextColored({1,.76f,.43f,1},"源动作时长已改变");
        if(ui::Button("将轨道对齐此片段")){s.mark();tr.duration=duration;}
    }
    if(ui::Button("移除本状态分层与事件",{-1,0})){
        s.mark();std::erase_if(o.tracks,[](auto& t){return t.state==rig.state;});rig.reset();
    }
}
void cueSettings(App& a,ChoreoTrack& tr,float duration){
    auto& s=a.s;
    if(rig.key>=0&&rig.key<int(tr.keys.size())){
        auto& k=tr.keys[rig.key];
        const float fs=ui::GetFontSize(),width=avail();
        ui::AlignTextToFramePadding();
        ui::TextColored(mint,"帧 %02d  %.3f s",rig.key+1,k.phase*duration);
        ui::SameLine();ui::SetNextItemWidth(std::min(4.f*fs,avail()*.38f));
        numeric(s,"##weight",k.weight,1);
        ui::SetItemTooltip("叠加权重，范围 0 到 1");
        if(tr.root>=0){
            if(width>33*fs)ui::SameLine();
            constexpr ImU32 axes[]{IM_COL32(255,145,135,255),green,blue};
            constexpr const char* formats[]{"X %.1f°","Y %.1f°","Z %.1f°"};
            float dial=std::clamp((avail()-8*fs)/3,3.1f*fs,5.4f*fs);
            for(int axis=0;axis<3;++axis){
                if(axis)ui::SameLine();
                ui::PushID(axis);ui::PushStyleColor(ImGuiCol_Text,axes[axis]);
                ui::SetNextItemWidth(dial);
                float v=k.rotation[axis];
                bool changed=ui::DragFloat("##rotation",&v,.25f,-360,360,formats[axis],ImGuiSliderFlags_AlwaysClamp);
                bool start=firstEdit();
                ui::SetItemTooltip("局部旋转修正    X 俯仰    Y 偏航    Z 滚转（度）");
                if(changed&&std::isfinite(v)&&std::abs(v)<=360){
                    if(start)s.mark();
                    k.rotation[axis]=v;
                }
                ui::PopStyleColor();ui::PopID();
            }
        }else if(width>31*fs){ui::SameLine();ui::TextDisabled("指定遮罩根后可调 XYZ");}
        if(width>22*fs)ui::SameLine();
        if(ui::Button("删除关键帧")){
            s.mark();tr.keys.erase(tr.keys.begin()+rig.key);rig.key=-1;
        }
    }else if(rig.event>=0&&rig.event<int(tr.events.size())){
        auto& e=tr.events[rig.event];
        ui::AlignTextToFramePadding();ui::TextColored({1,.76f,.43f,1},"事件  %.3f s",e.phase*duration);
        ui::SameLine();ui::SetNextItemWidth(std::min(12.f*ui::GetFontSize(),avail()*.55f));
        if(ui::BeginCombo("##cue",e.kind==3?e.sound.c_str():eventLabels[e.kind])){
            for(int i=0;i<3;++i)if(ui::Selectable(eventLabels[i],e.kind==i)){
                s.mark();e.kind=i;e.sound.clear();
            }
            ui::SeparatorText("项目音效");
            for(auto& sound:s.project.assets)if(sound.kind==Kind::Audio&&ui::Selectable(sound.name.c_str(),sound.name==e.sound)){
                s.mark();e.kind=3;e.sound=sound.name;
            }
            ui::EndCombo();
        }
        ui::SameLine();
        if(ui::Button("删除事件")){s.mark();tr.events.erase(tr.events.begin()+rig.event);rig.event=-1;}
    }else if(tr.layer.empty())ui::TextColored(muted,"选择叠加片段启用权重曲线，事件可单独使用");
    else ui::TextColored(muted,"圆点调权重，紫环含骨骼旋转，菱形控制特效或音效");
}
#include "match_panel.inl"
void liveMotion(App& a){
    const auto& world=a.s.game.world();
    const auto* o=world.space.find(world.expedition.player);
    if(!o){ui::TextColored(muted,"进入冒险关卡查看玩家姿态");return;}
    ui::TextColored(mint,"实时姿态   %s    /    %s    %.3f s",o->name.c_str(),motionLabels[int(o->motion)],o->animTime);
    ui::SameLine();ui::TextColored(muted,"%s  →  %s    %.0f%%",o->previousClip.c_str(),o->clip.c_str(),100*o->blend);
    if(a.showMatch&&o->matching.enabled&&!world.expedition.actors.empty()){
        auto& state=world.expedition.actors.front().matcher;
        if(!state.bank)ui::TextColored(muted,"运动库未就绪，已回退到状态机");
        else reportMotion(state,*o,avail(),ui::GetContentRegionAvail().y-5);
        return;
    }
    if(auto* t=stateTrack(o->tracks,int(o->motion))){
        bool loop=o->motion!=Motion3D::Death&&o->motion!=Motion3D::Attack&&o->motion!=Motion3D::Hit;
        float time=std::max(0.f,o->animTime*o->animationSpeed);
        if(loop)time=std::fmod(time,t->duration);
        plotRig(a,*t,t->duration,true,time,ui::GetFontSize()*10.f);
    }else ui::TextColored(muted,"此状态仅使用主动作");
}
#include "foot_panel.inl"
#include "body_panel.inl"
void rigPanel(App& a){
    auto& s=a.s;
    if(s.running){liveMotion(a);return;}
    auto& m=s.project.space;
    auto* o=m.find(a.object3D);
    auto actor=[](const Object3D& item){
        using R=Role3D;
        return (item.role==R::Player||item.role==R::Enemy)&&gltfName(item.mesh);
    };
    if(!o||!actor(*o))o=nullptr;
    if(!o)for(auto& item:m.objects)if(actor(item)&&item.role==Role3D::Player){o=&item;break;}
    const float fs=ui::GetFontSize();
    const float total=avail();
    ui::SetNextItemWidth(std::min(10.f*fs,avail()*.43f));
    if(ui::BeginCombo("##actor",o?o->name.c_str():"选择角色")){
        for(auto& item:m.objects)if(actor(item)){
            ui::PushID(item.id);
            if(ui::Selectable(item.name.c_str(),o==&item)){a.select3D(item.id);o=&item;}
            ui::PopID();
        }
        ui::EndCombo();
    }
    if(!o||!m.adventure){ui::TextWrapped("切换到冒险关卡，为玩家或敌人绑定带动画的 glTF 模型。");return;}
    auto* asset=s.project.asset(o->mesh);
    if(!asset){ui::TextColored(muted,"未找到模型文件");return;}
    static unsigned revision=~0u;
    static GltfModel model;
    static std::string error;
    if(rig.mesh!=o->mesh||revision!=s.assetRevision){
        revision=s.assetRevision;rig.mesh=o->mesh;model={};error.clear();rig.object=-1;
        if(asset->parsedGltf)model=*asset->parsedGltf;
        else parseGltf(asset->data,model,error);
    }
    if(model.clips.empty()&&!model.joints){ui::TextColored(muted,"%s",error.empty()?"当前模型没有动画片段":error.c_str());return;}
    if(rig.scene!=s.project.sceneId||rig.object!=o->id){
        rig.scene=s.project.sceneId;rig.object=o->id;rig.state=1;rig.reset();rig.playing=true;rig.solo=false;
    }
    rig.frame=ui::GetFrameCount();
    ui::SameLine();
    if(ui::Button(rig.playing?"暂停":"播放"))rig.playing=!rig.playing;
    ui::SameLine();
    if(ui::Button("复位")){rig.reset();rig.playing=false;if(a.showMatch)matcher.rewind();}
    if(total>=26*fs)ui::SameLine();
    if(ui::Button("聚焦")){
        a.select3D(o->id);a.orbit.target=o->pos;a.orbit.pitch=8;
        a.orbit.yaw=o->rotation.y-145;a.orbit.distance=std::max(2.f,o->size.y*1.65f);
    }
    ui::SetItemTooltip("近距离查看骨骼与分层效果");
    ui::SameLine();
    if(ui::Checkbox("足部 IK",&a.showFootIK)&&a.showFootIK)a.showBodyIK=a.showMatch=false;
    if(total>33*fs)ui::SameLine();
    if(ui::Checkbox("全身 IK",&a.showBodyIK)&&a.showBodyIK)a.showFootIK=a.showMatch=false;
    if(total>41*fs)ui::SameLine();
    if(ui::Checkbox("运动匹配",&a.showMatch)&&a.showMatch)a.showBodyIK=a.showFootIK=false;
    if(a.showMatch!=matcher.active){
        matcher.active=a.showMatch;matcher.attempted=false;rig.reset();rig.playing=true;
    }
    if(model.clips.empty()&&!a.showFootIK&&!a.showMatch)a.showBodyIK=true;
    if(a.showBodyIK!=motionLab.active){
        motionLab.active=a.showBodyIK;motionLab.bypass=false;rig.reset();rig.playing=true;
    }
    if(a.showFootIK!=feet.active){
        feet.active=a.showFootIK;rig.reset();rig.playing=true;
    }
    if(!a.showFootIK&&!a.showBodyIK&&!a.showMatch){
        if(total>=49*fs)ui::SameLine();
        ui::Checkbox("仅主层",&rig.solo);
    }
    if(total>=62*fs){
        ui::SameLine();ui::TextColored(mint,"%02u 关节    %zu 片段",model.joints,model.clips.size());
    }
    if(a.showMatch){matchPanel(a,*o,model);return;}
    if(a.showFootIK){footPanel(a,*o,model);return;}
    if(a.showBodyIK){bodyPanel(a,*o,model);return;}
    const int cols=total>33.f*fs?8:4;
    const float bw=slot(cols);
    for(int i=0;i<8;++i){
        if(i%cols)ui::SameLine();
        bool selected=i==rig.state;
        if(selected)ui::PushStyleColor(ImGuiCol_Button,rgb(0x216495));
        if(ui::Button(motionLabels[i],{bw,0})&&!selected){
            int prior=rig.state;float elapsed=rig.clock;
            rig.reset();rig.from=prior;rig.outgoing=elapsed;rig.state=i;rig.playing=true;
        }
        if(selected)ui::PopStyleColor();
        if(stateTrack(o->tracks,i)){
            auto corner=ui::GetItemRectMax();
            ui::GetWindowDrawList()->AddCircleFilled({corner.x-6,corner.y-5},2.5f,green);
        }
    }
    int index=rig.state;
    auto& base=o->states[index];
    const auto* action=resolvedClip(model,stateName(*o,index));
    if(!action)return;
    float duration=std::clamp(action->duration,.001f,3600.f);
    rig.clock=std::clamp(rig.clock,0.f,duration);
    if(rig.playing){
        float dt=std::min(ui::GetIO().DeltaTime,.1f);
        rig.clock=std::fmod(rig.clock+dt*o->animationSpeed*base.rate,duration);
        rig.age+=dt;
        if(rig.from>=0)rig.outgoing+=dt*o->animationSpeed*o->states[rig.from].rate;
        if(rig.age>=base.fade)rig.from=-1;
    }
    ChoreoTrack fresh;fresh.state=index;fresh.duration=duration;
    ChoreoTrack* selected=nullptr;
    for(auto& t:o->tracks)if(t.state==index)selected=&t;
    auto& tr=selected?*selected:fresh;
    if(rig.key>=int(tr.keys.size()))rig.key=-1;
    if(rig.event>=int(tr.events.size()))rig.event=-1;
    auto ensureTrack=[&]()->ChoreoTrack&{
        s.mark();
        if(!selected){o->tracks.push_back(fresh);selected=&o->tracks.back();}
        return *selected;
    };
    const bool side=total>=44*fs;
    float area=std::max(13.f*fs,ui::GetContentRegionAvail().y);
    ui::PushID(o->id);ui::PushID(index);
    if(ui::BeginChild("##take",{side?total-17*fs:0,area})){
        ui::BeginDisabled(tr.keys.size()>=32);
        if(ui::Button("＋ 关键帧")){
            float phase=rig.clock/duration;
            auto& edit=ensureTrack();
            auto it=std::lower_bound(edit.keys.begin(),edit.keys.end(),phase,[](auto& k,float t){return k.phase<t;});
            if(it!=edit.keys.begin()&&phase-(it-1)->phase<.0001f)--it;
            else if(it==edit.keys.end()||it->phase-phase>=.0001f)
                it=edit.keys.insert(it,poseKey(edit,phase));
            rig.key=int(it-edit.keys.begin());rig.event=rig.from=-1;rig.playing=false;
        }
        ui::EndDisabled();
        ui::SameLine();ui::BeginDisabled(tr.events.size()>=32);
        if(ui::Button("＋ 事件")){
            auto& edit=ensureTrack();
            edit.events.push_back({std::min(.99999f,rig.clock/duration),1,{}});
            rig.event=int(edit.events.size())-1;rig.key=rig.from=-1;rig.playing=false;
        }
        ui::EndDisabled();
        if(avail()>23*fs){ui::SameLine();ui::TextColored(mint,"%.3f / %.3f s",rig.clock,duration);}
        if(avail()>36*fs&&!tr.layer.empty()){
            ui::SameLine();ui::TextColored(muted,"%s  +  %s",action->name.c_str(),tr.layer.c_str());
        }
        float h=std::max(9.1f*fs,ui::GetContentRegionAvail().y-ui::GetFrameHeightWithSpacing()-2);
        plotRig(a,tr,duration,false,rig.clock,h);
        if(selected)cueSettings(a,*selected,duration);
        else ui::TextColored(muted,"拖动时间轴定位，再添加关键帧或事件");
    }
    ui::EndChild();
    if(side)ui::SameLine();
    if(ui::BeginChild("##rigProperties",{0,side?area:15*fs},ImGuiChildFlags_Borders)){
        if(selected)trackInspector(a,*o,model,*selected,duration);
        else{
            ui::TextColored(accent,"主层    %s",action->name.c_str());
            ui::TextWrapped("为当前状态添加分层，设置遮罩骨骼、动作、时长与缓动。");
            if(ui::Button("＋ 添加分层",{-1,0})){
                auto& edit=ensureTrack();
                for(auto& clip:model.clips)if(clip.name!=action->name){edit.layer=clip.name;break;}
                edit.keys={{0,0},{.5f,.65f},{1,0}};
            }
        }
    }
    ui::EndChild();ui::PopID();ui::PopID();
}
}
void App::previewChoreography(Space& scene){
    if(s.running||s.project.sceneId!=rig.scene||ui::GetFrameCount()-rig.frame>1)return;
    auto* o=scene.find(rig.object);
    if(!o||o->mesh!=rig.mesh)return;
    if(showMatch){
        if(matcher.playback.current<0||!o->matching.enabled||matcher.scene!=rig.scene||matcher.actor!=o->id)return;
        auto& v=matcher.avatar;
        o->motion=v.motion;o->clip=v.clip;o->animTime=v.animTime;
        o->previousClip=v.previousClip;o->previousTime=v.previousTime;
        o->lastMotion=v.lastMotion;o->blend=v.blend;
        return;
    }
    if(showFootIK){
        o->body.enabled=false;
        o->motion=Motion3D::Idle;o->clip=stateName(*o,0);
        o->animTime=rig.clock;o->animationSpeed=1;
        if(feet.bypass)o->footing.enabled=false;
        footingStand(*o,scene);return;
    }
    if(showBodyIK){
        o->motion=Motion3D(o->body.state);o->clip=stateName(*o,o->body.state);
        o->animTime=rig.clock;o->animationSpeed=1;
        if(motionLab.bypass)o->body.enabled=false;
        return;
    }
    o->motion=Motion3D(rig.state);
    o->clip=stateName(*o,rig.state);
    // Scrubbing to the last key of a looping clip must show its end pose.
    o->animTime=rig.playing?rig.clock:std::nextafter(rig.clock,0.f);o->animationSpeed=1;
    if(rig.solo)o->tracks.clear();
    if(rig.from>=0&&o->states[rig.state].fade>0){
        auto* t=stateTrack(o->tracks,rig.state);
        o->lastMotion=Motion3D(rig.from);o->previousClip=stateName(*o,rig.from);o->previousTime=rig.outgoing;
        o->blend=easePose(std::clamp(rig.age/o->states[rig.state].fade,0.f,1.f),t?t->easing:0);
    }
}
