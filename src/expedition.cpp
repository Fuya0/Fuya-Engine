#include "expedition.hpp"
#include "space_game.hpp"
#include <cmath>

namespace fuya::studio {
namespace {
using R=Role3D;
constexpr float rad=.01745329252f;
float sq(V3 a){return a.x*a.x+a.z*a.z;}
float dist(V3 a,V3 b){return std::sqrt(sq(a-b));}
V3 unit(V3 d){float k=std::sqrt(sq(d));return k>.0001f?V3{d.x/k,0,d.z/k}:V3{};}
V3 forward(float yaw){return {std::sin(yaw*rad),0,std::cos(yaw*rad)};}
float dot(V3 a,V3 b){return a.x*b.x+a.z*b.z;}
void decay(float& t,float dt){t=std::max(0.f,t-dt);}
void cue(World& w,const char* file){if(w.sounds.size()<24)w.sounds.emplace_back(file);}
void note(World& w,std::string s,float seconds=2.f){w.hint=std::move(s);w.messageClock=seconds;}
void particles(Space& m,V3 pos,unsigned tint,int n){
    for(int i=0;i<n&&m.sparks.size()<240;++i){
        float a=2.4f*i, k=1+(i%9)*.53f;
        m.sparks.push_back({pos,{k*std::cos(a),1.6f+i%6,k*std::sin(a)},.22f+(i%7)*.048f,.036f+.014f*(i%4),tint});
    }
}
void turn(Actor& a,V3 direction,float dt,bool snap=false){
    if(sq(direction)<.001f)return;
    float goal=std::atan2(direction.x,direction.z)/rad;
    float delta=std::remainder(goal-a.yaw,360.f);
    a.yaw=std::remainder(a.yaw+(snap?delta:std::clamp(delta,-920*dt,920*dt)),360.f);
    a.facing=forward(a.yaw);
}
void anim(Object3D& o,const char* clip,float dt,float rate=1){
    if(o.clip!=clip){o.clip=clip;o.animTime=0;}
    else o.animTime=std::max(0.f,o.animTime)+dt*rate;
}
void camera(World& w,const Scene& scene,Dynamics& dyn,const Object3D& hero,float dt){
    auto& m=w.space;auto& f=w.expedition;auto& c=m.camera;
    if(!c.follow)return;
    // World-space focus offset and a collision-constrained spring arm.
    c.yaw=f.heading;c.pitch=f.pitch;
    V3 aim=hero.pos+scene.space.camera.target;
    if(dt==0)c.target=aim;
    else c.target=c.target+(aim-c.target)*(1-std::exp(-dt*21));
    auto desired=c.target-viewForward(c)*scene.space.camera.distance;
    V3 delta=dyn.camera(c.target,desired,.22f)-c.target;
    float limit=std::max(.28f,std::sqrt(sq(delta)+delta.y*delta.y));
    if(dt==0||limit<f.cameraArm)f.cameraArm=limit;
    else f.cameraArm+=(limit-f.cameraArm)*(1-std::exp(-dt*7));
    c.distance=f.cameraArm;
    c.pitch+=.65f*f.shake*std::sin(w.time*157);
    c.yaw+=.82f*f.shake*std::sin(w.time*129);
    c.fov=scene.space.camera.fov+f.shake*1.45f;
}
void down(World& w,Dynamics& dyn,Actor& a,Object3D& obj){
    a.hp=0;a.death=.001f;a.swing=0;obj.swing=0;
    dyn.enable(a.id,false);anim(obj,"death",0);
    particles(w.space,obj.pos,0xffbc63,23);
    if(a.id!=w.expedition.player){
        ++w.expedition.kills;cue(w,"shatter.wav");
    }
}
void harm(World& w,Dynamics& dyn,Actor& a,Object3D& obj,int power,V3 push){
    if(a.hp<=0||a.invulnerable>0||power<=0)return;
    bool player=a.id==w.expedition.player;
    a.hp=std::max(0,a.hp-power);a.hit=.18f;
    a.invulnerable=player?.62f:.13f;a.stun=player?.15f:.23f;
    a.swing=0;obj.swing=0;
    w.expedition.shake=player?1.1f:.62f;
    w.expedition.freeze=player?.038f:.048f;
    if(!player)w.expedition.hitMarker=.2f;
    cue(w,player?"hurt.wav":"impact.wav");
    particles(w.space,obj.pos,player?0xff6558:0xffcf52,14);
    if(!a.hp)down(w,dyn,a,obj);
    else dyn.impulse(a.id,push*(obj.mass*(player?3.2f:4.5f)));
}
Actor* nearest(World& w,Dynamics& dyn,const Object3D& hero,float radius){
    Actor* victim=nullptr;float best=radius;
    for(auto& other:w.expedition.actors){
        if(other.id==hero.id||other.hp<=0)continue;
        auto& foe=*w.space.find(other.id);
        float range=dist(hero.pos,foe.pos);
        if(range<best&&std::abs(foe.pos.y-hero.pos.y)<2&&dyn.clear(hero.pos,foe.pos)){
            best=range;victim=&other;
        }
    }
    return victim;
}
void strike(World& w,Dynamics& dyn,Actor& a,Object3D& obj){
    auto& f=w.expedition;
    bool player=a.id==f.player;
    for(auto& target:f.actors){
        if(target.hp<=0||(target.id==f.player)==player)continue;
        auto& victim=*w.space.find(target.id);
        auto delta=victim.pos-obj.pos;
        if(std::abs(delta.y)>1.8f||sq(delta)>obj.reach*obj.reach||dot(a.facing,unit(delta))<(player?-.08f:.25f))continue;
        if(dyn.clear(obj.pos,victim.pos)){
            int power=player&&a.chain==3?obj.damage*2:obj.damage;
            harm(w,dyn,target,victim,power,unit(delta));
        }
    }
    if(player)for(auto& box:w.space.objects)if(box.visible&&box.role==R::Crate){
        auto delta=box.pos-obj.pos;
        if(std::abs(delta.y)<2&&sq(delta)<9&&dot(a.facing,unit(delta))>.25f&&dyn.clear(obj.pos,box.pos,box.id)){
            dyn.impulse(box.id,(unit(delta)*6+V3{0,3,0})*box.mass);
            particles(w.space,box.pos,0xf9be6b,10);
        }
    }
}
void playerStep(World& w,const Scene& scene,Dynamics& dyn,Actor& a,Object3D& hero,const Pad& p,float dt){
    auto& f=w.expedition;auto& m=w.space;
    if(m.camera.follow){
        f.heading=std::remainder(f.heading+(float(p.rightCam)-float(p.leftCam))*dt*124+p.lookX,360.f);
        f.pitch=std::clamp(f.pitch+p.lookY,-6.f,66.f);
    }else{
        f.heading=m.camera.yaw;f.pitch=m.camera.pitch;
    }
    auto front=forward(f.heading);
    auto move=unit(front*(float(p.up)-float(p.down))+V3{front.z,0,-front.x}*(float(p.right)-float(p.left)));
    if(p.action&&!w.jumpHeld)w.jumpQueue=.14f;
    w.jumpHeld=p.action;decay(w.jumpQueue,dt);
    bool grounded=dyn.grounded(a.id);
    w.ground=int(grounded);
    float jump=0;
    if(!a.stun&&p.dodge&&!f.dodgeHeld&&!a.dashDelay){
        a.dash=.195f;a.dashDelay=.88f;a.invulnerable=.32f;a.swing=0;
        a.direction=sq(move)>.01f?move:a.facing;
        turn(a,a.direction,dt,true);particles(m,hero.pos-V3{0,.65f,0},0x6ee6ff,16);
        cue(w,"dash.wav");
    }
    f.dodgeHeld=p.dodge;
    if(p.attack||p.click)f.attackQueue=.16f;
    else decay(f.attackQueue,dt);
    decay(f.comboWindow,dt);
    if(!a.stun&&!a.dash){
        if(w.jumpQueue&&grounded){
            w.velocity.y=m.jump;fireGraph(w,scene,GraphEvent::Jump);jump=w.velocity.y;
            w.coyote=w.jumpQueue=0;cue(w,"jump.wav");
        }
        if(f.attackQueue&&!a.cooldown&&!a.swing){
            f.attackQueue=0;
            a.chain=f.comboWindow?a.chain%3+1:1;f.comboWindow=1.02f;
            if(auto* hit=nearest(w,dyn,hero,hero.reach+.86f))turn(a,m.find(hit->id)->pos-hero.pos,dt,true);
            else if(sq(move)>.01f)turn(a,move,dt,true);
            a.struck=false;a.swing=.001f;a.cooldown=a.chain==3?.72f:.48f;
            hero.animTime=0;cue(w,"slash.wav");
        }
        if(!a.swing)turn(a,move,dt);
    }
    V3 wish=move*(m.speed*(p.sprint?1.48f:1.f));
    if(a.swing)wish=wish*.28f+a.facing*(a.swing<.18f?1.9f:0);
    if(a.dash)wish=a.direction*14;
    if(a.stun)wish={};
    dyn.drive(a.id,wish,jump);
}
void enemyStep(World& w,Dynamics& dyn,Actor& a,Object3D& enemy,const Object3D& hero,float dt){
    auto delta=hero.pos-enemy.pos;
    float range=dist(hero.pos,enemy.pos);
    V3 wish{};
    if(range<enemy.awareness)a.awake=true;
    if(a.awake&&range>enemy.awareness*1.9f+1)a.awake=false;
    if(a.awake&&!a.stun&&!a.swing){
        const bool sight=dyn.clear(enemy.pos,hero.pos);
        if(range<=enemy.reach*.88f&&sight&&std::abs(delta.y)<1.6f){
            turn(a,delta,dt,true);
            if(!a.cooldown){a.swing=.001f;a.struck=false;a.cooldown=1.72f;enemy.animTime=0;}
        }else{
            if(!a.repath){
                a.repath=.32f+(a.id%5)*.033f;
                a.route=dyn.path(enemy.pos,hero.pos,enemy.size.x*.51f);a.nextCorner=0;
                ++w.expedition.paths;
            }
            while(a.nextCorner<int(a.route.size())&&dist(enemy.pos,a.route[a.nextCorner])<.36f)++a.nextCorner;
            if(a.nextCorner<int(a.route.size())){
                auto dir=a.route[a.nextCorner]-enemy.pos;
                wish=unit(dir)*enemy.pace;turn(a,wish,dt);
            }else if(!a.route.empty())a.repath=0;
        }
    }
    dyn.drive(a.id,wish);
}
void collect(World& w,const Scene& s,const Object3D& hero,const Pad& p){
    auto& m=w.space;auto& f=w.expedition;auto& a=f.actors.front();
    int gate=0;
    for(auto& o:m.objects){
        if(!o.visible||o.id==hero.id)continue;
        auto delta=o.pos-hero.pos;
        if(std::abs(delta.y)>2.2f)continue;
        float range=dist(hero.pos,o.pos);
        if(o.role==R::Pickup&&range<1.32f){
            o.visible=false;++w.gems;++f.shards;
            if(!fireGraph(w,s,GraphEvent::Pickup)){++w.score;++w.totalScore;cue(w,"crystal.wav");}
            particles(m,o.pos,0xffca50,27);
        }else if(o.role==R::Heal&&range<1.34f&&a.hp<a.maxHp){
            o.visible=false;a.hp=std::min(a.maxHp,a.hp+35);particles(m,o.pos,0x70ffbc,24);
            note(w,"拾取药草    +35 HP");cue(w,"crystal.wav");
        }else if(o.role==R::Beacon&&range<2.3f){
            if(f.checkpoint!=o.id&&!w.messageClock)note(w,"按 F 在篝火旁恢复生命",.24f);
            if(p.interact&&!f.interactHeld&&f.checkpoint!=o.id){
                f.checkpoint=o.id;a.hp=a.maxHp;note(w,"篝火已点亮    生命恢复");cue(w,"portal.wav");
                particles(m,o.pos,0x71e6f5,32);
            }
        }else if(o.role==R::Exit&&range<1.62f)gate=o.id;
        else if(o.role==R::Hazard&&std::abs(delta.x)<o.size.x*.5f+.33f&&std::abs(delta.z)<o.size.z*.5f+.33f&&
                std::abs(delta.y)<o.size.y*.5f+.84f&&!a.invulnerable){
            a.hp=std::max(0,a.hp-25);a.hit=.18f;a.invulnerable=.85f;cue(w,"hurt.wav");
        }
    }
    f.interactHeld=p.interact;
    bool ready=w.score>=s.goal&&(!m.clearEnemies||f.kills>=f.enemies);
    const bool justUnlocked=ready&&!m.unlocked;
    if(justUnlocked)note(w,"封印解除    前往星门",2.4f);
    m.unlocked=ready;
    if(gate&&(gate!=w.lastGate||justUnlocked)){
        if(!ready)note(w,"封印尚未解除，检查符石与守卫");
        else if(!fireGraph(w,s,GraphEvent::Portal)){
            w.finishClock=.75f;w.success=true;cue(w,"portal.wav");
        }
    }
    w.lastGate=gate;
}
}

bool prepareExpedition(World& w,const Scene& scene,Dynamics& dyn,const World* previous,std::string& error){
    auto& m=w.space;auto& f=w.expedition;
    f.heading=m.camera.yaw;f.pitch=m.camera.pitch;
    int pilots=0;
    for(auto& o:m.objects)if(o.visible){
        if(o.role==R::Crate)++f.rigids;
        if(o.role!=R::Enemy&&o.role!=R::Player)continue;
        Actor a;a.id=o.id;a.hp=a.maxHp=o.health;a.home=o.pos;a.yaw=o.rotation.y;a.facing=forward(a.yaw);
        if(o.role==R::Player){f.player=o.id;f.actors.insert(f.actors.begin(),a);++pilots;}
        else{++f.enemies;f.actors.push_back(a);}
        o.animTime=0;
    }
    if(pilots>1||f.enemies>64){error="冒险场景至多 1 个玩家和 64 个敌人";return false;}
    if(!f.player)return dyn.build(m,error);
    if(previous&&previous->expedition.player==f.player){
        auto& old=previous->expedition;
        f.kills=old.kills;f.shards=old.shards;f.heading=old.heading;f.pitch=old.pitch;f.checkpoint=old.checkpoint;
        for(auto& actor:f.actors)for(auto& ref:old.actors)if(actor.id==ref.id){
            actor=ref;if(auto* o=previous->space.find(ref.id))*m.find(actor.id)=*o;break;
        }
        for(auto& o:m.objects)if(o.role==R::Crate||o.role==R::Heal)if(auto* live=previous->space.find(o.id))o=*live;
    }
    if(!dyn.build(m,error))return false;
    for(auto& actor:f.actors)if(!actor.hp)dyn.enable(actor.id,false);
    m.unlocked=w.score>=scene.goal&&(!m.clearEnemies||f.kills==f.enemies);
    w.lives=f.actors.front().hp;
    camera(w,scene,dyn,*m.find(f.player),0);return true;
}
void advanceExpedition(World& w,const Scene& scene,Dynamics& dyn,const Pad& p,float dt){
    auto& f=w.expedition;auto& m=w.space;
    for(auto& spark:m.sparks){spark.life-=dt;spark.pos=spark.pos+spark.velocity*dt;spark.velocity.y-=13*dt;}
    std::erase_if(m.sparks,[](auto& s){return s.life<=0;});
    decay(f.shake,dt*4);decay(f.hitMarker,dt);decay(w.messageClock,dt);
    if(w.finishClock>0){
        decay(w.finishClock,dt);
        if(!w.finishClock)w.phase=w.success?Phase::Won:Phase::Lost;
        if(!f.actors.empty()&&!f.actors.front().hp)anim(*m.find(f.player),"death",dt);
        return;
    }
    if(!f.player){dyn.step(m,dt);return;}
    if(f.freeze>0){decay(f.freeze,dt);return;}
    auto& hero=*m.find(f.player);auto& user=f.actors.front();
    for(auto& a:f.actors){
        auto& o=*m.find(a.id);
        if(a.hp<=0){
            a.death+=dt;anim(o,"death",dt);
            if(a.death>=.86f)o.visible=false;
            continue;
        }
        decay(a.hit,dt);decay(a.stun,dt);decay(a.cooldown,dt);decay(a.invulnerable,dt);
        decay(a.dashDelay,dt);decay(a.dash,dt);decay(a.repath,dt);
        bool player=a.id==f.player;
        if(player)playerStep(w,scene,dyn,a,o,p,dt);
        else enemyStep(w,dyn,a,o,hero,dt);
        if(a.swing){
            float duration=player?(a.chain==3?.59f:.46f):1.06f;
            a.swing+=dt/duration;
            if(!a.struck&&a.swing>=.4f){a.struck=true;strike(w,dyn,a,o);}
            if(a.swing>=1)a.swing=0;
        }
        o.flash=std::clamp(a.hit*6,0.f,1.f);o.swing=a.swing;o.rotation.y=a.yaw;
        if(a.stun)anim(o,"hit",dt);
        else if(a.swing){o.clip="attack";o.animTime=a.swing*.595f;}
        else if(sq(dyn.velocity(o.id))>.16f)anim(o,"run",dt,a.dash?2.f:player&&p.sprint?1.38f:1.f);
        else anim(o,"idle",dt);
    }
    dyn.step(m,dt);
    for(auto& a:f.actors)if(a.hp>0){
        auto& o=*m.find(a.id);
        if(o.pos.y<m.fall)down(w,dyn,a,o);
    }
    w.velocity=dyn.velocity(f.player);
    if(user.hp>0)collect(w,scene,hero,p);
    w.lives=user.hp;
    if(!user.hp){
        if(!user.death)down(w,dyn,user,hero);
        fireGraph(w,scene,GraphEvent::Danger);
        w.success=false;w.finishClock=1.04f;
        w.totalScore=std::max(0,w.totalScore-w.score);w.score=0;
    }
    if(hero.pos.y>m.fall+1)camera(w,scene,dyn,hero,dt);
}
}
