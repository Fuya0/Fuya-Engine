// Included inside expedition.cpp, beside the actor and particle helpers.
void animate(World& w,Object3D& o,Actor& a,Motion3D next,float dt,float pace=1){
    float from{},to{};
    if(advanceMatching(o,a.matcher,next,dt,a.fadeTime,a.previousRate,from,to))next=o.motion;
    else{
        const auto& state=o.states[int(next)];
        const auto name=state.name.empty()?std::string_view(defaultClips[int(next)]):std::string_view(state.name);
        const auto* track=stateTrack(o.tracks,int(next));
        const bool enter=o.motion!=next||o.clip!=name;
        if(enter){
            o.lastMotion=o.motion;o.previousClip=o.clip;o.previousTime=std::max(0.f,o.animTime);
            a.previousRate=o.states[int(o.motion)].rate;
            o.motion=next;o.clip=name;o.animTime=0;
            a.fadeTime=0;o.blend=o.previousClip.empty()?1.f:0.f;
        }
        if(o.blend<1){
            o.previousTime+=dt*a.previousRate;
            a.fadeTime+=dt;
            float u=state.fade>.0001f?std::min(1.f,a.fadeTime/state.fade):1.f;
            o.blend=easePose(u,track?track->easing:0);
            if(o.blend>=1)o.previousClip.clear();
        }
        from=enter?-1.f:o.animTime*o.animationSpeed;
        if(next==Motion3D::Attack)o.animTime=a.swing*.595f*state.rate;
        else o.animTime=std::max(0.f,o.animTime)+dt*state.rate*pace;
        to=o.animTime*o.animationSpeed;
    }
    const auto* track=stateTrack(o.tracks,int(next));
    if(!track||track->events.empty())return;
    bool loop=next!=Motion3D::Attack&&next!=Motion3D::Death&&next!=Motion3D::Hit;
    dispatchPoseEvents(*track,from,to,loop,[&](const PoseEvent& e){
        if(e.kind==0)particles(w.space,o.pos-V3{0,o.size.y*.43f,0},0xcab58d,3);
        else if(e.kind==1)particles(w.space,o.pos+a.facing*.95f,0x74ebff,8);
        else if(e.kind==2)particles(w.space,o.pos,0xffc46b,13);
        else cue(w,e.sound.c_str());
    });
}
