// The workbench uses the same matching step as player and enemy simulation.
// This scratch controller only modifies the Scene viewport's preview copy.
struct MatcherPreview {
    bool active{},attempted{};
    int page{},scene{},actor{};
    unsigned revision{};
    float speed{1},curve{126},age{},previousRate{1};
    MotionPlayback playback;
    Object3D avatar;
    void rewind(){
        auto bank=playback.bank;
        playback={};playback.bank=bank;
        avatar.clip.clear();avatar.animTime=0;avatar.previousTime=0;
        avatar.previousClip.clear();avatar.blend=1;avatar.motion=Motion3D::Idle;
        avatar.rotation.y=0;age=0;previousRate=1;
    }
};
MatcherPreview matcher;
constexpr const char* gaitNames[]{"待机","慢走","跑步","疾跑","左弯","右弯"};
void reportMotion(const MotionPlayback& play,const Object3D& obj,float width,float height){
    if(!play.bank||play.current<0){
        ui::TextColored(muted,"战斗、腾空或闪避中，运动检索已暂停");return;
    }
    auto& take=play.bank->takes[play.current];
    float fs=ui::GetFontSize();
    auto d=ui::GetWindowDrawList();auto corner=ui::GetCursorScreenPos();
    width=std::max(width,12*fs);height=std::max(height,7.85f*fs);
    bool chart=width>21*fs;
    float plane=chart?std::min(.4f*width,1.4f*height):0.f;
    ui::InvisibleButton("##motionReport",{width,height});
    auto left=corner.x+plane+(chart?.4f*fs:0),right=corner.x+width;
    d->AddRectFilled(corner,{right,corner.y+height},rgb(0x101923),6);
    if(chart){
        float x=corner.x+.5f*plane,y=corner.y+height-.6f*fs;
        float k=std::min((height-2.65f*fs)/.87f,plane*.77f);
        auto drawPoint=[&](float lateral,float ahead){return ImVec2{x+lateral*k,y-ahead*k};};
        for(int i=-2;i<=2;++i)d->AddLine(drawPoint(.2f*i,0),drawPoint(.2f*i,.8f),rgb(0x243749));
        for(int i=0;i<=4;++i)d->AddLine(drawPoint(-.4f,.2f*i),drawPoint(.4f,.2f*i),rgb(0x243749));
        auto line=[&](float t){
            float a=play.turn*t;
            if(std::abs(play.turn)<.0001f)return drawPoint(0,play.speed*t);
            return drawPoint(play.speed*(1-std::cos(a))/play.turn,play.speed*std::sin(a)/play.turn);
        };
        auto phase=std::fmod(std::max(obj.animTime,0.f)*obj.animationSpeed,take.duration)/take.duration;
        int index=std::clamp(int(phase*float(take.frames.size())),0,int(take.frames.size())-1);
        auto& frame=take.frames[index];
        d->PushClipRect(corner,{corner.x+plane,corner.y+height},true);
        ImVec2 last{x,y};
        for(int j=1;j<=24;++j){
            float t=.55f*j/24;
            auto next=line(t);
            d->AddLine(last,next,blue,2);last=next;
        }
        last={x,y};
        for(auto p:frame.path){
            auto next=drawPoint(p.x,p.y);
            d->AddLine(last,next,green,1.5f);
            d->AddCircleFilled(next,fs*.22f,green);last=next;
        }
        d->AddCircleFilled({x,y},fs*.27f,white);
        d->AddText({corner.x+.6f*fs,corner.y+.28f*fs},blue,"预测");
        d->AddText({corner.x+3.4f*fs,corner.y+.28f*fs},green,"匹配");
        d->PopClipRect();
        d->AddLine({corner.x+plane,corner.y},{corner.x+plane,corner.y+height},rgb(0x2f4258));
    }
    const float rowH=(height-.36f*fs)/6;
    for(int j=0;j<6;++j){
        float y=corner.y+.18f*fs+rowH*(j+.5f);
        bool chosen=j==play.current;
        bool used=play.winners[j]>=0;
        if(chosen)d->AddRectFilled({left,y-rowH*.49f},{right,y+rowH*.49f},rgb(0x153d40),4);
        d->AddText({left+.45f*fs,y-fs*.5f},chosen?green:grey,gaitNames[j]);
        ImVec2 lo{left+3.4f*fs,y-.145f*fs},hi{right-4.1f*fs,y+.145f*fs};
        if(hi.x>lo.x){
            d->AddRectFilled(lo,hi,rgb(0x324659),3);
            if(used){
                float score=1.f/(1.f+play.costs[j]);
                d->AddRectFilled(lo,{lo.x+(hi.x-lo.x)*score,hi.y},chosen?green:blue,3);
            }
        }
        auto price=used?std::format("{:.2f}",std::min(999.f,play.costs[j])):"–";
        d->AddText({right-ui::CalcTextSize(price.c_str()).x-.56f*fs,y-.5f*fs},chosen?green:grey,price.c_str());
    }
    if(ui::IsItemHovered()){
        ui::BeginTooltip();
        ui::Text("检索 %u 次    切换 %u 次    采样帧 %u",play.searches,play.switches,play.bank->frames);
        ui::Text("蓝色为未来轨迹，绿色为选中动作的 0.15 / 0.32 / 0.55 秒采样。");
        ui::Text("数值为最低代价，条形越长越匹配。");
        for(int j=0;j<6;++j)if(play.winners[j]>=0)
            ui::Text("%s    %s    帧 %d",gaitNames[j],play.bank->takes[j].name.c_str(),play.winners[j]+1);
        ui::EndTooltip();
    }
}
void matchPanel(App& app,Object3D& o,const GltfModel& model){
    auto& s=app.s;
    auto& cfg=o.matching;
    float fs=ui::GetFontSize(),width=avail();
    auto& lab=matcher;
    if(!lab.attempted||lab.revision!=s.assetRevision||lab.scene!=s.project.sceneId||lab.actor!=o.id||
       lab.avatar.mesh!=o.mesh||lab.avatar.states!=o.states||lab.avatar.body.targetMap!=o.body.targetMap||
       lab.avatar.matching.walkSpeed!=cfg.walkSpeed||lab.avatar.matching.extra!=cfg.extra){
        lab.actor=o.id;lab.scene=s.project.sceneId;lab.revision=s.assetRevision;
        lab.avatar=o;lab.attempted=true;lab.playback.bank=sampleMotionBank(model,o);
        lab.rewind();
    }
    auto& a=lab.avatar;
    a.matching=cfg;a.animationSpeed=o.animationSpeed;a.tracks=o.tracks;
    bool enabled=cfg.enabled;
    if(ui::Checkbox("启用",&enabled)){s.mark();cfg.enabled=enabled;a.matching.enabled=enabled;lab.rewind();}
    if(width>=23*fs)ui::SameLine();
    if(ui::Button("转向与步速"))lab.page=0;
    ui::SameLine();if(ui::Button("权重"))lab.page=1;
    ui::SameLine();if(ui::Button("片段"))lab.page=2;
    auto& play=lab.playback;
    if(play.bank&&(rig.playing||play.current<0)){
        // Always evaluate the lab, even when the author has disabled playback
        // on the actual actor. Only enabled profiles override its Scene pose.
        a.matching.enabled=true;
        float dt=std::clamp(ui::GetIO().DeltaTime,.001f,.08f);
        a.rotation.y=std::remainder(a.rotation.y+dt*lab.curve,360.f);
        play.vz=lab.speed;
        float from{},to{};
        advanceMatching(a,play,Motion3D::Run,dt,lab.age,lab.previousRate,from,to);
    }
    if(play.bank&&width>=37*fs){
        ui::SameLine();
        ui::TextColored(mint,"%u 帧   %s   %.2f s",play.bank->frames,a.clip.c_str(),a.animTime*a.animationSpeed);
    }
    ui::PushID(o.id);
    bool side=width>39*fs;
    float area=std::max(fs*9,ui::GetContentRegionAvail().y);
    if(ui::BeginChild("##matchLab",{side?width-17.3f*fs:0,area})){
        if(!play.bank)ui::TextWrapped("需要可识别的髋、膝、脚踝及不同的待机、跑步片段。检查全身 IK 的目标骨骼映射或状态机。");
        else if(a.animationSpeed<=0)ui::TextWrapped("请先将模型的动画速度设为大于零。");
        else reportMotion(play,a,avail(),ui::GetContentRegionAvail().y-2);
    }
    ui::EndChild();
    if(side)ui::SameLine();
    if(ui::BeginChild("##matchTuning",{0,side?area:12*fs},ImGuiChildFlags_Borders)){
        auto adjust=[&](const char* name,float& value,float lo,float hi,bool authored=true){
            float next=value;
            ui::SetNextItemWidth(std::max(4.f*fs,avail()-5.25f*fs));
            bool changed=ui::SliderFloat(name,&next,lo,hi,"%.2f",ImGuiSliderFlags_AlwaysClamp);
            bool start=firstEdit();
            if(changed&&std::isfinite(next)){
                if(authored&&start)s.mark();
                value=next;
            }
        };
        if(lab.page==0){
            adjust("步速比",lab.speed,0,1.6f,false);
            adjust("偏航 °/s",lab.curve,-220,220,false);
            if(ui::Button("站立")){lab.speed=0;lab.curve=0;}
            ui::SameLine();if(ui::Button("步行")){lab.speed=cfg.walkSpeed;lab.curve=0;}
            ui::SameLine();if(ui::Button("疾跑")){lab.speed=1.48f;lab.curve=0;}
            if(ui::Button("左弯")){lab.speed=1;lab.curve=-137;}
            ui::SameLine();if(ui::Button("直行")){lab.speed=1;lab.curve=0;}
            ui::SameLine();if(ui::Button("右弯")){lab.speed=1;lab.curve=137;}
            ui::TextDisabled("仅预览    检索 %u 次",play.searches);
        }else if(lab.page==1){
            adjust("轨迹",cfg.trajectory,0,4);adjust("姿态",cfg.pose,0,4);
            adjust("足速",cfg.velocity,0,4);adjust("连续性",cfg.continuity,0,4);
            adjust("过渡秒",cfg.transition,.02f,.5f);adjust("检索 Hz",cfg.cadence,3,30);
        }else{
            for(int i=0;i<3;++i){
                auto& key=cfg.extra[i];
                auto preview=key==-1?"自动":key==-2?"禁用":key<int(model.clips.size())?model.clips[key].name.c_str():"片段缺失";
                ui::SetNextItemWidth(std::max(4.f*fs,avail()-4.f*fs));
                if(ui::BeginCombo(gaitNames[i?i+3:1],preview)){
                    for(int j=-2;j<int(model.clips.size())&&j<2048;++j){
                        ui::PushID(j);
                        if(ui::Selectable(j==-2?"禁用":j==-1?"自动":model.clips[j].name.c_str(),key==j)){
                            s.mark();key=j;
                        }
                        ui::PopID();
                    }
                    ui::EndCombo();
                }
            }
            adjust("慢走比",cfg.walkSpeed,.1f,.9f);
            ui::TextWrapped("待机、跑步、疾跑使用当前角色的状态机映射。");
        }
    }
    ui::EndChild();ui::PopID();
}
