// Scene-local task graph. Progress by one edge per event, including cycles.
int bit(Prize p){ return p==Prize::None?0:1<<(int(p)-1); }
void journalNote(Journal& j,std::string text){
    j.notice=std::move(text);j.noticeTime=2.3f;
}
void prize(World& w,Prize kind){
    static const char* names[]={"","获得烬辉剑    攻击力 +16","获得星纹甲    减伤 35%","习得风雷    1 范围打击","习得星盾    2 护盾与治疗","生命已恢复"};
    if(kind==Prize::None||(w.journal.gear&bit(kind)))return;
    auto& j=w.journal;
    if(kind==Prize::Heal){
        auto& a=w.expedition.actors.front();a.hp=a.maxHp;
    }else{
        j.gear|=bit(kind);
        if(kind==Prize::Blade||kind==Prize::Armor)j.equipped|=bit(kind);
    }
    journalNote(j,names[int(kind)]);cue(w,"crystal.wav");
}
void progress(World& w,const Scene& s,const Object3D& hero,const Pad& p){
    auto& j=w.journal;
    bool press=(p.interact||p.choice)&&!j.held;
    j.held=p.interact||p.choice;
    auto* q=s.story.find(j.node);
    if(!q)return;
    auto& f=w.expedition;
    bool done=false;
    switch(q->trigger){
    case Trigger::Talk:done=press&&p.interact;break;
    case Trigger::Choice:
        done=press;
        if(done)j.choice=p.choice?2:1;
        break;
    case Trigger::Collect:done=w.score>=q->count;break;
    case Trigger::Defeat:done=f.kills>=q->count;break;
    case Trigger::Camp:done=f.checkpoint!=0;break;
    case Trigger::Boss:
        for(auto& a:f.actors)if(a.id==s.story.boss)done=a.hp==0;
        break;
    case Trigger::Reach:
        if(auto* target=w.space.find(q->count))done=dist(hero.pos,target->pos)<3.f;
        break;
    case Trigger::Cast:done=j.casts>=q->count;break;
    }
    if(!done)return;
    j.node=q->trigger==Trigger::Choice&&p.choice?q->alt:q->next;
    ++j.completed;j.finished=!j.node;
    j.saving=true;
    prize(w,q->prize);
}
void trail(Space& m,V3 centre,float radius,unsigned tint,int count){
    for(int i=0;i<count&&m.sparks.size()<240;++i){
        float angle=i*6.2831853f/count;
        V3 offset{std::cos(angle)*radius,0,std::sin(angle)*radius};
        auto pos=centre+offset;
        if(m.terrain.valid())pos.y=m.terrain.height(pos.x,pos.z)+.13f;
        m.sparks.push_back({pos,{0,1.4f,0},.13f,.067f,tint});
    }
}
bool adventureInput(World& w,const Scene& s,Dynamics& dyn,Object3D& hero,const Pad& p,float dt){
    auto& j=w.journal;auto& m=w.space;auto& f=w.expedition;
    auto& player=f.actors.front();
    const bool one=p.storm&&!j.stormHeld,two=p.ward&&!j.wardHeld;
    if(p.gear&&!j.gearHeld)j.bag=!j.bag;
    j.stormHeld=p.storm;j.wardHeld=p.ward;j.gearHeld=p.gear;
    if(j.bag){
        if(one&&(j.gear&1))j.equipped^=1;
        if(two&&(j.gear&2))j.equipped^=2;
        return true;
    }
    if(auto* q=s.story.find(j.node);q&&(q->trigger==Trigger::Talk||q->trigger==Trigger::Choice)){
        progress(w,s,hero,p);
        return true;
    }
    if(!(p.interact||p.choice))j.held=false;
    decay(j.noticeTime,dt);decay(j.storm,dt);decay(j.ward,dt);decay(j.shield,dt);decay(j.blast,dt);
    if(one&&(j.gear&bit(Prize::Storm))&&!j.storm&&!player.stun){
        j.storm=4.2f;j.wave=.45f;++j.casts;
        cue(w,"slash.wav");
        for(auto& a:f.actors)if(a.id!=hero.id&&a.hp>0){
            auto& o=*m.find(a.id);
            if(dist(o.pos,hero.pos)<7.5f&&dyn.clear(hero.pos,o.pos)){
                harm(w,dyn,a,o,68,unit(o.pos-hero.pos));
                particles(m,o.pos,0x66ddff,17);
            }
        }
    }
    if(two&&(j.gear&bit(Prize::Ward))&&!j.ward){
        j.ward=10;j.shield=2.1f;player.hp=std::min(player.maxHp,player.hp+36);
        player.invulnerable=std::max(player.invulnerable,j.shield);++j.casts;cue(w,"portal.wav");
        particles(m,hero.pos,0x60ffbd,40);
    }
    bool pulse=int(w.time*24)!=int((w.time-dt)*24);
    if(j.shield&&pulse)trail(m,hero.pos,1.15f,0x71ffc5,26);
    if(j.wave){
        if(pulse)trail(m,hero.pos,7.5f*(1-j.wave/.45f),0x62eaff,42);
        decay(j.wave,dt);
    }
    // A marked strike snapshots the target before the telegraph starts.
    for(auto& a:f.actors)if(a.id==s.story.boss&&a.hp>0){
        auto& o=*m.find(a.id);
        bool raging=a.hp*2<=a.maxHp;
        if(raging){o.pace=std::max(4.1f,o.pace);o.glow=.48f;o.color=0xff614b;}
        if(dist(o.pos,hero.pos)<16.f)decay(j.recharge,dt);
        if(!j.recharge){
            j.target=hero.pos;j.windup=raging?.88f:1.22f;j.recharge=raging?3.f:4.6f;
            cue(w,"dash.wav");
        }
        if(j.windup){
            if(pulse)trail(m,j.target,raging?3.5f:2.85f,0xff483a,42);
            decay(j.windup,dt);
            if(!j.windup){
                j.blast=.46f;particles(m,j.target,0xff7534,58);cue(w,"shatter.wav");f.shake=1.12f;
                if(dist(hero.pos,j.target)<(raging?3.5f:2.85f))harm(w,dyn,player,hero,raging?48:35,unit(hero.pos-o.pos));
            }
        }
    }
    return !player.hp;
}
