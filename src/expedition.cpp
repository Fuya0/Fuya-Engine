#include "expedition.hpp"
#include "fuya/gltf.hpp"
#include "space_game.hpp"
#include <chrono>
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
#include "choreography.inl"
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
    dyn.enable(a.id,false);animate(w,obj,a,Motion3D::Death,0);
    particles(w.space,obj.pos,0xffbc63,23);
    if(a.id!=w.expedition.player){
        ++w.expedition.kills;cue(w,"shatter.wav");
    }
}
void harm(World& w,Dynamics& dyn,Actor& a,Object3D& obj,int power,V3 push){
    if(a.hp<=0||a.invulnerable>0||power<=0)return;
    bool player=a.id==w.expedition.player;
    if(player&&w.journal.shield>0)return;
    if(player&&(w.journal.equipped&2))power=std::max(1,power*65/100);
    if(!player){a.recentHit=.32f;a.think=0;}
    a.hp=std::max(0,a.hp-power);a.hit=.18f;
    // A committed counterattack cannot be staggered at the last moment.
    // Early strikes still interrupt, and a lethal hit always stops the swing.
    const bool committed=!player&&!obj.brain.empty()&&a.swing>.20f&&a.swing<.41f;
    a.invulnerable=player?.62f:.13f;
    if(!committed){a.stun=player?.15f:.23f;a.swing=0;obj.swing=0;}
    w.expedition.shake=player?1.1f:.62f;
    w.expedition.freeze=player?.038f:.048f;
    if(!player)w.expedition.hitMarker=.2f;
    cue(w,player?"hurt.wav":"impact.wav");
    particles(w.space,obj.pos,player?0xff6558:0xffcf52,14);
    if(!a.hp)down(w,dyn,a,obj);
    else if(!committed)dyn.impulse(a.id,push*(obj.mass*(player?3.2f:4.5f)));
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
#include "quest.inl"
void strike(World& w,Dynamics& dyn,Actor& a,Object3D& obj){
    auto& f=w.expedition;
    bool player=a.id==f.player;
    for(auto& target:f.actors){
        if(target.hp<=0||(target.id==f.player)==player)continue;
        auto& victim=*w.space.find(target.id);
        auto delta=victim.pos-obj.pos;
        if(std::abs(delta.y)>1.8f||sq(delta)>obj.reach*obj.reach||dot(a.facing,unit(delta))<(player?-.08f:.25f))continue;
        if(dyn.clear(obj.pos,victim.pos)){
            int power=(obj.damage+(player&&(w.journal.equipped&1)?16:0))*(player&&a.chain==3?2:1);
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
            cue(w,"slash.wav");
        }
        if(!a.swing)turn(a,move,dt);
    }
    V3 wish=move*(m.speed*(p.sprint?1.48f:p.walk&&hero.matching.enabled?hero.matching.walkSpeed:1.f));
    if(a.swing)wish=wish*.28f+a.facing*(a.swing<.18f?1.9f:0);
    if(a.dash)wish=a.direction*14;
    if(a.stun)wish={};
    if(m.frontier.enabled&&!m.terrain.endless){
        float limit=m.terrain.span*.5f-1.5f;
        auto confine=[&](float pos,float& speed){
            if(std::abs(pos)>limit&&pos*speed>=0)speed=pos>0?-3.f:3.f;
        };
        confine(hero.pos.x,wish.x);confine(hero.pos.z,wish.z);
    }
    dyn.drive(a.id,wish,jump);
}
// Ordered selector. An entry is a sequence (condition, task). Sensing runs
// at a lower frequency than steering and damage, with staggered replanning.
void decide(World& w,Dynamics& dyn,Actor& a,Object3D& o,const Object3D& hero,float dt){
    using C=Condition3D;using T=Task3D;
    decay(a.think,dt);decay(a.lost,dt);decay(a.recentHit,dt);decay(a.turnDelay,dt);
    float range=dist(o.pos,hero.pos);
    V3 direction=unit(hero.pos-o.pos);
    auto& terrain=w.space.terrain;
    if(!a.think){
        a.think=.09f+(o.id%4)*.007f;
        bool close=range<std::min(5.f,o.awareness);
        bool view=dot(a.facing,direction)>=std::cos(.5f*o.vision*rad);
        bool clear=range<std::max(o.awareness,o.reach)&&dyn.clear(o.pos,hero.pos);
        a.sees=clear&&(view||close||a.recentHit>0);
        if(a.sees||a.recentHit>0){
            a.lost=o.memory;a.evidence=hero.pos;
            // A shout passes an observed location. It does not grant sight through walls.
            if(!a.awake)for(auto& other:w.expedition.actors){
                if(!other.hp||other.id==a.id||other.id==w.expedition.player||other.sees)continue;
                auto& peer=*w.space.find(other.id);
                if(peer.brain.empty()||dist(o.pos,peer.pos)>std::min(15.f,o.awareness))continue;
                other.lost=std::max(other.lost,peer.memory*.8f);other.evidence=a.evidence;
            }
        }
        a.awake=a.sees||a.lost>0;
        auto matches=[&](C test){
            switch(test){
                case C::InReach:return a.sees&&range<o.reach*.93f&&std::abs(hero.pos.y-o.pos.y)<1.6f;
                case C::Sees:return a.sees;
                case C::Alerted:return a.awake;
                case C::Wounded:return a.awake&&a.hp*3<a.maxHp;
                case C::Lost:return a.lost>0&&!a.sees;
                case C::FarHome:return dist(a.home,o.pos)>std::max(o.patrol+2,3.f);
                case C::Close:return a.sees&&range<std::max(4.f,o.reach*2);
                default:return true;
            }
        };
        int chosen=-1;
        for(int i=0;i<int(o.brain.size());++i)if(matches(o.brain[i].when)){chosen=i;break;}
        T next=chosen<0?T::Guard:o.brain[chosen].task;
        if(a.task!=next){
            a.repath=0;a.nextCorner=0;a.route.clear();a.turnDelay=0;
        }
        a.branch=chosen;a.task=next;
    }
    if(a.stun||a.swing){dyn.drive(o.id,{});return;}
    auto reach=o.reach*.93f;
    if(a.task==T::Guard||a.task==T::Attack){
        if(a.sees)turn(a,direction,dt);
        if(a.task==T::Attack&&a.sees&&!a.cooldown&&range<=o.reach&&dyn.clear(o.pos,hero.pos)){
            turn(a,direction,dt,true);a.swing=.001f;a.struck=false;a.cooldown=1.66f;
        }
        dyn.drive(o.id,{});return;
    }
    V3 goal=a.evidence;
    float speed=o.pace;
    switch(a.task){
        case T::Patrol:{
            float angle=(o.id*127+a.waypoint*121)*rad;
            goal=a.home+V3{std::sin(angle)*o.patrol,0,std::cos(angle)*o.patrol};
            speed*=.46f;
            if(dist(goal,o.pos)<.6f||(!a.turnDelay&&!a.route.empty()&&a.nextCorner>=int(a.route.size()))){
                a.waypoint=(a.waypoint+1)%3;a.turnDelay=1.15f;a.repath=0;
            }
            break;
        }
        case T::Retreat:goal=o.pos-direction*4;break;
        case T::Return:goal=a.home;break;
        case T::Flank:
            if(a.sees&&range>reach*1.7f){
                float side=o.id%2?1.f:-1.f;
                goal=hero.pos+V3{-direction.z,0,direction.x}*(side*std::min(4.f,range*.44f));
            }
            break;
        case T::Investigate:
            if(!a.sees&&dist(o.pos,goal)<.65f){a.lost=0;a.think=0;}
            break;
        default:break;
    }
    if(terrain.valid())goal.y=terrain.height(goal.x,goal.z)+o.size.y*.5f;
    a.patrolGoal=goal;
    if(!a.repath){
        a.repath=(a.awake?.37f:1.5f)+.03f*(o.id%7);
        a.route=dyn.path(o.pos,goal,o.size.x*.51f);a.nextCorner=0;
        ++w.expedition.paths;
        if(a.route.empty()&&a.task==T::Patrol)++a.waypoint;
    }
    while(a.nextCorner<int(a.route.size())&&dist(o.pos,a.route[a.nextCorner])<.38f)++a.nextCorner;
    V3 move{};
    if(a.nextCorner<int(a.route.size()))move=unit(a.route[a.nextCorner]-o.pos);
    else if(dist(o.pos,goal)>.35f&&dist(o.pos,goal)<2.5f&&dyn.clear(o.pos,goal))move=unit(goal-o.pos);
    if(a.task==T::Patrol&&a.turnDelay)move={};
    // Retain NavMesh corners when sight clears a low wall. Only boxes can
    // move after baking, so steer around a live crate along the path.
    if(sq(move)>.01f)for(auto& box:w.space.objects)if(box.visible&&box.role==R::Crate){
        auto d=box.pos-o.pos;
        if(std::abs(d.y)>box.size.y*.5f+o.size.y*.47f)continue;
        float radius=std::max(box.size.x,box.size.z)*.61f+o.size.x*.5f;
        float ahead=dot(d,move);
        V3 side{move.z,0,-move.x};
        float across=dot(d,side);
        if(ahead>.05f&&ahead<radius+.85f&&std::abs(across)<radius){
            move=unit(move*.45f+side*(across>0?-1.f:1.f));
            break;
        }
    }
    if(a.awake&&sq(move)>.01f){
        for(auto& peer:w.expedition.actors){
            if(peer.id==o.id||peer.id==w.expedition.player||!peer.hp)continue;
            auto delta=o.pos-w.space.find(peer.id)->pos;
            if(sq(delta)<1.9f)move=move+unit(delta)*.48f;
        }
        move=unit(move);
    }
    turn(a,move,dt);dyn.drive(o.id,move*speed);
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
            if(!a.cooldown){a.swing=.001f;a.struck=false;a.cooldown=1.72f;}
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
    if(s.story.entry||s.story.boss){
        progress(w,s,hero,p);
        if(f.checkpoint!=w.journal.lastCamp){w.journal.lastCamp=f.checkpoint;w.journal.saving=true;}
    }
    bool ready=!w.journal.node&&w.score>=s.goal&&(!m.clearEnemies||f.kills>=f.enemies);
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

// Shift every spatial reference in one fixed update. Body transforms move
// before the next collision query; directional and velocity vectors do not.
static void recenter(World& w,Dynamics* dynamics,V3 shift){
    if(!shift.x&&!shift.z)return;
    auto& m=w.space;
    m.terrain.offsetX+=shift.x;m.terrain.offsetZ+=shift.z;
    if(m.shifts<0xfffffffeu)++m.shifts;
    for(auto& o:m.objects)o.pos=o.pos-shift;
    for(auto& s:m.sparks)s.pos=s.pos-shift;
    for(auto& a:w.expedition.actors){
        a.home=a.home-shift;a.evidence=a.evidence-shift;a.patrolGoal=a.patrolGoal-shift;
        for(auto& p:a.route)p=p-shift;
    }
    m.camera.target=m.camera.target-shift;
    for(auto& mark:m.marks)mark.camera.target=mark.camera.target-shift;
    m.pages.reset();m.scenery.reset();
    // A hot-reloaded journal already belongs to the saved origin. Only a
    // live shift moves the pending strike and the physics scene together.
    if(dynamics){
        w.journal.target=w.journal.target-shift;
        dynamics->shiftOrigin(shift);
    }
}
static V3 originStep(const Space& m,V3 p){
    return {float(m.coordinates.movement(p.x)),0,float(m.coordinates.movement(p.z))};
}

bool prepareExpedition(World& w,const Scene& scene,Dynamics& dyn,const World* previous,std::string& error){
    auto& m=w.space;auto& f=w.expedition;
    if(m.frontier.enabled)
        std::erase_if(m.objects,[](const Object3D& o){return o.streamed&&o.role==R::Decor;});
    f.heading=m.camera.yaw;f.pitch=m.camera.pitch;
    w.journal.node=scene.story.entry;
    if(previous){
        w.journal=previous->journal;
        if(w.journal.node&&!scene.story.find(w.journal.node))w.journal.node=scene.story.entry;
    }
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
        auto& oldField=previous->space.terrain;
        recenter(w,nullptr,{float(oldField.offsetX),0,float(oldField.offsetZ)});
        m.shifts=previous->space.shifts;
        m.sparks=previous->space.sparks;
        auto& old=previous->expedition;
        f.kills=old.kills;f.shards=old.shards;f.heading=old.heading;f.pitch=old.pitch;f.checkpoint=old.checkpoint;
        for(auto& actor:f.actors)for(auto& ref:old.actors)if(actor.id==ref.id){
            actor=ref;if(auto* o=previous->space.find(ref.id))*m.find(actor.id)=*o;break;
        }
        for(auto& o:m.objects)if(o.role==R::Crate||o.role==R::Heal||o.role==R::Pickup)if(auto* live=previous->space.find(o.id))o=*live;
    }
    if(m.coordinates.enabled)recenter(w,nullptr,originStep(m,m.find(f.player)->pos));
    if(!dyn.build(m,error))return false;
    for(auto& actor:f.actors)if(!actor.hp)dyn.enable(actor.id,false);
    m.unlocked=!w.journal.node&&w.score>=scene.goal&&(!m.clearEnemies||f.kills==f.enemies);
    w.lives=f.actors.front().hp;
    camera(w,scene,dyn,*m.find(f.player),0);return true;
}
void advanceExpedition(World& w,const Scene& scene,Dynamics& dyn,const Pad& p,float dt,RuntimeProfile& cost){
    auto& f=w.expedition;auto& m=w.space;
    w.atlas=m.frontier.enabled&&p.atlas;
    if(w.atlas){
        bool cycle=p.leftCam!=p.rightCam;
        if(cycle&&!f.markerHeld){
            std::vector<int> sites{0};
            for(auto& o:m.objects)if(o.visible&&(o.role==Role3D::Pickup||o.role==Role3D::Exit||
                o.id==scene.story.boss||(o.role==Role3D::Beacon&&o.name.find("篝火")==std::string::npos)))sites.push_back(o.id);
            auto it=std::find(sites.begin(),sites.end(),f.destination);
            size_t current=it==sites.end()?0:size_t(it-sites.begin());
            f.destination=sites[(current+(p.rightCam?1:sites.size()-1))%sites.size()];
        }
        f.markerHeld=cycle;
        return;
    }
    f.markerHeld=false;
    if(f.destination){
        auto* site=m.find(f.destination);
        if(!site||!site->visible||(f.player&&dist(site->pos,m.find(f.player)->pos)<3))f.destination=0;
    }
    for(auto& spark:m.sparks){spark.life-=dt;spark.pos=spark.pos+spark.velocity*dt;spark.velocity.y-=13*dt;}
    std::erase_if(m.sparks,[](auto& s){return s.life<=0;});
    decay(f.shake,dt*4);decay(f.hitMarker,dt);decay(w.messageClock,dt);
    if(w.finishClock>0){
        decay(w.finishClock,dt);
        if(!w.finishClock)w.phase=w.success?Phase::Won:Phase::Lost;
        if(!f.actors.empty()&&!f.actors.front().hp)animate(w,*m.find(f.player),f.actors.front(),Motion3D::Death,dt);
        return;
    }
    auto advancePhysics=[&]{
        const auto begin=std::chrono::steady_clock::now();
        dyn.step(m,dt);
        cost.rpMs+=std::chrono::duration<float,std::milli>(std::chrono::steady_clock::now()-begin).count();
        ++cost.rpSteps;
    };
    if(!f.player){advancePhysics();return;}
    if(f.freeze>0){decay(f.freeze,dt);return;}
    auto& hero=*m.find(f.player);auto& user=f.actors.front();
    if((scene.story.entry||scene.story.boss||w.journal.gear)&&adventureInput(w,scene,dyn,hero,p,dt)){
        if(!user.hp){w.lives=0;w.success=false;w.finishClock=1.04f;w.totalScore-=w.score;w.score=0;}
        return;
    }
    for(auto& a:f.actors){
        auto& o=*m.find(a.id);
        if(a.hp<=0){
            a.death+=dt;animate(w,o,a,Motion3D::Death,dt);
            if(a.death>=.86f)o.visible=false;
            continue;
        }
        decay(a.hit,dt);decay(a.stun,dt);decay(a.cooldown,dt);decay(a.invulnerable,dt);
        decay(a.dashDelay,dt);decay(a.dash,dt);decay(a.repath,dt);
        bool player=a.id==f.player;
        // Suspend expensive perception and path planning outside the simulation bubble.
        if(!player&&m.frontier.enabled&&sq(o.pos-hero.pos)>std::pow(std::max(64.f,o.awareness+8.f),2.f)){
            if(a.awake||a.swing){a.awake=false;a.swing=0;o.swing=0;a.route.clear();a.think=0;a.lost=0;}
            dyn.drive(o.id,{});
            continue;
        }
        if(player)playerStep(w,scene,dyn,a,o,p,dt);
        else if(!o.brain.empty())decide(w,dyn,a,o,hero,dt);
        else enemyStep(w,dyn,a,o,hero,dt);
        if(a.swing){
            float duration=player?(a.chain==3?.59f:.46f):a.id==scene.story.boss&&a.hp*2<=a.maxHp?.77f:1.06f;
            a.swing+=dt/duration;
            if(!a.struck&&a.swing>=.4f){a.struck=true;strike(w,dyn,a,o);}
            if(a.swing>=1)a.swing=0;
        }
        o.flash=std::clamp(a.hit*6,0.f,1.f);o.swing=a.swing;o.rotation.y=a.yaw;
        const auto v=dyn.velocity(o.id);
        a.matcher.vx=v.x;a.matcher.vz=v.z;
        if(a.stun)animate(w,o,a,Motion3D::Hit,dt);
        else if(a.swing)animate(w,o,a,Motion3D::Attack,dt);
        else if(a.dash)animate(w,o,a,Motion3D::Dash,dt,2.f);
        else if(player&&!dyn.grounded(o.id)&&std::abs(v.y)>1.5f)animate(w,o,a,Motion3D::Jump,dt,.65f);
        else if(sq(v)>.16f){
            const bool sprint=player&&p.sprint;
            animate(w,o,a,sprint?Motion3D::Sprint:Motion3D::Run,dt,sprint?1.38f:1.f);
        }else animate(w,o,a,Motion3D::Idle,dt);
    }
    advancePhysics();
    if(m.coordinates.enabled)recenter(w,&dyn,originStep(m,hero.pos));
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
