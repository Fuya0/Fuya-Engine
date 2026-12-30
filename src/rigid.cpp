#include "fuya/rigid.hpp"

#include <cmath>
#include <numbers>
#include <atomic>
#include <bit>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include <cfenv>
#if defined(_M_X64) || defined(__SSE2__)
#include <immintrin.h>
#endif
#include <stdexcept>
#include <set>

namespace fuya::studio::rigid {
namespace {
constexpr float pi=std::numbers::pi_v<float>, rad=pi/180;
constexpr float slop=.025f;
float dot(Vec2 a,Vec2 b) {return a.x*b.x+a.y*b.y;}
float cross(Vec2 a,Vec2 b) {return a.x*b.y-a.y*b.x;}
Vec2 perp(Vec2 p) {return {-p.y,p.x};}
Vec2 limited(Vec2 v,float maxLength) {
    const float d2=dot(v,v);
    return d2>maxLength*maxLength?v*(maxLength/std::sqrt(d2)):v;
}
float sign(float f){return f>=0?1.f:-1.f;}

struct Actor {
    std::size_t index{};
    Vec2 p{},initial{},u{},v{},velocity{},offset{},half{},aabb{};
    float omega{},turn{},angle{},radius{},invMass{},invI{},friction{},restitution{};
    float deltaAngle{}, gravity{};
    bool circle{},supported{};

    void axes(){
        u={std::cos(angle),std::sin(angle)};
        v=perp(u);
        aabb=circle?Vec2{radius,radius}:Vec2{std::abs(u.x)*half.x+std::abs(v.x)*half.y,
                                             std::abs(u.y)*half.x+std::abs(v.y)*half.y};
    }
    float extent(Vec2 dir) const {
        return std::abs(dot(u,dir))*half.x+std::abs(dot(v,dir))*half.y;
    }
    Vec2 at(Vec2 arm) const {return velocity+perp(arm)*omega;}
    void impulse(Vec2 j,Vec2 arm) {
        velocity+=j*invMass;
        omega+=cross(arm,j)*invI;
    }
    void correct(Vec2 j,Vec2 arm) {
        offset+=j*invMass;
        turn+=cross(arm,j)*invI;
    }
};

Actor actor(std::size_t i,const Entity& e,float time,float dt){
    Actor a;
    a.index=i;
    a.p={e.x,e.y};
    a.angle=std::remainder(e.angle,360.f)*rad;
    a.half={e.w*.5f,e.h*.5f};
    if(e.motion!=Motion::None) {
        auto cur=pose(e,time),prev=pose(e,time-dt);
        a.p={cur.x,cur.y};
        a.angle=std::remainder(cur.angle,360.f)*rad;
        a.half={cur.w*.5f,cur.h*.5f};
        if(e.rigid==Rigid::Static){
            a.velocity=limited((a.p-Vec2{prev.x,prev.y})/dt,5000);
            a.omega=std::clamp(std::remainder(cur.angle-prev.angle,360.f)*rad/dt,-100.f,100.f);
        }
    }
    a.half.x=std::max(a.half.x,.125f);a.half.y=std::max(a.half.y,.125f);
    a.radius=std::min(a.half.x,a.half.y);
    a.circle=e.shape==Shape::Ball;
    a.friction=std::clamp(e.friction,0.f,2.f);
    a.restitution=std::clamp(e.restitution,0.f,1.f);
    if(e.rigid==Rigid::Dynamic){
        a.invMass=1/std::clamp(e.mass,.05f,1000.f);
        a.invI=a.circle?2*a.invMass/(a.radius*a.radius):3*a.invMass/dot(a.half,a.half);
        a.velocity=limited({e.vx,e.vy},6000);
        a.omega=std::clamp(e.spin*rad,-120.f,120.f);
        a.gravity=e.gravity;
    }
    a.axes();
    return a;
}

// Contact normals always point from A toward B. Store one face pair, not
// four independent corner tests, so a resting rectangle can use both feet.
struct Point {
    Vec2 ra{},rb{};
    float massN{},massT{},normal{},tangent{},split{},target{},bias{};
};
struct Manifold {
    std::size_t a{},b{};
    Vec2 n{};
    Point points[2]{};
    float friction{},speed{};
    int count{};
    void point(const Actor& x,const Actor& y,Vec2 p,float penetration) {
        Point& c=points[count++];
        c.ra=p-x.p;c.rb=p-y.p;
        const auto mass=[&](Vec2 axis){
            const auto ka=cross(c.ra,axis),kb=cross(c.rb,axis);
            return 1/(x.invMass+y.invMass+x.invI*ka*ka+y.invI*kb*kb);
        };
        c.massN=mass(n);c.massT=mass(perp(n));
        const float incoming=-dot(y.at(c.rb)-x.at(c.ra),n);
        speed=std::max(speed,incoming);
        c.target=incoming>38?incoming*std::max(x.restitution,y.restitution):0;
        c.bias=.47f*std::max(0.f,penetration-slop);
        friction=std::sqrt(x.friction*y.friction);
    }
};

bool circles(const Actor& a,const Actor& b,Manifold& m){
    const auto delta=b.p-a.p;
    const float d2=dot(delta,delta),size=a.radius+b.radius;
    if(d2>size*size)return false;
    const float d=std::sqrt(d2);
    m.n=d>1e-6f?delta/d:Vec2{1,0};
    m.point(a,b,a.p+m.n*(a.radius-.5f*(size-d)),size-d);
    return true;
}
bool mixed(const Actor& a,const Actor& b,Manifold& m) {
    const auto& circle=a.circle?a:b;
    const auto& box=a.circle?b:a;
    const auto rel=circle.p-box.p;
    const float px=dot(rel,box.u),py=dot(rel,box.v);
    Vec2 q=box.p+box.u*std::clamp(px,-box.half.x,box.half.x)+
                   box.v*std::clamp(py,-box.half.y,box.half.y);
    const Vec2 delta=circle.p-q;
    const float d2=dot(delta,delta),dx=box.half.x-std::abs(px),dy=box.half.y-std::abs(py);
    Vec2 outward;
    float depth;
    if(dx>=0&&dy>=0) {
        // Inside the box the nearest point is the center itself. Pick the
        // shortest escape axis instead of dividing by a zero normal.
        outward=dx<dy?box.u*sign(px):box.v*sign(py);
        q=circle.p+outward*std::min(dx,dy);
        depth=circle.radius+std::min(dx,dy);
    } else {
        if(d2>circle.radius*circle.radius)return false;
        const float d=std::sqrt(d2);
        outward=d>1e-6f?delta/d:(dx<dy?box.u*sign(px):box.v*sign(py));
        depth=circle.radius-d;
    }
    m.n=a.circle?-outward:outward;
    m.point(a,b,q,depth);
    return true;
}
bool boxes(const Actor& a,const Actor& b,Manifold& m){
    const auto delta=b.p-a.p;
    float depth=1e30f;
    bool flip=false;
    for(int i=0;i<4;++i) {
        const Vec2 axis=i==0?a.u:i==1?a.v:i==2?b.u:b.v;
        const float center=dot(delta,axis);
        const float d=a.extent(axis)+b.extent(axis)-std::abs(center);
        if(d<0)return false;
        if(d<depth-.0001f){
            depth=d;m.n=axis*sign(center);flip=i>=2;
        }
    }

    // Clip the incident edge to the two side planes of the reference face.
    const auto& ref=flip?b:a;
    const auto& inc=flip?a:b;
    const Vec2 n=flip?-m.n:m.n, tangent=perp(n);
    const float width=ref.extent(tangent);
    const Vec2 face=ref.p+n*ref.extent(n);
    const bool useU=std::abs(dot(inc.u,n))>std::abs(dot(inc.v,n));
    const auto normal=useU?inc.u:inc.v;
    const Vec2 center=inc.p-normal*(sign(dot(normal,n))*(useU?inc.half.x:inc.half.y));
    const Vec2 span=useU?inc.v*inc.half.y:inc.u*inc.half.x;
    const float q=dot(tangent,center-face), change=dot(tangent,span);
    float t0=(-width-q)/change,t1=(width-q)/change;
    if(t0>t1)std::swap(t0,t1);
    t0=std::max(t0,-1.f);t1=std::min(t1,1.f);
    if(t0>t1)return false;
    for(float t:{t0,t1}){
        const Vec2 point=center+span*t;
        const float sep=dot(point-face,n);
        if(sep<=.001f)m.point(a,b,point-n*(.5f*sep),-sep);
        if((t1-t0)*std::abs(change)<.002f)break;
    }
    return m.count>0;
}

// Coupled normal solve for both feet. For two points, K maps changes
// in the pair's impulses to relative normal velocity. Solve K*x >= rhs
// with x >= 0 and complementarity by testing the possible active sets.
void solve(Actor& a,Actor& b,Manifold& m) {
    const Vec2 n=m.n,t=perp(n);
    auto& p=m.points[0];
    auto& q=m.points[1];
    const auto crossTerm=a.invMass+b.invMass+
        a.invI*cross(p.ra,n)*cross(q.ra,n)+b.invI*cross(p.rb,n)*cross(q.rb,n);
    const float det=1-p.massN*q.massN*crossTerm*crossTerm;
    const auto normal=[&](bool positional){
        const auto residual=[&](const Point& c){
            if(!positional)return c.target-dot(b.at(c.rb)-a.at(c.ra),n);
            return c.bias-dot(b.offset-a.offset,n)-cross(c.rb,n)*b.turn+cross(c.ra,n)*a.turn;
        };
        float& oldP=positional?p.split:p.normal;
        float& oldQ=positional?q.split:q.normal;
        const float u=oldP+residual(p)*p.massN+p.massN*crossTerm*oldQ;
        float amount=std::max(0.f,u),other=0;
        if(m.count==2 && det>.0001f){
            const float v=oldQ+residual(q)*q.massN+q.massN*crossTerm*oldP;
            amount=(u-p.massN*crossTerm*v)/det;
            other=(v-q.massN*crossTerm*u)/det;
            if(amount<0||other<0) {
                if(v-q.massN*crossTerm*std::max(u,0.f)<=0) {
                    amount=std::max(0.f,u);other=0;
                } else {
                    amount=0;other=std::max(0.f,v);
                }
            }
        }
        const auto j=n*(amount-oldP),k=n*(other-oldQ);
        oldP=amount;oldQ=other;
        if(positional){
            a.correct(-j,p.ra);b.correct(j,p.rb);
            a.correct(-k,q.ra);b.correct(k,q.rb);
        }else{
            a.impulse(-j,p.ra);b.impulse(j,p.rb);
            a.impulse(-k,q.ra);b.impulse(k,q.rb);
        }
    };
    normal(false);
    // Positional drift is corrected separately. A deep overlap must
    // not inject kinetic energy into a resting stack.
    normal(true);
    for(int i=0;i<m.count;++i){
        auto& c=m.points[i];
        const float vt=dot(b.at(c.rb)-a.at(c.ra),t);
        const float limit=m.friction*c.normal;
        const float tangent=std::clamp(c.tangent-vt*c.massT,-limit,limit);
        const auto jt=t*(tangent-c.tangent);
        c.tangent=tangent;
        a.impulse(-jt,c.ra);b.impulse(jt,c.rb);
    }
}
// The particle stream is scene-local and deterministic. Never use ambient
// randomness in the simulation or let emitters grow the pool without bound.
struct Fx {
    State& state;
    World& world;
    float random(){
        unsigned& x=state.seed;
        x^=x<<13;x^=x>>17;x^=x<<5;
        return float(x>>8)/16777216.f;
    }
    void spawn(Vec2 p,Vec2 v,float life,float size,unsigned color,int kind){
        if(world.particles.size()>=maxParticles)return;
        world.particles.push_back({p,v,life,life,size,color,kind});
    }
    void update(float dt){
        world.shake=std::max(0.f,world.shake-dt*3.6f);
        for(auto& particle:world.particles){
            particle.life-=dt;
            const int k=particle.kind;
            particle.pos+=particle.vel*dt;
            particle.vel*=1/(1+dt*(k==0?2.1f:k==1?4.f:k==2?1.6f:.65f));
            particle.vel.y+=(k==4?700.f:k==0?320.f:k==1?-95.f:k==2?-65.f:0.f)*dt;
        }
        std::erase_if(world.particles,[](auto& p){return p.life<=0;});
    }

    void burst(const Entity& e,Vec2 where,int count,bool explosion=false) {
        const float spread=std::clamp(e.spread,0.f,5000.f);
        const float length=std::clamp(e.lifetime,.05f,10.f);
        if(explosion) {
            world.shake=std::min(1.f,world.shake+.78f);
            spawn(where,{},.38f,e.radius,e.particleColor,3);
        }
        for(int j=0;j<std::min(count,512)&&world.particles.size()<maxParticles;++j){
            const float a=2*pi*random();
            const Vec2 d{std::cos(a),std::sin(a)};
            int kind=0;
            if(explosion) {
                const float roll=random();
                kind=roll<.42f?0:roll<.68f?1:roll<.83f?2:4;
            } else if(e.emitter==Emitter::Fire) kind=random()<.16f?0:1;
            else if(e.emitter==Emitter::Mist) kind=2;
            const Vec2 p=where+d*(random()*std::min({e.w,e.h,42.f})*.26f);
            const Vec2 v=d*(spread*(.21f+random()*.92f));
            const float span=length*(.39f+random()*.6f);
            auto tint=e.particleColor;
            if(kind==1)spawn(p,v*.77f-Vec2{0,.14f*spread},span*.84f,4+13*random(),tint,1);
            else if(kind==2)spawn(p,v*.32f-Vec2{0,.13f*spread},span*1.6f,9+15*random(),
                                  explosion?0x495262:tint,2);
            else if(kind==4)spawn(p,v*1.14f,span*1.2f,2+4*random(),tint,4);
            else spawn(p,v*1.55f,span*.83f,1+2*random(),tint,0);
        }
    }
    void sound(const Entity& e){
        if(!e.sound.empty()&&world.sounds.size()<32)world.sounds.push_back(e.sound);
    }
    void ignite(int id,float delay){
        auto& fuses=state.fuses;
        // A pending chain fuse owns the trigger. Its own blast-induced
        // movement must not replace its scheduled delay with a second hit.
        for(const auto& f:fuses)if(f.id==id)return;
        if(fuses.size()<maxBodies) fuses.push_back({id,delay});
    }
    void detonate(const Entity& source,Vec2 p,Result& result){
        burst(source,p,source.burst,true);
        sound(source);
        ++world.detonations;
        if(source.explosive)++result.points;
        for(auto& other:world.entities) {
            if(!other.visible||screenSpace(other)||other.id==source.id||
               (other.launcher&&!world.inFlight)||(!other.explosive&&other.rigid!=Rigid::Dynamic))continue;
            auto b=actor(0,other,world.time,1.f/120);
            const auto r=b.p-p;
            const float dist=length(r);
            const Vec2 dir=dist>.01f?r/dist:Vec2{0,-1};
            if(dist>=source.radius)continue;
            const float strength=source.blast*(1-dist/std::max(.01f,source.radius));
            // Use impulse at the closest surface point so boxes get torque
            // on off-axis hits. Circle normals always pass through the center.
            Vec2 arm{};
            if(!b.circle){
                arm=b.u*std::clamp(-dot(r,b.u),-b.half.x,b.half.x)+
                    b.v*std::clamp(-dot(r,b.v),-b.half.y,b.half.y);
            }
            if(other.rigid==Rigid::Dynamic) {
                b.impulse(dir*strength,arm);
                const Vec2 v=limited(b.velocity,6000);
                other.vx=v.x;other.vy=v.y;
                other.spin=std::clamp(b.omega/rad,-6800.f,6800.f);
            }
            if(other.explosive&&strength>=other.threshold)
                ignite(other.id,.074f+.065f*dist/source.radius);
        }
    }

    void resolve(float dt,Result& result){
        for(auto& fuse:state.fuses) fuse.delay-=dt;
        // Detonating a charge may append a new fuse. Only consume entries
        // already due this tick so a whole chain cannot resolve recursively.
        std::vector<int> due;
        std::erase_if(state.fuses,[&](auto& f){
            if(f.delay>0)return false;
            due.push_back(f.id);return true;
        });
        for(auto id:due) {
            for(auto& e:world.entities) if(e.id==id&&e.visible&&!screenSpace(e)){
                const auto sample=pose(e,world.time);
                e.visible=false;
                detonate(e,{sample.x,sample.y},result);
                break;
            }
        }
    }
};

void aim(Fx& fx,Entity& e,const Pad& pad,Vec2 cursor,const Scene& scene,bool click){
    auto& w=fx.world;
    auto& state=fx.state;
    if(w.inFlight || w.finishDelay>0 || w.cooldown>0 || (scene.ammo>0&&w.shots>=scene.ammo))return;
    if(click&&length(cursor-w.anchor)<=std::max(42.f,.5f*std::min(e.w,e.h)+18)) w.aiming=true;
    if(!w.aiming)return;
    const auto pull=limited(cursor-w.anchor,100);
    const auto p=w.anchor+pull;
    e.x=p.x;e.y=p.y;
    w.launchVelocity=-pull*std::clamp(e.launchPower,1.f,30.f);
    if(pad.click)return;
    w.aiming=false;
    if(length(pull)<5){
        e.x=w.anchor.x;e.y=w.anchor.y;
    }else{
        ++w.shots;
        w.inFlight=true;
        state.rest=state.flight=0;
        e.vx=w.launchVelocity.x;e.vy=w.launchVelocity.y;
        fx.sound(e);
    }
    w.launchVelocity={};
}

void finishShot(Fx& fx,Entity& e,float dt,bool recall,int width,int height){
    auto& w=fx.world;
    auto& st=fx.state;
    if(!w.inFlight)return;
    st.flight+=dt;
    const float speed=length({e.vx,e.vy});
    st.rest=speed<32?st.rest+dt:0;
    const auto margin=std::max(e.w,e.h);
    if(recall||st.flight>=4.5f||st.rest>.44f||e.x < -margin||e.x>width+margin||e.y>height+margin||!e.visible) {
        e.x=w.anchor.x;e.y=w.anchor.y;e.vx=e.vy=e.spin=e.angle=0;e.visible=true;
        w.inFlight=false;w.cooldown=.24f;
        st.flight=st.rest=0;
    }else if(speed>72) {
        const float size=std::clamp(std::min(e.w,e.h)*.18f,1.f,8.f);
        fx.spawn({e.x,e.y},{-.08f*e.vx,-.08f*e.vy},.22f,size,e.particleColor,5);
    }
}

void simulate(Fx& fx,const Scene& scene,float dt,Result& result) {
    auto& world=fx.world;
    auto& entities=world.entities;
    std::vector<Actor> actors;
    actors.reserve(std::min(maxBodies,entities.size()));
    float smallest=10000,fastest=0;
    for(std::size_t i=0;i<entities.size();++i) {
        auto& e=entities[i];
        if(!e.visible||e.rigid==Rigid::Off||screenSpace(e)||
           (e.id==fx.state.launcher&&!world.inFlight))continue;
        auto& a=actors.emplace_back(actor(i,e,world.time,dt));
        if(a.invMass>0)a.gravity=std::clamp(a.gravity+scene.acceleration,-10000.f,10000.f);
        a.initial=a.p;
        smallest=std::min(smallest,a.radius);
        fastest=std::max(fastest,length(a.velocity)+std::abs(a.omega)*length(a.half));
        if(actors.size()==maxBodies)break;
    }
    if(actors.empty())return;
    // Adapt to the smallest body in this tick. The hard cap is deliberate:
    // this is a discrete solver, not an unbounded continuous-time oracle.
    const float travel=fastest*dt/std::max(.25f,.74f*smallest);
    const int slices=std::clamp(int(std::ceil(std::min(travel,16.f))),1,16);
    const float h=dt/slices;
    std::vector<Manifold> manifolds;
    std::set<Pair> seen;
    for(int slice=0;slice<slices;++slice){
        for(auto& a:actors)if(a.invMass>0) {
            a.velocity.y+=a.gravity*h;
            a.velocity=limited(a.velocity,6000);
            a.omega=std::clamp(a.omega,-120.f,120.f);
            a.p+=a.velocity*h;
            a.angle+=a.omega*h;a.deltaAngle+=a.omega*h;
            a.turn=0;a.offset={};a.axes();
        }
        std::sort(actors.begin(),actors.end(),[](auto& a,auto& b){
            const float l=a.p.x-a.aabb.x,r=b.p.x-b.aabb.x;
            return l==r?a.index<b.index:l<r;
        });

        manifolds.clear();
        for(std::size_t i=0;i<actors.size()&&manifolds.size()<2048;++i){
            auto& a=actors[i];
            for(auto j=i+1;j<actors.size()&&manifolds.size()<2048;++j) {
                auto& b=actors[j];
                if(b.p.x-b.aabb.x>a.p.x+a.aabb.x)break;
                if((!a.invMass&&!b.invMass)||std::abs(a.p.y-b.p.y)>a.aabb.y+b.aabb.y)continue;
                Manifold m{};
                const bool hit=a.circle&&b.circle?circles(a,b,m):
                    a.circle!=b.circle?mixed(a,b,m):boxes(a,b,m);
                if(!hit)continue;
                m.a=i;m.b=j;
                manifolds.push_back(m);
                const auto first=seen.emplace(std::min(a.index,b.index),std::max(a.index,b.index)).second;
                for(const auto* e:{&entities[a.index],&entities[b.index]}) {
                    if(e->explosive && m.speed>=e->threshold)fx.ignite(e->id,0);
                    else if(first&&m.speed>=std::max(35.f,e->threshold)&&e->emitter!=Emitter::Off)
                        fx.burst(*e,a.p+m.points[0].ra,e->burst);
                }
            }
        }

        const int iterations=manifolds.size()<48?32:14;
        for(int i=0;i<iterations;++i){
            for(auto& m:manifolds)solve(actors[m.a],actors[m.b],m);
        }
        for(auto& m:manifolds)for(int i=0;i<m.count&&world.contacts.size()<512;++i){
            const auto& p=m.points[i];
            world.contacts.push_back({actors[m.a].p+p.ra,m.n,p.normal});
            // Tiny, nearly stationary velocities on flat loaded supports
            // are solver residuals. Re-test support on every step so falling
            // starts immediately as soon as a beam is blown out from below.
            if (m.friction>0 && p.normal>0 && std::abs(m.n.y)>.99995f) {
                if (m.n.y*actors[m.a].gravity>0)actors[m.a].supported=true;
                if (m.n.y*actors[m.b].gravity<0)actors[m.b].supported=true;
            }
        }
        for(auto& a:actors) if(a.invMass>0) {
            a.p+=a.offset;
            a.angle+=a.turn;a.deltaAngle+=a.turn;
        }
    }
    result.touching.assign(seen.begin(),seen.end());
    for(auto& a:actors) if(a.invMass>0){
        auto& e=entities[a.index];
        if(a.supported&&e.motion==Motion::None&&length({e.vx,e.vy})<2.f&&
           length(a.velocity)<2.f&&std::abs(a.omega)*length(a.half)<2.f&&
           length(a.p-a.initial)<.15f&&std::abs(a.deltaAngle)<.001f){
            e.vx=e.vy=e.spin=0;
            continue;
        }
        e.x+=a.p.x-a.initial.x;e.y+=a.p.y-a.initial.y;
        e.angle=std::remainder(e.angle+a.deltaAngle/rad,360.f);
        const Vec2 v=limited(a.velocity,6000);
        e.vx=v.x;e.vy=v.y;
        e.spin=std::clamp(a.omega/rad,-6800.f,6800.f);
    }
}
} // namespace

void initialize(State& s,World& w){
    s={};
    for(auto& e:w.entities)if(e.launcher&&e.visible&&e.rigid==Rigid::Dynamic&&!screenSpace(e)){
        s.launcher=e.id;
        w.anchor={e.x,e.y};
        e.vx=e.vy=e.spin=0;
        break;
    }
}

Result advance(State& state,World& w,const Scene& scene,int width,int height,const Pad& pad,
               Vec2 cursor,float dt,const std::function<void(Result&)>& sharedSolve) {
    Fx fx{state,w};
    Result out;
    const bool click=pad.click&&!state.pressed,recall=pad.action&&!state.action;
    state.pressed=pad.click;state.action=pad.action;
    w.cooldown=std::max(0.f,w.cooldown-dt);
    w.contacts.clear();
    fx.update(dt);
    Entity* launcher=nullptr;
    for(auto& e:w.entities){
        if(screenSpace(e))continue;
        if(e.id==state.launcher&&e.launcher){
            launcher=&e;
            if(e.visible)aim(fx,e,pad,cursor,scene,click);
        }
        if(!e.visible)continue;
        if(e.emitter!=Emitter::Off&&e.rate>0){
            const float now=w.time*std::min(e.rate,1000.f);
            const int n=int(std::floor(now)-std::floor(now-e.rate*dt));
            if(n>0){
                const auto sample=pose(e,w.time);
                fx.burst(e,{sample.x,sample.y},n);
            }
        }
        for(auto& request:state.pending)if(request.id==e.id){
            if(request.amount<0)fx.ignite(e.id,0);
            else {
                const auto sample=pose(e,w.time);
                fx.burst(e,{sample.x,sample.y},request.amount);
            }
        }
    }
    state.pending.clear();
    if(sharedSolve){
        sharedSolve(out);
        for(int id:out.impacts)fx.ignite(id,0);
        for(int id:out.bursts)for(auto& e:w.entities)if(e.id==id){
            fx.burst(e,{e.x,e.y},e.burst);break;
        }
    }else simulate(fx,scene,dt,out);
    fx.resolve(dt,out);
    if(launcher) {
        finishShot(fx,*launcher,dt,recall,width,height);
        out.outOfShots=scene.ammo>0&&w.shots>=scene.ammo&&!w.inFlight&&
                       w.cooldown<=0&&state.fuses.empty();
    }
    return out;
}
} // namespace fuya::studio::rigid

namespace fuya::studio::physics {
namespace detail {
// Immutable, body-local collision geometry can be shared between simulation
// snapshots. A convex hull is reconstructed from an unordered point cloud.
struct Facet { V3 n{};float h{};std::vector<unsigned> vertices; };
struct Hull {
    std::vector<V3> points;
    std::vector<Facet> faces;
    std::vector<std::pair<unsigned,unsigned>> edges;
};
struct Part {
    V3 offset{},half{};
    Quaternion rotation{};
    bool sphere{};
    float radius{};
    Hull hull;
};
struct Geometry {
    std::vector<Component> definitions;
    std::vector<Part> parts;
    V3 half{};
    float smallest{1e6f};
    // Unit-mass inertia and inverse, in the local object frame. These are full
    // symmetric tensors including products of inertia and parallel-axis terms.
    std::array<V3,3> inertia{},inverse{};
};
}
namespace {
using detail::Body;
constexpr float tolerance=0.0001f;
// Every physics lane, including the caller, uses the same rounding and
// subnormal mode. Restore the host's environment on exit (plugins may set FTZ).
struct StepEnvironment {
#if defined(_M_X64) || defined(__SSE2__)
    unsigned previous=_mm_getcsr();
    StepEnvironment(){_mm_setcsr(0x1f80u);}
    ~StepEnvironment(){_mm_setcsr(previous);}
#else
    std::fenv_t previous{};
    StepEnvironment(){std::fegetenv(&previous);std::fesetenv(FE_DFL_ENV);}
    ~StepEnvironment(){std::fesetenv(&previous);}
#endif
};

// QPC bounds can be joined directly to a scheduler trace. Only the caller
// reads or writes the profile. A cycle counter is not a duration: stalls,
// CPU frequency and time spent running helper threads affect it differently.
struct StepTimer {
    StepTrace& trace;
    StepPhase first{},last{};
    bool enabled{};
    static StepPhase now(){
#ifdef _WIN32
        LARGE_INTEGER qpc{};
        ULONG64 cycles{};
        if(QueryPerformanceCounter(&qpc)&&QueryThreadCycleTime(GetCurrentThread(),&cycles))
            return {static_cast<std::uint64_t>(qpc.QuadPart),cycles};
#endif
        return {};
    }
    StepTimer(StepTrace& sample,bool active):trace(sample),enabled(active){
        if(enabled)last=first=now();
    }
    void mark(StepPhase& phase){
        if(!enabled)return;
        const auto current=now();
        if(!first.qpc||current.qpc<last.qpc||current.cycles<last.cycles){
            enabled=false;
            trace={};
            return;
        }
        phase.qpc+=current.qpc-last.qpc;
        phase.cycles+=current.cycles-last.cycles;
        last=current;
    }
    void synced(){
        // reset() clears SolverStats on a dimension change. Publish the
        // starting metadata only after that optional reset.
        mark(trace.sync);
#ifdef _WIN32
        if(enabled){
            LARGE_INTEGER frequency{};
            if(!QueryPerformanceFrequency(&frequency)||frequency.QuadPart<=0){
                trace={};enabled=false;return;
            }
            trace.qpcBegin=first.qpc;
            trace.qpcFrequency=static_cast<std::uint64_t>(frequency.QuadPart);
            trace.tid=GetCurrentThreadId();
        }
#endif
    }
    ~StepTimer(){
        // This object was created before the step's vector scratch space.
        // Charge its cleanup and the final substep's writeback as well.
        mark(trace.finish);
        if(enabled){
            trace.qpcEnd=last.qpc;
            trace.threadCycles=last.cycles-first.cycles;
        }
    }
};

// Borrow workers for a group of solver passes. A helper arriving late
// can take part in the next colour. Never wait for a task still in the queue.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable:4324) // intentional cache line separation
#endif
// A queued helper owns only the rendezvous, never the stack of Simulation::step.
// Each nonzero lane must claim a ticket for this exact epoch before touching
// the callback. The caller can take back tickets that have not started.
class ContactTeam {
    static constexpr unsigned sealed=0x80000000u;
    struct Shared {
        alignas(64) fuya::AssistGroup epoch;
        alignas(64) std::atomic<uint64_t> tickets{0};
        alignas(64) std::atomic<unsigned> finished{0};
        void* context{};
        void (*call)(void*,unsigned,unsigned){};
        unsigned lanes{1};
    };
    std::shared_ptr<Shared> state_;
    unsigned stalls_{};
    static void pause(){
#if defined(_M_X64) || defined(__SSE2__)
        _mm_pause();
#else
        std::this_thread::yield();
#endif
    }
    static void help(Shared& s,unsigned lane){
        StepEnvironment env;
        unsigned last=0;
        for(;;){
            unsigned next=s.epoch.phase();
            for(unsigned spin=0;next==last&&spin<384;++spin){
                pause();
                next=s.epoch.phase();
            }
            if(next==last){s.epoch.wait(last);continue;}
            if(fuya::AssistGroup::stopped(next))return;
            last=next;
            const auto bit=uint64_t{1}<<lane;
            auto available=s.tickets.load(std::memory_order_acquire);
            while((available>>32)==next&&(available&bit)){
                if(!s.tickets.compare_exchange_weak(available,available^bit,
                        std::memory_order_acq_rel,std::memory_order_acquire))continue;
                s.call(s.context,lane,s.lanes);
                const unsigned done=s.finished.fetch_add(1,std::memory_order_acq_rel)+1;
                if(done==(sealed|(s.lanes-1)))s.finished.notify_one();
                break;
            }
        }
    }
public:
    void recruit(unsigned limit,size_t work){
        if(state_||work<256||limit==1)return;
        auto& pool=fuya::taskPool();
        // The pooled admission check is atomic with insertion. An earlier
        // snapshot of idle lanes could have gone stale while another world
        // launched its own solve, a render pass or a streaming job.
        const auto count=std::min<size_t>({pool.workerCount(),(limit?limit:4u)-1,work/256});
        if(!count)return;
        state_=std::make_shared<Shared>();
        std::shared_ptr<fuya::AssistGroup> wake(state_,&state_->epoch);
        for(unsigned i=1;i<=count;++i){
            if(!pool.tryAssist([s=state_,i]{help(*s,i);},fuya::TaskPriority::Normal,wake))break;
            ++state_->lanes;
        }
    }
    ~ContactTeam(){
        if(!state_)return;
        state_->epoch.stop();
    }
    template<class F>
    void run(size_t count,F fn,SolverStats& stats){
        if(!state_||count<64||state_->epoch.stopped()){
            fn(0,1);stats.serialRows+=unsigned(count);return;
        }
        auto& s=*state_;
        if(s.lanes==1){fn(0,1);stats.serialRows+=unsigned(count);return;}
        const auto target=s.lanes-1;
        const unsigned next=s.epoch.phase()+1;
        s.context=&fn;
        s.call=[](void* ctx,unsigned i,unsigned n){(*static_cast<F*>(ctx))(i,n);};
        s.finished.store(0,std::memory_order_relaxed);
        const auto mask=(1u<<s.lanes)-2u;
        s.tickets.store((uint64_t(next)<<32)|mask,std::memory_order_release);
        // A competing client can stop this group at any point. In that
        // case the caller reclaims unused tickets below, and still joins
        // every helper that entered a callback before the interruption.
        s.epoch.advance();
        fn(0,s.lanes);
        // Once closed, no late worker (even one from an older epoch) can
        // enter this stack frame. Same-colour rows have disjoint writes.
        unsigned reclaimed=unsigned(s.tickets.exchange(0,std::memory_order_acq_rel));
        const unsigned stolen=std::popcount(reclaimed);
        if(stolen){
            stats.reclaimedLanes+=stolen;
            ++stats.assistedBatches;
            for(;reclaimed;reclaimed&=reclaimed-1)fn(std::countr_zero(reclaimed),s.lanes);
            s.finished.fetch_add(stolen,std::memory_order_acq_rel);
        }
        // Only helpers that have already entered the callback may delay us.
        // No frame waits for a pending task or a helper parked between colours.
        for(unsigned spin=0;s.finished.load(std::memory_order_acquire)!=target;++spin){
            if(spin<2048){pause();continue;}
            auto value=s.finished.fetch_or(sealed,std::memory_order_acq_rel)|sealed;
            while(value!=(sealed|target)){
                if(stats.trace.qpcFrequency){
                    // A barrier that completes before entering wait counts
                    // towards blockingBarriers but never towards waitCalls.
                    const auto begin=StepTimer::now();
                    s.finished.wait(value,std::memory_order_acquire);
                    const auto end=StepTimer::now();
                    if(begin.qpc&&end.qpc>=begin.qpc&&end.cycles>=begin.cycles){
                        stats.trace.waitQpc+=end.qpc-begin.qpc;
                        stats.trace.waitCycles+=end.cycles-begin.cycles;
                        ++stats.trace.waitCalls;
                    }else stats.trace.qpcFrequency=0;
                }else s.finished.wait(value,std::memory_order_acquire);
                value=s.finished.load(std::memory_order_acquire);
            }
            ++stats.blockingBarriers;
            if(++stalls_>=2)s.epoch.stop();
            break;
        }
        stats.workers=std::max(stats.workers,s.lanes-stolen);
        if(stolen==target){stats.serialRows+=unsigned(count);return;}
        ++stats.parallelBatches;
        stats.parallelRows+=unsigned(count);
    }
};

float dot(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
V3 cross(V3 a,V3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
V3 absolute(V3 v){return {std::abs(v.x),std::abs(v.y),std::abs(v.z)};}
bool valid(V3 v){
    return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z)&&
           std::abs(v.x)<=1e6f&&std::abs(v.y)<=1e6f&&std::abs(v.z)<=1e6f;
}
V3 clipSpeed(V3 v,bool spatial){
    if(!spatial)v.z=0;
    const float m=spatial?1000.f:10000.f;
    const float d=dot(v,v);
    return d>m*m?v*(m/std::sqrt(d)):v;
}
float halfSize(const Body& b,int i){return i==0?b.half.x:i==1?b.half.y:b.half.z;}
float extent(const Body& b,V3 axis){
    return std::abs(dot(axis,b.axes[0]))*b.half.x+std::abs(dot(axis,b.axes[1]))*b.half.y+
           std::abs(dot(axis,b.axes[2]))*b.half.z;
}
using detail::Joint;
using Q=detail::Quaternion;
constexpr float deg=std::numbers::pi_v<float>/180.f;
constexpr V3 directions[3]={{1,0,0},{0,1,0},{0,0,1}};
float magnitude(V3 v){return std::sqrt(dot(v,v));}
Q conjugate(Q q){return {q.v*(-1.f),q.w};}
Q mul(Q a,Q b){
    return {a.v*b.w+b.v*a.w+cross(a.v,b.v),a.w*b.w-dot(a.v,b.v)};
}
Q unit(Q q){
    const float m=1.f/std::sqrt(dot(q.v,q.v)+q.w*q.w);
    return {q.v*m,q.w*m};
}
Q spin(V3 rotation){
    const float angle=magnitude(rotation);
    return {rotation*(angle<1e-6f?.5f:std::sin(.5f*angle)/angle),std::cos(.5f*angle)};
}
V3 rotateBy(Q q,V3 v){
    const V3 t=cross(q.v,v)*2.f;
    return v+t*q.w+cross(q.v,t);
}
V3 rotationVector(Q q){
    const float s=magnitude(q.v);
    return q.v*((q.w<0?-1.f:1.f)*(s<1e-6f?2.f:2.f*std::atan2(s,std::abs(q.w))/s));
}
Q orientation(V3 angles){
    const V3 r=angles*deg;
    // Presentation uses Y * X * Z. In planar scenes only Z is free.
    return unit(mul(mul(spin({0,r.y,0}),spin({r.x,0,0})),spin({0,0,r.z})));
}
V3 readAngles(const Body& b,bool spatial){
    const V3 x=b.axes[0],y=b.axes[1],z=b.axes[2];
    if(!spatial)return {0,0,std::atan2(x.y,x.x)/deg};
    const float pitch=std::asin(std::clamp(-z.y,-1.f,1.f));
    if(std::abs(z.y)>.999999f)return V3{pitch,std::atan2(-x.z,x.x),0}*(1.f/deg);
    return V3{pitch,std::atan2(z.x,z.z),std::atan2(x.y,y.y)}*(1.f/deg);
}
void updateBasis(Body& b){
    for(int i=0;i<3;++i)b.axes[i]=rotateBy(b.orientation,directions[i]);
    if(b.sphere)b.bounds={b.radius,b.radius,b.half.z>0?b.radius:0};
    else b.bounds=absolute(b.axes[0])*b.half.x+absolute(b.axes[1])*b.half.y+absolute(b.axes[2])*b.half.z;
}
void inertia(Body& b,bool spatial){
    // Principal moments of a solid sphere/disc or rectangular prism/plate.
    // Translation-only bodies have an all-zero inverse tensor.
    if(!b.rotate)return;
    if(b.geometry){
        // Row sums bound the largest inverse principal moment for CCD.
        for(auto row:b.geometry->inverse){
            const float sum=(std::abs(row.x)+std::abs(row.y)+std::abs(row.z))*b.invMass;
            b.invInertia.x=std::max(b.invInertia.x,sum);
        }
        return;
    }
    if(b.sphere){
        const float k=(spatial?2.5f:2.f)*b.invMass/(b.radius*b.radius);
        b.invInertia=spatial?V3{k,k,k}:V3{0,0,k};
    }else{
        const V3 h=b.half;
        const float k=3*b.invMass;
        b.invInertia={spatial?k/(h.y*h.y+h.z*h.z):0,spatial?k/(h.x*h.x+h.z*h.z):0,k/(h.x*h.x+h.y*h.y)};
    }
}
V3 tensor(const Body& b,const std::array<V3,3>& m,V3 v){
    const auto a=rotateBy(conjugate(b.orientation),v);
    return rotateBy(b.orientation,{dot(m[0],a),dot(m[1],a),dot(m[2],a)});
}
V3 invI(const Body& b,V3 momentum){
    if(!b.rotate)return {};
    if(b.sphere&&b.half.z>0)return momentum*b.invInertia.x;
    if(b.geometry)return tensor(b,b.geometry->inverse,momentum)*b.invMass;
    // R I_local^-1 R^T. L is stored in world space, not frozen to the object.
    return b.axes[0]*(dot(momentum,b.axes[0])*b.invInertia.x)+
           b.axes[1]*(dot(momentum,b.axes[1])*b.invInertia.y)+
           b.axes[2]*(dot(momentum,b.axes[2])*b.invInertia.z);
}
V3 momentumOf(const Body& b,V3 omega){
    if(!b.rotate)return {};
    if(b.geometry)return tensor(b,b.geometry->inertia,omega)*(1.f/b.invMass);
    V3 l=b.axes[2]*(dot(omega,b.axes[2])/b.invInertia.z);
    if(b.invInertia.x>0)l=l+b.axes[0]*(dot(omega,b.axes[0])/b.invInertia.x)
                            +b.axes[1]*(dot(omega,b.axes[1])/b.invInertia.y);
    return l;
}
V3 omegaOf(const Body& b){return invI(b,b.momentum);}
V3 speedAt(const Body& b,V3 arm){return b.speed+cross(omegaOf(b),arm);}
void turn(Body& b,V3 delta){
    if(!b.rotate)return;
    b.orientation=unit(mul(spin(delta),b.orientation));
    updateBasis(b);
}
void integrate(Body& b,float time){
    if(b.invMass==0||time<=0)return;
    b.center=b.center+b.speed*time;
    if(!b.rotate||dot(b.momentum,b.momentum)==0)return;
    // Midpoint update with fixed world angular momentum handles free precession.
    const Q q=b.orientation;
    turn(b,omegaOf(b)*(.5f*time));
    const V3 delta=omegaOf(b)*time;
    b.orientation=q;
    turn(b,delta);
}
void bound(Body& b,bool spatial){
    if(b.invMass==0)return;
    b.speed=clipSpeed(b.speed,spatial);
    const float speed=magnitude(omegaOf(b));
    if(speed>160)b.momentum=b.momentum*(160/speed);
    auto clip=[](float v){return std::clamp(v,-1e6f,1e6f);};
    b.center={clip(b.center.x),clip(b.center.y),clip(b.center.z)};
}
// A constraint impulse acts at a point. Position-only projection uses the
// same tensor and lever arm without injecting kinetic energy into the pair.
void angularPush(Body& b,V3 impulse,bool project){
    if(!b.rotate)return;
    if(project){
        V3 delta=invI(b,impulse);
        const float len=magnitude(delta);
        turn(b,len>.25f?delta*(.25f/len):delta);
    }else{
        if(b.half.z==0)impulse={0,0,impulse.z};
        b.momentum=b.momentum+impulse;
    }
}
void push(Body& b,V3 arm,V3 impulse,bool project=false){
    if(b.invMass==0)return;
    if(project)b.center=b.center+impulse*b.invMass;
    else b.speed=b.speed+impulse*b.invMass;
    angularPush(b,cross(arm,impulse),project);
}
float effective(const Body& b,V3 arm,V3 n){
    const V3 lever=cross(arm,n);
    return b.invMass+dot(lever,invI(b,lever));
}
float field(const Component& c,const char* key,float def,float low,float high){
    const double value=c.value(key,def);
    return std::isfinite(value)?float(std::clamp(value,double(low),double(high))):def;
}
const Component* component(const std::vector<Component>& list,ComponentKind kind){
    for(const auto& c:list)if(c.enabled&&c.kind==kind)return &c;
    return nullptr;
}
template<class List> auto* lookup(List& bodies,int id){
    if(!bodies.empty()){
        const auto pos=unsigned(id)-unsigned(bodies.front().id);
        if(pos<bodies.size()&&bodies[pos].id==id)return &bodies[pos];
    }
    auto it=std::lower_bound(bodies.begin(),bodies.end(),id,[](const Body& b,int key){return b.id<key;});
    return it!=bodies.end()&&it->id==id?&*it:nullptr;
}

using detail::Geometry;
using detail::Part;
using detail::Hull;
V3 product(V3 a,V3 b){return {a.x*b.x,a.y*b.y,a.z*b.z};}
V3 normalized(V3 v){const float len=magnitude(v);return len>1e-14f?v*(1.f/len):V3{};}
Hull bakeHull(const std::vector<HullPoint>& source,V3 size,bool spatial){
    Hull hull;
    std::vector<V3> points;
    for(const auto& point:source){
        V3 p{point.x,point.y,spatial?point.z:0};
        if(points.size()>=24||!valid(p))continue;
        if(std::none_of(points.begin(),points.end(),[&](V3 q){return magnitude(q-p)<1e-6f;}))
            points.push_back(p);
    }
    const unsigned count=unsigned(points.size());
    if(count<(spatial?4u:3u))return {};
    for(auto p:points)hull.points.push_back(product(p,size));
    std::vector<unsigned> planes;
    std::array<int,24> touches{};
    auto facePlane=[&](V3 n,V3 p){
        if(dot(n,n)<1e-14f)return;
        n=normalized(n);
        unsigned mask=0;
        bool positive=false,negative=false;
        for(unsigned i=0;i<count;++i){
            const float d=dot(n,points[i]-p);
            if(d>1e-5f)positive=true;
            else if(d< -1e-5f)negative=true;
            else mask|=1u<<i;
            if(positive&&negative)return;
        }
        if(!positive&&!negative)return;
        if(std::find(planes.begin(),planes.end(),mask)!=planes.end())return;
        if(positive)n=n*(-1.f);
        n=normalized({n.x/size.x,n.y/size.y,spatial?n.z/size.z:0});
        planes.push_back(mask);
        hull.faces.push_back({n,dot(n,product(p,size)),{}});
        for(unsigned i=0;i<count;++i)if(mask&(1u<<i))++touches[i];
    };
    for(unsigned a=0;a<count;++a)for(unsigned b=a+1;b<count;++b){
        const V3 u=points[b]-points[a];
        if(!spatial)facePlane({-u.y,u.x,0},points[a]);
        else for(unsigned c=b+1;c<count;++c)facePlane(cross(u,points[c]-points[a]),points[a]);
    }
    if(planes.size()<(spatial?4u:3u))return {};
    // Discard interior points and redundant collinear samples from the feature
    // list. Ordering the remaining facet vertices gives one edge per boundary.
    std::set<std::pair<unsigned,unsigned>> edges;
    for(std::size_t i=0;i<planes.size();++i){
        auto& f=hull.faces[i];
        V3 center{};
        for(unsigned j=0;j<count;++j)if((planes[i]&(1u<<j))&&touches[j]>=(spatial?3:2)){
            f.vertices.push_back(j);center=center+hull.points[j];
        }
        if(f.vertices.size()<(spatial?3u:2u))return {};
        center=center*(1.f/float(f.vertices.size()));
        if(spatial){
            const auto u=normalized(hull.points[f.vertices.front()]-center),v=cross(f.n,u);
            auto angle=[&](unsigned j){
                const auto d=hull.points[j]-center;
                return std::atan2(dot(d,v),dot(d,u));
            };
            std::sort(f.vertices.begin(),f.vertices.end(),[&](unsigned a,unsigned b){return angle(a)<angle(b);});
        }
        unsigned prev=f.vertices.back();
        for(auto j:f.vertices){edges.emplace(std::min(j,prev),std::max(j,prev));prev=j;}
    }
    hull.edges.assign(edges.begin(),edges.end());
    return hull;
}

struct Moments {
    double volume{},second[3][3]{};
    void outer(V3 p,double weight){
        const double v[]={p.x,p.y,p.z};
        for(int i=0;i<3;++i)for(int j=0;j<3;++j)second[i][j]+=v[i]*v[j]*weight;
    }
    // Integrate the raw second moment of each triangular/tetrahedral sector
    // about the author-specified pivot, including translated child shapes.
    void simplex(V3 a,V3 b,V3 c,V3 d,bool spatial){
        const double mass=spatial?std::abs(dot(b-a,cross(c-a,d-a)))/6.:std::abs(cross(b-a,c-a).z)*.5;
        volume+=mass;
        const double k=mass/(spatial?20.:12.);
        outer(a,k);outer(b,k);outer(c,k);outer(d,k);outer(a+b+c+d,k);
    }
    void add(const Part& p,bool spatial){
        if(!p.hull.points.empty()){
            std::vector<V3> vertices;
            V3 center{};
            for(V3 v:p.hull.points){
                vertices.push_back(p.offset+rotateBy(p.rotation,v));
                center=center+vertices.back();
            }
            center=center*(1.f/float(vertices.size()));
            for(auto& f:p.hull.faces){
                if(!spatial)simplex(center,vertices[f.vertices[0]],vertices[f.vertices[1]],{},false);
                else for(std::size_t i=2;i<f.vertices.size();++i)
                    simplex(center,vertices[f.vertices[0]],vertices[f.vertices[i-1]],vertices[f.vertices[i]],true);
            }
            return;
        }
        const V3 h=p.half;
        const double r=p.radius;
        const double mass=p.sphere?std::numbers::pi*r*r*(spatial?4*r/3:1):
            4.*h.x*h.y*(spatial?2*h.z:1);
        volume+=mass;outer(p.offset,mass);
        const double half[]={h.x,h.y,h.z};
        for(int i=0;i<(spatial?3:2);++i)
            outer(rotateBy(p.rotation,directions[i]),mass*(p.sphere?r*r/(spatial?5.:4.):half[i]*half[i]/3));
    }
    void finish(Geometry& g,bool spatial)const{
        if(volume<=0)return;
        const double a=(second[1][1]+second[2][2])/volume,b=(second[0][0]+second[2][2])/volume,
                     c=(second[0][0]+second[1][1])/volume,d=-second[0][1]/volume,
                     e=-second[0][2]/volume,f=-second[1][2]/volume;
        if(!spatial){g.inertia[2].z=float(c);g.inverse[2].z=float(1/std::max(c,1e-12));return;}
        g.inertia={V3{float(a),float(d),float(e)},V3{float(d),float(b),float(f)},V3{float(e),float(f),float(c)}};
        const double det=a*(b*c-f*f)+d*(e*f-c*d)+e*(d*f-b*e);
        if(det<=0)return;
        const auto inv=[&](double x){return float(x/det);};
        g.inverse={V3{inv(b*c-f*f),inv(e*f-c*d),inv(d*f-b*e)},V3{inv(e*f-c*d),inv(a*c-e*e),inv(d*e-a*f)},
                   V3{inv(d*f-b*e),inv(d*e-a*f),inv(a*b-d*d)}};
    }
};
std::shared_ptr<const Geometry> geometry(const std::vector<Component>& components,const Body* prior,bool spatial){
    const auto matches=[](const Component& c){return c.enabled&&c.kind==ComponentKind::Collider;};
    if(std::none_of(components.begin(),components.end(),matches))return {};
    if(prior&&prior->geometry){
        const auto& old=prior->geometry->definitions;
        std::size_t next=0;
        bool same=true;
        for(auto& c:components)if(matches(c)){
            if(next>=old.size()||old[next]!=c){same=false;break;}
            ++next;
        }
        if(same&&next==old.size())return prior->geometry;
    }
    auto g=std::make_shared<Geometry>();
    Moments moments;
    for(const auto& c:components)if(matches(c)){
        if(g->parts.size()>=16)break;
        auto scalar=[&](const char* key){return field(c,key,0,-1e6f,1e6f);};
        const V3 size{field(c,"sx",1,.001f,1e6f),field(c,"sy",1,.001f,1e6f),spatial?field(c,"sz",1,.001f,1e6f):0};
        Part p;
        p.offset={scalar("x"),scalar("y"),spatial?scalar("z"):0};
        p.rotation=orientation({spatial?scalar("rx"):0,spatial?scalar("ry"):0,scalar("rz")});
        p.radius=.5f*std::min(size.x,size.y);
        if(spatial)p.radius=std::min(p.radius,.5f*size.z);
        p.sphere=c.value("shape")==1;
        p.half=p.sphere?V3{p.radius,p.radius,spatial?p.radius:0}:size*.5f;
        if(c.value("shape")==2){
            p.hull=bakeHull(c.hull.empty()?wedgePoints(spatial):c.hull,size,spatial);
            if(p.hull.faces.empty())continue;
            // Support points may occupy only part of the nominal dimensions
            // or be offset from the pivot. Enclose the actual vertex cloud.
            V3 lo=p.hull.points.front(),hi=lo;
            for(V3 v:p.hull.points){
                lo={std::min(lo.x,v.x),std::min(lo.y,v.y),std::min(lo.z,v.z)};
                hi={std::max(hi.x,v.x),std::max(hi.y,v.y),std::max(hi.z,v.z)};
            }
            const V3 span=(hi-lo)*.5f;
            p.radius=std::min(span.x,span.y);
            if(spatial)p.radius=std::min(p.radius,span.z);
            lo=absolute(lo);hi=absolute(hi);
            p.half={std::max(lo.x,hi.x),std::max(lo.y,hi.y),std::max(lo.z,hi.z)};
        }
        auto r=absolute(p.offset);
        if(p.sphere)r=r+p.half;
        else for(auto axis:{V3{p.half.x,0,0},V3{0,p.half.y,0},V3{0,0,p.half.z}})
            r=r+absolute(rotateBy(p.rotation,axis));
        g->half={std::max(r.x,g->half.x),std::max(r.y,g->half.y),std::max(r.z,g->half.z)};
        g->smallest=std::min(g->smallest,p.radius);
        moments.add(p,spatial);
        g->parts.push_back(std::move(p));g->definitions.push_back(c);
    }
    if(g->parts.empty())return {};
    moments.finish(*g,spatial);
    return g;
}
std::size_t partCount(const Body& b){return b.geometry?b.geometry->parts.size():1;}
Body child(const Body& b,std::size_t index){
    if(!b.geometry)return b;
    const Part& p=b.geometry->parts[index];
    Body proxy;
    proxy.mode=b.mode;proxy.id=b.id;proxy.invMass=b.invMass;
    proxy.center=b.center+rotateBy(b.orientation,p.offset);
    proxy.orientation=mul(b.orientation,p.rotation);
    proxy.half=p.half;proxy.radius=p.radius;proxy.sphere=p.sphere;
    proxy.speed=b.speed;
    proxy.hull=p.hull.faces.empty()?nullptr:&p.hull;
    updateBasis(proxy);
    return proxy;
}

struct Hit {V3 n{}; float penetration{};};
bool sphereBox(V3 center,float radius,const Body& box,bool spatial,Hit& hit){
    const V3 delta=center-box.center;
    V3 outside{},nearest{};
    float side=1e8f;
    for(int i=0;i<(spatial?3:2);++i){
        const V3 axis=box.axes[i];
        const float v=dot(delta,axis),h=halfSize(box,i);
        outside=outside+axis*(v-std::clamp(v,-h,h));
        if(h-std::abs(v)<side){
            side=h-std::abs(v);
            nearest=axis*(v>=0?-1.f:1.f);
        }
    }
    const float d2=dot(outside,outside);
    if(d2>(radius+tolerance)*(radius+tolerance))return false;
    if(d2>1e-12f){
        const float d=std::sqrt(d2);
        hit={outside*(-1.f/d),radius-d};
    }else hit={nearest,radius+side}; // centre inside the box
    return true;
}
template<class Test>
bool boxAxes(const Body& a,const Body& b,bool spatial,Test test){
    for(int i=0;i<(spatial?3:2);++i)
        if(!test(a.axes[i])||!test(b.axes[i]))return false;
    // The cross products cover edge-edge separation in 3D. Parallel edges
    // share one face normal and contribute no additional axis.
    if(spatial)for(V3 u:a.axes)for(V3 v:b.axes){
        const V3 axis=cross(u,v);
        const float d2=dot(axis,axis);
        if(d2>1e-10f&&!test(axis*(1.f/std::sqrt(d2))))return false;
    }
    return true;
}
bool intersect(const Body& a,const Body& b,bool spatial,Hit& hit){
    const V3 d=b.center-a.center;
    if(a.sphere&&b.sphere){
        const float sum=a.radius+b.radius,d2=dot(d,d);
        if(d2>(sum+tolerance)*(sum+tolerance))return false;
        const float dist=std::sqrt(d2);
        hit={dist>1e-6f?d*(1.f/dist):V3{1,0,0},sum-dist};
        return true;
    }
    if(a.sphere)return sphereBox(a.center,a.radius,b,spatial,hit);
    if(b.sphere){
        if(!sphereBox(b.center,b.radius,a,spatial,hit))return false;
        hit.n=hit.n*(-1.f);
        return true;
    }
    if(a.orientation.w==1&&b.orientation.w==1&&a.orientation.v==V3{}&&b.orientation.v==V3{}){
        const auto depth=a.half+b.half-absolute(d);
        if(depth.x < -tolerance||depth.y < -tolerance||(spatial&&depth.z < -tolerance))return false;
        hit={{d.x<0?-1.f:1.f,0,0},depth.x};
        if(depth.y<hit.penetration)hit={{0,d.y<0?-1.f:1.f,0},depth.y};
        if(spatial&&depth.z<hit.penetration)hit={{0,0,d.z<0?-1.f:1.f},depth.z};
        return true;
    }
    hit.penetration=1e8f;
    auto axisTest=[&](V3 axis){
        const float projection=dot(d,axis);
        const float depth=extent(a,axis)+extent(b,axis)-std::abs(projection);
        if(depth < -tolerance)return false;
        if(depth<hit.penetration)hit={axis*(projection<0?-1.f:1.f),depth};
        return true;
    };
    return boxAxes(a,b,spatial,axisTest);
}

struct Patch {
    V3 center{};
    std::array<V3,3> tangent{};
    float radius(V3 axis)const{
        return std::abs(dot(axis,tangent[0]))+std::abs(dot(axis,tangent[1]))+std::abs(dot(axis,tangent[2]));
    }
};
Patch face(const Body& b,V3 n){
    Patch p;p.center=b.center;
    for(int i=0;i<3;++i){
        const float d=dot(n,b.axes[i]);
        const V3 edge=b.axes[i]*halfSize(b,i);
        if(std::abs(d)<.001f)p.tangent[i]=edge;
        else p.center=p.center+edge*(d<0?-1.f:1.f);
    }
    return p;
}
V3 contactPoint(const Body& a,const Body& b,const Hit& hit){
    if(a.sphere)return a.center+hit.n*(a.radius-.5f*hit.penetration);
    if(b.sphere)return b.center-hit.n*(b.radius-.5f*hit.penetration);
    if(a.orientation.w==1&&b.orientation.w==1&&a.orientation.v==V3{}&&b.orientation.v==V3{}){
        const auto u=a.center-a.half,v=a.center+a.half;
        const auto x=b.center-b.half,y=b.center+b.half;
        const auto n=hit.n;
        return V3{n.x?(a.center.x+b.center.x+n.x*(a.half.x-b.half.x)):std::max(u.x,x.x)+std::min(v.x,y.x),
                  n.y?(a.center.y+b.center.y+n.y*(a.half.y-b.half.y)):std::max(u.y,x.y)+std::min(v.y,y.y),
                  n.z?(a.center.z+b.center.z+n.z*(a.half.z-b.half.z)):std::max(u.z,x.z)+std::min(v.z,y.z)}*.5f;
    }
    // Place the resultant at the midpoint of the two support features'
    // overlap in their tangent plane. This avoids a spurious spin for a box
    // landing squarely on the far end of a wide floor or a centred platform.
    const Patch u=face(a,hit.n),v=face(b,hit.n*(-1.f));
    V3 t=cross(hit.n,directions[std::abs(hit.n.z)>.8f?0:2]);
    t=t*(1.f/magnitude(t));
    V3 p=(u.center+v.center)*.5f;
    for(V3 axis:{t,cross(hit.n,t)}){
        const float x=dot(u.center,axis),y=dot(v.center,axis),r=u.radius(axis),s=v.radius(axis);
        p=p+axis*(.5f*(std::max(x-r,y-s)+std::min(x+r,y+s))-dot(p,axis));
    }
    return p;
}
struct Interval { float lo{},hi{}; };
Interval projectOnto(const Body& b,V3 n){
    if(b.sphere)return {-b.radius,b.radius};
    if(!b.hull){const float r=extent(b,n);return {-r,r};}
    const auto axis=rotateBy(conjugate(b.orientation),n);
    Interval result{1e9f,-1e9f};
    for(V3 p:b.hull->points){
        const float v=dot(p,axis);
        result.lo=std::min(result.lo,v);result.hi=std::max(result.hi,v);
    }
    return result;
}
template<class Visit>
bool eachEdge(const Body& b,bool spatial,Visit visit){
    if(b.hull){
        for(auto [i,j]:b.hull->edges){
            V3 edge=b.hull->points[j]-b.hull->points[i];
            if(!visit(rotateBy(b.orientation,normalized(edge))))return false;
        }
    }else for(int i=0;i<(spatial?3:2);++i)if(!visit(b.axes[i]))return false;
    return true;
}
template<class Visit>
bool featureAxes(const Body& a,const Body& b,bool spatial,Visit visit){
    auto axis=[&](V3 n){
        const float len=magnitude(n);
        return len<1e-7f||visit(n*(1.f/len));
    };
    for(auto* body:{&a,&b})if(!body->sphere){
        if(body->hull){
            for(auto& f:body->hull->faces)if(!axis(rotateBy(body->orientation,f.n)))return false;
        }else for(int i=0;i<(spatial?3:2);++i)if(!axis(body->axes[i]))return false;
    }
    if(a.sphere||b.sphere){
        const auto& p=a.sphere?b:a;
        const auto& s=a.sphere?a:b;
        if(!p.hull){
            V3 d=s.center-p.center;
            if(p.sphere)return axis(magnitude(d)<1e-6f?directions[0]:d);
            for(int i=0;i<(spatial?3:2);++i){
                const float h=halfSize(p,i);
                d=d-p.axes[i]*std::clamp(dot(d,p.axes[i]),-h,h);
            }
            return axis(d);
        }
        // Sphere-versus-hull also needs the closest point of every edge and
        // vertex. A plane-only inflation would report false corner contacts.
        const V3 local=rotateBy(conjugate(p.orientation),s.center-p.center);
        for(auto [i,j]:p.hull->edges){
            const V3 u=p.hull->points[i],edge=p.hull->points[j]-u;
            const V3 d=local-u;
            const float q=std::clamp(dot(d,edge)/dot(edge,edge),0.f,1.f);
            if(!axis(rotateBy(p.orientation,d-edge*q)))return false;
        }
        return true;
    }
    if(!spatial)return true;
    return eachEdge(a,true,[&](V3 x){
        return eachEdge(b,true,[&](V3 y){return axis(cross(x,y));});
    });
}
bool featureTest(const Body& a,const Body& b,bool spatial,Hit& hit,V3 travel={},float spin=0,
                 float* advance=nullptr,float remaining=1){
    hit.penetration=1e9f;
    const auto plane=[&](V3 n,float gap){
        if(-gap<hit.penetration){hit.penetration=-gap;hit.n=n;}
        if(!advance)return gap<=tolerance;
        if(gap<=1e-5f)return true;
        const float speed=spin-dot(travel,n);
        if(speed<=0||gap>speed*remaining+1e-5f)return false;
        *advance=std::max(*advance,gap/speed);
        return true;
    };
    return featureAxes(a,b,spatial,[&](V3 n){
        const Interval x=projectOnto(a,n),y=projectOnto(b,n);
        const float d=dot(b.center-a.center,n);
        return plane(n,d+y.lo-x.hi)&&plane(n*(-1.f),x.lo-d-y.hi);
    });
}
V3 featurePoint(const Body& a,const Body& b,const Hit& hit){
    if((!a.hull&&!b.hull)||a.sphere||b.sphere)return contactPoint(a,b,hit);
    const V3 n=hit.n;
    const V3 x=normalized(cross(n,directions[std::abs(n.z)>.8f?0:2]));
    const V3 y=cross(n,x);
    auto span=[](const Body& shape,V3 normal,V3 axis,float distance){
        if(!shape.hull){
            const Patch p=face(shape,normal);
            const auto r=p.radius(axis),v=dot(p.center,axis);
            return Interval{v-r,v+r};
        }
        Interval interval{1e9f,-1e9f};
        const auto local=rotateBy(conjugate(shape.orientation),normal);
        for(V3 vertex:shape.hull->points)if(distance-dot(local,vertex)<=tolerance*2){
            const float value=dot(shape.center+rotateBy(shape.orientation,vertex),axis);
            interval.lo=std::min(interval.lo,value);interval.hi=std::max(interval.hi,value);
        }
        return interval;
    };
    const float da=projectOnto(a,n).hi,db=projectOnto(b,n*(-1.f)).hi;
    V3 p=n*(.5f*(dot(a.center+b.center,n)+da-db));
    for(V3 tangent:{x,y}){
        const auto pa=span(a,n,tangent,da),pb=span(b,n*(-1.f),tangent,db);
        p=p+tangent*(.5f*(std::max(pa.lo,pb.lo)+std::min(pa.hi,pb.hi)));
    }
    return p;
}
template<class Visit>
void childContacts(const Body& a,const Body& b,bool spatial,Visit visit){
    for(std::size_t i=0;i<partCount(a);++i){
        const auto x=child(a,i);
        for(std::size_t j=0;j<partCount(b);++j){
            const auto y=child(b,j);
            const V3 d=absolute(y.center-x.center),r=x.bounds+y.bounds;
            if(d.x>r.x+tolerance||d.y>r.y+tolerance||d.z>r.z+tolerance)continue;
            Hit pair;
            if(!(x.hull||y.hull?featureTest(x,y,spatial,pair):intersect(x,y,spatial,pair)))continue;
            visit(pair,featurePoint(x,y,pair));
        }
    }
}
bool contactBodies(const Body& a,const Body& b,bool spatial,Hit& hit,V3& point){
    if(!a.geometry&&!b.geometry){
        if(!intersect(a,b,spatial,hit))return false;
        point=contactPoint(a,b,hit);return true;
    }
    bool found=false;
    childContacts(a,b,spatial,[&](const Hit& pair,V3 p){
        if(!found||pair.penetration>hit.penetration){found=true;hit=pair;point=p;}
    });
    return found;
}

struct ContactRow {
    Hit hit{};V3 point{},friction{};
    float rebound{},normal{};
    V3 moment{};
};

// A flat box contact carries pressure over an area. A point force at the
// overlap centre alone tips even a barely staggered stack. Constrain two
// rolling axes with equal and opposite moments. The pressure centre must
// remain in both faces. Never lock twist, an edge hit or a rolling sphere.
bool facePressure(Body& a,Body& b,V3 n,V3 p,float load,V3& moment){
    if(!(a.rotate||b.rotate)||a.sphere||b.sphere||a.geometry||b.geometry)return false;
    auto margin=[&](const Body& body){
        float r=1e8f;
        for(int i=0;i<3;++i){
            const auto axis=body.axes[i];
            const float d=std::abs(dot(n,axis));
            if(d>.999999f)continue;
            if(d>=.001f)return 0.f;
            const float half=halfSize(body,i);
            if(half>0)r=std::min(r,half-std::abs(dot(p-body.center,axis)));
        }
        return r;
    };
    const float radius=std::min(margin(a),margin(b));
    if(radius<tolerance||radius>1e7f)return false;
    V3 target=moment-n*dot(moment,n);
    const V3 u=normalized(cross(n,directions[std::abs(n.z)>.8f?0:2]));
    const V3 spin=omegaOf(b)-omegaOf(a);
    for(auto axis:{u,cross(n,u)}){
        const float k=dot(axis,invI(a,axis)+invI(b,axis));
        if(k>0)target=target+axis*(dot(spin,axis)/k);
    }
    const float cap=std::max(0.f,load)*radius;
    const float length=magnitude(target);
    if(length>cap)target=target*(cap/length);
    angularPush(a,target-moment,false);angularPush(b,moment-target,false);
    moment=target;
    return true;
}
float resolve(Body& a,Body& b,const Hit& hit,V3 point,bool spatial,float dt,ContactRow* row=nullptr){
    auto support=[spatial](Body& body,float normalY){
        const float down=body.gravity==0?(spatial?-1.f:1.f):(body.gravity<0?-1.f:1.f);
        if(body.invMass>0&&normalY*down>.55f)body.grounded=true;
    };
    support(a,hit.n.y);support(b,-hit.n.y);
    const V3 ra=point-a.center,rb=point-b.center;
    const float k=effective(a,ra,hit.n)+effective(b,rb,hit.n);
    if(k<=0)return 0;
    const float closing=dot(speedAt(a,ra)-speedAt(b,rb),hit.n);
    float impulseN=0;
    V3 temporaryMoment{};
    V3& moment=row?row->moment:temporaryMoment;
    if(closing>0||row){
        if(row){
            impulseN=std::max(-row->normal,(closing+row->rebound)/k);
            row->normal+=impulseN;
        }else{
            const float rest=std::max(std::abs(a.gravity),std::abs(b.gravity))*dt*1.5f;
            const float restitution=closing>rest?std::max(a.bounce,b.bounce):0;
            impulseN=(1+restitution)*closing/k;
        }
        push(a,ra,hit.n*(-impulseN));push(b,rb,hit.n*impulseN);
        // Compensate the normal force's lever arm before measuring slip.
        // Otherwise friction responds to artificial spin on wide supports.
        facePressure(a,b,hit.n,point,row?row->normal:impulseN,moment);
        const V3 rel=speedAt(b,rb)-speedAt(a,ra);
        const V3 slip=rel-hit.n*dot(rel,hit.n);
        const float speed=magnitude(slip);
        if(!row&&speed>1e-6f){
            const V3 tangent=slip*(1.f/speed);
            const float kt=effective(a,ra,tangent)+effective(b,rb,tangent);
            const float friction=std::min(speed/kt,std::sqrt(a.friction*b.friction)*impulseN);
            push(a,ra,tangent*friction);push(b,rb,tangent*(-friction));
        }else if(row){
            const V3 previous=row->friction;
            V3 friction=previous;
            if(speed>1e-6f){
                const V3 tangent=slip*(1.f/speed);
                const float kt=effective(a,ra,tangent)+effective(b,rb,tangent);
                friction=friction+tangent*(speed/kt);
            }
            const float limit=std::sqrt(a.friction*b.friction)*row->normal;
            const float length=magnitude(friction);
            if(length>limit)friction=friction*(limit/length);
            row->friction=friction;
            push(a,ra,friction-previous);push(b,rb,previous-friction);
        }
    }
    const bool flat=facePressure(a,b,hit.n,point,row?row->normal:impulseN,moment);
    if(hit.penetration>tolerance*.25f){
        const V3 offset=hit.n*(.9f*(hit.penetration-tolerance*.25f)/(flat?a.invMass+b.invMass:k));
        push(a,flat?V3{}:ra,offset*(-1.f),true);push(b,flat?V3{}:rb,offset,true);
    }
    return impulseN;
}

// Convergence must include changes of friction and face moment. A
// stationary normal alone says nothing about a still-rolling support.
float relax(Body& a,Body& b,ContactRow& row,bool spatial,float h){
    // Locked rotation removes the angular terms of the contact Jacobian.
    // This common case needs neither tensor transforms nor contact arms.
    const auto axis=row.hit.n;
    // An impulse through both centres has no angular Jacobian. This is
    // exact even for spinning frictionless spheres. Flat faces may use the
    // shortcut only at zero spin, no cached couple and no tangential slip.
    const bool smoothBallPair=a.sphere&&b.sphere&&(a.friction==0||b.friction==0);
    const bool rollingPair=spatial&&a.sphere&&b.sphere&&!smoothBallPair;
    const bool centered=(!a.rotate&&!b.rotate)||smoothBallPair||
        (!rollingPair&&a.momentum==V3{}&&b.momentum==V3{}&&row.moment==V3{}&&row.friction==V3{}&&
         (!a.rotate||cross(row.point-a.center,axis)==V3{})&&
         (!b.rotate||cross(row.point-b.center,axis)==V3{})&&
         cross(a.speed-b.speed,axis)==V3{});
    if(centered||rollingPair){
        const auto n=row.hit.n;
        const float k=a.invMass+b.invMass;
        if(k<=0)return 0;
        auto support=[spatial](Body& body,float ny){
            if(body.invMass>0&&ny*(body.gravity==0?(spatial?-1.f:1.f):(body.gravity<0?-1.f:1.f))>.55f)
                body.grounded=true;
        };
        support(a,n.y);support(b,-n.y);
        const float impulse=std::max(-row.normal,(dot(a.speed-b.speed,n)+row.rebound)/k);
        row.normal+=impulse;
        if(a.invMass)a.speed=a.speed+n*(-impulse)*a.invMass;
        if(b.invMass)b.speed=b.speed+n*impulse*b.invMass;
        float delta=std::abs(impulse);
        // Sphere inertia is isotropic. A radial arm yields one scalar
        // effective mass for the entire tangent plane. Keep the equal and
        // opposite linear forces and both friction torques.
        V3 rel=b.speed-a.speed;
        float kt=k;
        float armA=0,armB=0;
        if(rollingPair){
            armA=dot(row.point-a.center,n);
            armB=dot(row.point-b.center,n);
            kt+=armA*armA*a.invInertia.x+armB*armB*b.invInertia.x;
            rel=rel+cross(b.momentum*(armB*b.invInertia.x)-a.momentum*(armA*a.invInertia.x),n);
        }
        const V3 slip=rel-n*dot(rel,n);
        const float length2=dot(slip,slip);
        if(!smoothBallPair&&(length2>1e-12f||row.friction!=V3{})){
            V3 friction=row.friction;
            if(length2>1e-12f)friction=friction+slip*(1.f/kt);
            const float limit=std::sqrt(a.friction*b.friction)*row.normal;
            const float length=magnitude(friction);
            if(length>limit)friction=friction*(limit/length);
            const V3 change=friction-row.friction;
            if(a.invMass)a.speed=a.speed+change*a.invMass;
            if(b.invMass)b.speed=b.speed-change*b.invMass;
            if(rollingPair){
                const V3 torque=cross(n,change);
                if(a.rotate)a.momentum=a.momentum+torque*armA;
                if(b.rotate)b.momentum=b.momentum-torque*armB;
            }
            row.friction=friction;
            delta=std::max(delta,magnitude(change));
        }
        if(row.hit.penetration>tolerance*.25f){
            const auto offset=n*(.9f*(row.hit.penetration-tolerance*.25f)/k);
            if(a.invMass)a.center=a.center-offset*a.invMass;
            if(b.invMass)b.center=b.center+offset*b.invMass;
        }
        return delta*k;
    }
    const V3 friction=row.friction,moment=row.moment;
    const float normal=resolve(a,b,row.hit,row.point,spatial,h,&row);
    const float mass=a.invMass+b.invMass;
    float delta=std::max(std::abs(normal),magnitude(row.friction-friction))*mass;
    if(moment!=row.moment){
        const V3 change=row.moment-moment;
        delta=std::max({delta,magnitude(invI(a,change))*a.radius,magnitude(invI(b,change))*b.radius});
    }
    return delta;
}

struct Constraint {size_t a,b;ContactRow row;};

// Greedy edge colouring uses stable body and row order, independent of the
// available CPU count. A colour can write each dynamic body at most once.
// Static geometry, including shared floors, is strictly read-only. Unusual
// high-degree graphs spill into a serial tail without dropping constraints.
struct ContactPlan {
    static constexpr size_t spill=32;
    static size_t capacityHint(size_t count,size_t bodyCount){
        return count>=bodyCount?count:std::min(bodyCount,count+count/8);
    }
    std::array<size_t,spill+2> ends{};
    std::vector<unsigned> order,mask;
    std::vector<unsigned char> colors;
    size_t groups{};
    void prepare(const std::vector<Body>& bodies,const std::vector<Constraint>& rows,SolverStats& stats){
        groups=0;
        ends.fill(0);
        order.clear();
        if(rows.size()<256)return;
        // Warm-start rows and the full solve often differ by just a few
        // contacts. Only reserve extra space while the island is active.
        const auto hint=capacityHint(rows.size(),bodies.size());
        if(rows.size()>order.capacity())order.reserve(hint);
        if(rows.size()>colors.capacity())colors.reserve(hint);
        mask.assign(bodies.size(),0);
        colors.resize(rows.size());
        for(size_t i=0;i<rows.size();++i){
            auto& t=rows[i];
            unsigned free=~(mask[t.a]|mask[t.b]);
            const auto c=unsigned(std::countr_zero(free));
            if(c<spill){
                const unsigned bit=1u<<c;
                if(bodies[t.a].invMass)mask[t.a]|=bit;
                if(bodies[t.b].invMass)mask[t.b]|=bit;
                groups=std::max(groups,size_t(c+1));
            }
            colors[i]=static_cast<unsigned char>(c);
            ++ends[c+1];
        }
        for(size_t i=1;i<ends.size();++i)ends[i]+=ends[i-1];
        auto cursor=ends;
        order.resize(rows.size());
        for(unsigned i=0;i<rows.size();++i)order[cursor[colors[i]]++]=i;
        stats.colors=std::max(stats.colors,unsigned(groups));
    }
    struct alignas(64) Peak {float delta{},depth{};};
    Peak solve(ContactTeam& team,SolverStats& stats,std::vector<Body>& bodies,
               std::vector<Constraint>& rows,bool spatial,float h,int pass){
        // Warm starts use the same relaxation without re-projecting shapes.
        std::array<Peak,8> local{};
        auto visit=[&](size_t idx,Peak& result){
            auto& item=rows[idx];
            auto& a=bodies[item.a];auto& b=bodies[item.b];
            auto& row=item.row;
            if(pass>0&&pass<6){
                Hit hit;V3 point;
                if(contactBodies(a,b,spatial,hit,point)&&dot(hit.n,row.hit.n)>.995f){
                    row.hit=hit;row.point=point;
                }else row.hit.penetration=0;
            }else if(pass>=6)row.hit.penetration=0;
            result.delta=std::max(result.delta,relax(a,b,row,spatial,h));
            result.depth=std::max(result.depth,row.hit.penetration);
            if(pass==5&&row.hit.penetration>tolerance*3){
                if(a.invMass)a.disturbed=true;
                if(b.invMass)b.disturbed=true;
            }
        };
        if(order.empty()){
            for(size_t i=0;i<rows.size();++i)visit(i,local[0]);
            stats.serialRows+=unsigned(rows.size());
            return local[0];
        }
        for(size_t c=0;c<groups;++c){
            const auto base=ends[c],count=ends[c+1]-base;
            team.run(count,[&](unsigned lane,unsigned total){
                const auto end=base+count*(lane+1)/total;
                for(size_t i=base+count*lane/total;i<end;++i)visit(order[i],local[lane]);
            },stats);
        }
        for(size_t i=ends[spill];i<order.size();++i)visit(order[i],local[0]);
        stats.serialRows+=unsigned(order.size()-ends[spill]);
        Peak peak;
        for(auto x:local){
            peak.delta=std::max(peak.delta,x.delta);
            peak.depth=std::max(peak.depth,x.depth);
        }
        return peak;
    }
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
// Exact normal solve for unbranched, centred face contacts. On a common
// axis the unilateral constraints are ordered velocities. Pool adjacent
// violating groups using their total mass and momentum. A static member is
// a fixed velocity, not a large finite mass. General oblique, restituting
// and branching contacts continue through the iterative solver.
void solveColumns(std::vector<Body>& bodies,std::vector<Constraint>& rows){
    if(rows.size()<2)return;
    constexpr auto none=size_t(-1);
    struct Node {
        size_t below{size_t(-1)},above{size_t(-1)},next{size_t(-1)};
        int axis{-1};
        bool busy{};
        double speed{};
    };
    struct Block {size_t first;double mass,speed;};
    // Each eligible static endpoint owns a separate terminal. Count the
    // possible terminals before appending: otherwise one floor contact
    // reallocates the entire dynamic node array. Bound the guess on dense
    // input and let the vectors grow normally if it is exceeded.
    bool hasBoxes=false;
    size_t terminalHint=0;
    for(const auto& t:rows){
        const auto& a=bodies[t.a];const auto& b=bodies[t.b];
        if(a.sphere||b.sphere||a.geometry||b.geometry||t.row.rebound)continue;
        hasBoxes=true;
        terminalHint+=(a.invMass==0)+(b.invMass==0);
    }
    if(!hasBoxes)return;
    terminalHint=std::min(terminalHint,bodies.size());
    std::vector<Node> nodes;
    nodes.reserve(bodies.size()+terminalHint);
    nodes.resize(bodies.size());
    std::vector<size_t> terminals;
    terminals.reserve(terminalHint);
    auto index=[&](size_t i){return i<bodies.size()?i:terminals[i-bodies.size()];};
    auto endNode=[&](size_t i){
        if(bodies[i].invMass)return i;
        terminals.push_back(i);
        nodes.emplace_back();
        return nodes.size()-1;
    };
    auto vertical=[&](const Body& body,const ContactRow& row){
        if(body.invMass==0)return true;
        const auto off=cross(row.point-body.center,row.hit.n);
        return !body.activeDrive&&!body.driven&&dot(off,off)<1e-12f&&
               dot(body.momentum,body.momentum)<1e-12f;
    };
    auto axisOf=[](V3 n){
        for(int axis=0;axis<3;++axis)if(std::abs(dot(n,directions[axis]))==1.f&&
            magnitude(cross(n,directions[axis]))<1e-7f)return axis;
        return -1;
    };
    for(size_t k=0;k<rows.size();++k){
        auto& t=rows[k];auto& a=bodies[t.a];auto& b=bodies[t.b];
        auto& x=nodes[t.a];auto& y=nodes[t.b];
        const int axis=axisOf(t.row.hit.n);
        if(axis<0||t.row.rebound||a.geometry||b.geometry||a.sphere||b.sphere||
           !vertical(a,t.row)||!vertical(b,t.row)){
            x.busy=y.busy=true;continue;
        }
        const bool up=dot(t.row.hit.n,directions[axis])>0;
        auto assign=[&](size_t i,bool lower){
            auto& node=nodes[i];
            auto& edge=lower?node.above:node.below;
            if(edge!=none||(node.axis>=0&&node.axis!=axis))node.busy=true;
            node.axis=axis;edge=k;
        };
        const auto ia=endNode(t.a),ib=endNode(t.b);
        assign(ia,up);assign(ib,!up);
        nodes[up?ia:ib].next=up?ib:ia;
    }
    std::vector<size_t> chain;
    std::vector<Block> blocks;
    const auto initialDepth=std::min<size_t>(16,rows.size()+1);
    chain.reserve(initialDepth);
    blocks.reserve(initialDepth);
    for(size_t start=0;start<nodes.size();++start){
        const auto& head=nodes[start];
        if(head.busy||head.below!=none||head.above==none)continue;
        chain.clear();blocks.clear();
        const V3 axis=directions[head.axis];
        bool sound=true;
        for(auto i=start;;){
            auto& node=nodes[i];
            if(node.busy||chain.size()>=bodies.size()){sound=false;break;}
            const auto& body=bodies[index(i)];
            // Undo impulses already carried by these rows to recover free
            // velocities. The final correction is applied as a delta.
            const double fromBelow=node.below==none?0:rows[node.below].row.normal;
            const double fromAbove=node.above==none?0:rows[node.above].row.normal;
            node.speed=dot(body.speed,axis)+(fromAbove-fromBelow)*body.invMass;
            Block block{chain.size(),body.invMass?1./body.invMass:0.,node.speed};
            while(!blocks.empty()&&blocks.back().speed>block.speed){
                const auto prev=blocks.back();blocks.pop_back();
                block.first=prev.first;
                if(!prev.mass||!block.mass){
                    if(!prev.mass)block.speed=prev.speed;
                    block.mass=0;
                }else{
                    block.speed=(prev.mass*prev.speed+block.mass*block.speed)/(prev.mass+block.mass);
                    block.mass+=prev.mass;
                }
            }
            blocks.push_back(block);chain.push_back(i);
            if(node.above==none)break;
            i=node.next;
        }
        if(!sound||chain.size()<3)continue;
        // Recover each compressive impulse from the momentum change of
        // its free side. Traverse away from the unconstrained end.
        bool reverse=!bodies[index(chain.front())].invMass;
        if(reverse&&!bodies[index(chain.back())].invMass)continue;
        bool interiorFixed=false;
        for(size_t k=1;k+1<chain.size();++k)if(!bodies[index(chain[k])].invMass)interiorFixed=true;
        if(interiorFixed)continue;
        double force=0;
        size_t group=reverse?blocks.size()-1:0;
        for(size_t j=0;j+1<chain.size();++j){
            const auto k=reverse?chain.size()-1-j:j;
            if(reverse){if(k<blocks[group].first)--group;}
            else if(group+1<blocks.size()&&k>=blocks[group+1].first)++group;
            const auto i=chain[k];
            const auto& node=nodes[i];
            force+=(reverse?1.:-1.)*(blocks[group].speed-node.speed)/bodies[i].invMass;
            auto& row=rows[reverse?node.below:node.above];
            const auto load=float(std::max(0.,force));
            const V3 delta=row.row.hit.n*(load-row.row.normal);
            auto& a=bodies[row.a];auto& b=bodies[row.b];
            a.speed=a.speed-delta*a.invMass;b.speed=b.speed+delta*b.invMass;
            row.row.normal=load;
        }
    }
}

// A compound can have multiple simultaneous impacts. Store the pre-impact
// rebound and accumulate impulses for each point, so updating one support
// can reduce an earlier impulse without ever producing an attractive force.
float resolveImpact(Body& a,Body& b,const Hit& hit,V3 point,bool spatial,float dt){
    if(partCount(a)==1&&partCount(b)==1)return resolve(a,b,hit,point,spatial,dt);
    std::vector<ContactRow> rows;
    const float rest=std::max(std::abs(a.gravity),std::abs(b.gravity))*dt*1.5f;
    childContacts(a,b,spatial,[&](const Hit& pair,V3 p){
        const float closing=dot(speedAt(a,p-a.center)-speedAt(b,p-b.center),pair.n);
        const float rebound=closing>rest?closing*std::max(a.bounce,b.bounce):0;
        rows.push_back({{pair.n,0},p,{},rebound,0});
    });
    if(rows.size()<2)return resolve(a,b,hit,point,spatial,dt);
    for(int iteration=0;iteration<10;++iteration)
        for(auto& row:rows)resolve(a,b,row.hit,row.point,spatial,dt,&row);
    float total=0;
    for(auto& row:rows)total+=row.normal;
    return total;
}

// Rope obstacles are the actual static convex collision shapes. An open
// segment may run along a face or end on an edge. Only entry into the
// interior requires a new support point.
using detail::CablePin;
bool cableBounds(const Body& shape,V3 a,V3 b){
    const V3 delta=absolute((a-shape.center)+(b-shape.center));
    const V3 span=absolute(a-b)+shape.bounds*2.f;
    return delta.x<=span.x+tolerance&&delta.y<=span.y+tolerance&&delta.z<=span.z+tolerance;
}
bool cutsCable(const Body& shape,V3 from,V3 to,bool spatial){
    if(!cableBounds(shape,from,to))return false;
    float enter=0,leave=1;
    const float margin=std::min(tolerance,shape.radius*.02f);
    const V3 a=from-shape.center,b=to-shape.center;
    auto plane=[&](V3 n,float h){
        const float x=dot(a,n)-h+margin,y=dot(b,n)-h+margin;
        if(x>=0&&y>=0)return false;
        if(x>=0)enter=std::max(enter,x/(x-y));
        if(y>=0)leave=std::min(leave,x/(x-y));
        return enter<leave;
    };
    if(shape.hull){
        for(const auto& f:shape.hull->faces)
            if(!plane(rotateBy(shape.orientation,f.n),f.h))return false;
    }else for(int i=0;i<(spatial?3:2);++i){
        const float h=halfSize(shape,i);
        if(!plane(shape.axes[i],h)||!plane(shape.axes[i]*(-1.f),h))return false;
    }
    return true;
}

// A frictionless strand can slide along the edge of a 3D obstacle. Unfold
// the two radial distances into a plane and intersect their chord with the
// edge, then clamp that intersection to the physical endpoints.
V3 slideCable(V3 a,V3 b,V3 u,V3 v){
    const float length=magnitude(v-u);
    if(length<1e-6f)return u;
    const V3 axis=(v-u)*(1.f/length);
    const float x=dot(a-u,axis),y=dot(b-u,axis);
    const float r=magnitude(a-u-axis*x),s=magnitude(b-u-axis*y);
    const float t=r+s>1e-7f?(x*s+y*r)/(r+s):.5f*(x+y);
    return u+axis*std::clamp(t,0.f,length);
}

struct RopeBlock {
    const Body* owner{};
    std::size_t part{};
    Body shape;
};
struct RopePath {
    const std::vector<Body>& bodies;
    const Joint& joint;
    bool spatial;
    V3 start,goal;
    bool blocked(V3 a,V3 b,RopeBlock* obstacle=nullptr)const{
        for(auto& body:bodies){
            if(body.mode!=0||body.id==joint.owner||body.id==joint.target||body.sphere||
               !cableBounds(body,a,b))continue;
            for(std::size_t k=0;k<partCount(body);++k){
                const Body shape=child(body,k);
                if(shape.sphere||!cutsCable(shape,a,b,spatial))continue;
                // A world hook can be embedded in a support instead of being
                // attached to its body. Such a support has no exterior route.
                if(cutsCable(shape,start,start,spatial)||cutsCable(shape,goal,goal,spatial))continue;
                if(obstacle)*obstacle={&body,k,shape};
                return true;
            }
        }
        return false;
    }
    bool clear(const std::vector<CablePin>& pins,RopeBlock* obstacle=nullptr)const{
        V3 p=start;
        for(auto& pin:pins){
            if(blocked(p,pin.point,obstacle))return false;
            p=pin.point;
        }
        return !blocked(p,goal,obstacle);
    }
    void tighten(std::vector<CablePin>& pins)const{
        // Retain the side of each obstacle on which the strand arrived. Drop
        // a support as soon as its neighbours can see each other directly.
        for(std::size_t i=0;i<pins.size();){
            const V3 prev=i?pins[i-1].point:start,next=i+1<pins.size()?pins[i+1].point:goal;
            if(!blocked(prev,next)){
                pins.erase(pins.begin()+std::ptrdiff_t(i));
                if(i)--i;
            }else ++i;
        }
        if(!spatial)return;
        for(int pass=0;pass<4;++pass){
            bool changed=false;
            for(std::size_t k=0;k<pins.size();++k){
                const auto i=pass%2?pins.size()-k-1:k;
                auto& p=pins[i];
                if(p.edgeA==p.edgeB)continue;
                const V3 prev=i?pins[i-1].point:start,next=i+1<pins.size()?pins[i+1].point:goal;
                const V3 q=slideCable(prev,next,p.edgeA,p.edgeB);
                if(magnitude(q-p.point)>1e-5f&&!blocked(prev,q)&&!blocked(q,next)){
                    p.point=q;changed=true;
                }
            }
            if(!changed)break;
        }
    }
    // Search only the obstacles introduced by the path. Blocks elsewhere in
    // the level never add nodes. Each candidate is a real vertex or edge.
    bool detour(const std::vector<RopeBlock>& active,std::vector<CablePin>& out)const{
        std::vector<CablePin> nodes(2);
        nodes[0].point=start;nodes[1].point=goal;
        for(auto& block:active){
            const auto& source=*block.owner;
            const auto& shape=block.shape;
            const auto first=nodes.size();
            auto add=[&](V3 a,V3 b){
                const V3 p=slideCable(start,goal,a,b);
                for(std::size_t k=first;k<nodes.size();++k)
                    if(magnitude(nodes[k].point-p)<1e-6f)return;
                nodes.push_back({source.id,a,b,p,source.center,source.angles,source.half,source.geometry});
            };
            if(shape.hull){
                auto vertex=[&](unsigned i){return shape.center+rotateBy(shape.orientation,shape.hull->points[i]);};
                if(spatial)for(auto [i,j]:shape.hull->edges)add(vertex(i),vertex(j));
                for(auto [i,j]:shape.hull->edges){add(vertex(i),vertex(i));add(vertex(j),vertex(j));}
            }else{
                const int count=spatial?8:4;
                auto corner=[&](int index){
                    V3 p=shape.center;
                    for(int d=0;d<(spatial?3:2);++d)
                        p=p+shape.axes[d]*(halfSize(shape,d)*((index&(1<<d))?1.f:-1.f));
                    return p;
                };
                if(spatial)for(int k=0;k<count;++k)for(int bit:{1,2,4})
                    if(!(k&bit))add(corner(k),corner(k|bit));
                for(int k=0;k<count;++k)add(corner(k),corner(k));
            }
            if(nodes.size()>384)return false;
        }
        const auto count=nodes.size();
        std::vector<float> cost(count,1e30f);
        std::vector<std::size_t> parent(count,count);
        std::vector<bool> used(count);
        cost[0]=0;
        for(std::size_t pass=0;pass<count;++pass){
            std::size_t i=count;
            for(std::size_t k=0;k<count;++k)
                if(!used[k]&&(i==count||cost[k]<cost[i]))i=k;
            if(i==count||cost[i]>=1e30f)return false;
            if(i==1)break;
            used[i]=true;
            for(std::size_t j=1;j<count;++j)if(!used[j]){
                const V3 a=nodes[i].point,b=nodes[j].point;
                const float d=cost[i]+magnitude(b-a);
                if(d>=cost[j])continue;
                bool visible=true;
                for(auto& block:active)if(cutsCable(block.shape,a,b,spatial)){
                    visible=false;break;
                }
                if(visible){cost[j]=d;parent[j]=i;}
            }
        }
        out.clear();
        for(auto k=parent[1];k!=0;k=parent[k]){
            if(k>=count||out.size()>=32)return false;
            out.push_back(nodes[k]);
        }
        std::reverse(out.begin(),out.end());
        return !out.empty();
    }
    bool route(std::vector<CablePin>& pins)const{
        RopeBlock obstacle;
        if(!blocked(start,goal,&obstacle)){pins.clear();return true;}
        if(!pins.empty()){
            bool unchanged=true;
            for(auto& pin:pins){
                const auto* b=lookup(bodies,pin.support);
                if(!b||b->mode!=0||b->center!=pin.center||b->angles!=pin.angles||
                   b->half!=pin.half||b->geometry!=pin.geometry){unchanged=false;break;}
            }
            if(unchanged){
                tighten(pins);
                if(clear(pins))return true;
            }
        }
        std::vector<RopeBlock> active;
        // Validate the new path against the entire level. Newly encountered
        // blocks join the next search, including adjacent compound parts.
        for(int retry=0;retry<16;++retry){
            active.push_back(obstacle);
            if(!detour(active,pins))break;
            if(clear(pins,&obstacle)){tighten(pins);return true;}
        }
        pins.clear();
        return false;
    }
};

V3 cableEnd(const Body& b,V3 local){return b.center+rotateBy(b.orientation,local);}
float cableLength(const Joint& j,V3 a,V3 b){
    float distance=0;
    for(auto& p:j.pins){distance+=magnitude(a-p.point);a=p.point;}
    return distance+magnitude(b-a);
}
bool routeCable(Joint& j,const Body& a,const Body& b,const std::vector<Body>& bodies,bool spatial){
    if(!j.wrap||!j.attached){j.pins.clear();return true;}
    return RopePath{bodies,j,spatial,cableEnd(a,j.localA),cableEnd(b,j.localB)}.route(j.pins);
}

Joint bindJoint(const Component& c,const Body& a,const Body& b,bool spatial){
    Joint j;
    j.owner=a.id;j.target=b.id;
    j.kind=int(field(c,"kind",0,0,5));
    j.stiffness=field(c,"stiffness",j.kind==5?0.f:60.f,0,1e6f);
    j.damping=field(c,"damping",6,0,1e5f);
    j.collide=c.value("collide")!=0;
    if(j.kind==5){
        j.wrap=c.value("wrap")!=0;
        j.winch=c.value("winch")!=0;
        if(j.winch){
            j.attached=c.value("attached",1)!=0;
            j.minLength=field(c,"minLength",.1f,0,1e6f);
            j.maxLength=field(c,"maxLength",100,j.minLength,1e6f);
            j.reel=field(c,"reel",2,0,1e6f);
            j.pull=field(c,"pull",0,0,1e6f);
            j.action=j.attached?field(c,"auto",0,-1,1):0;
        }
    }
    j.localA={float(c.value("ax")),float(c.value("ay")),spatial?float(c.value("az")):0};
    j.localB={float(c.value("bx")),float(c.value("by")),spatial?float(c.value("bz")):0};
    j.length=field(c,"length",0,0,1e6f);
    if(j.length==0)j.length=magnitude((a.center+rotateBy(a.orientation,j.localA))-
                                      (b.center+rotateBy(b.orientation,j.localB)));
    const int axis=spatial?int(field(c,"axis",2,0,2)):2;
    const V3 n=directions[axis],ref=directions[(axis+1)%3];
    j.axisA=rotateBy(conjugate(a.orientation),n);j.axisB=rotateBy(conjugate(b.orientation),n);
    j.refA=rotateBy(conjugate(a.orientation),ref);j.refB=rotateBy(conjugate(b.orientation),ref);
    j.relative=mul(conjugate(b.orientation),a.orientation);
    j.limit=c.value("limit")!=0;
    j.low=field(c,"min",-90,-180,180)*deg;
    j.high=field(c,"max",90,-180,180)*deg;
    if(j.high<j.low)std::swap(j.low,j.high);
    j.motorSpeed=field(c,"motor",0,-9000,9000)*deg;
    j.torque=field(c,"torque",0,0,1e6f);
    return j;
}
// The cached values are physical impulses applied to the owner. They move
// with the simulation snapshot, never global ID tables or body addresses.
void warmJoint(Joint& j,Body& a,Body& b,float dt){
    const auto previous=j.anchorImpulse,angular=j.angularImpulse;
    j.anchorImpulse={};j.angularImpulse={};
    // Rebuild wrapped cable directions after routing. Actuated motors and
    // winches have a new force budget each substep, never an inherited one.
    if(j.kind==4||(j.kind==5&&(j.stiffness>0||j.winch||j.wrap))||j.torque>0)return;
    const auto ra=rotateBy(a.orientation,j.localA),rb=rotateBy(b.orientation,j.localB);
    const V3 gap=(a.center+ra)-(b.center+rb);
    const float ratio=j.previousStep>0?dt/j.previousStep:0;
    const auto delta=gap-j.priorGap;
    j.previousStep=dt;j.priorGap=gap;
    if(ratio<.5f||ratio>2.f||dot(delta,delta)>.0025f||!valid(previous)||!valid(angular))return;
    V3 impulse=previous*ratio;
    if(j.kind==1||j.kind==5){
        const float len=magnitude(gap);
        if(len<1e-6f||(j.kind==5&&len+tolerance<j.length))return;
        const V3 axis=gap*(1.f/len);
        impulse=axis*dot(impulse,axis);
        if(j.kind==5){
            j.axialImpulse=std::max(0.f,-dot(impulse,axis));
            impulse=axis*(-j.axialImpulse);
        }
    }
    j.anchorImpulse=impulse;j.angularImpulse=angular*ratio;
    push(a,ra,impulse);push(b,rb,impulse*(-1.f));
    angularPush(a,j.angularImpulse,false);angularPush(b,j.angularImpulse*(-1.f),false);
}

// K = (1/ma + 1/mb) I - [ra] Ia^-1 [ra] - [rb] Ib^-1 [rb].
// Off-centre anchors couple all three axes. Solving scalar rows one by one
// leaks velocity along a long lever. Solve the symmetric block as LDL^T,
// adding the translational term in double precision before elimination.
V3 anchorCorrection(const Body& a,const Body& b,V3 ra,V3 rb,V3 error,bool spatial){
    const double mass=double(a.invMass)+b.invMass;
    if(!a.rotate&&!b.rotate)return error*(1.f/float(mass));
    auto column=[&](V3 axis){
        return cross(invI(a,cross(ra,axis)),ra)+cross(invI(b,cross(rb,axis)),rb);
    };
    const auto x=column(directions[0]),y=column(directions[1]);
    const double xx=mass+x.x,yx=x.y/xx,yy=mass+y.y-yx*x.y;
    auto directional=[&]{
        // A near-singular inertia ratio still permits a safe correction
        // along the error direction without dividing by an unstable pivot.
        const V3 axis=normalized(error);
        return error*(1.f/(effective(a,ra,axis)+effective(b,rb,axis)));
    };
    if(!(yy>0))return directional();
    const double u=error.x,v=error.y-yx*u;
    double zx=0,zy=0,z=0;
    if(spatial){
        zx=x.z/xx;
        const double yz=y.z-zx*x.y;
        zy=yz/yy;
        const double zz=mass+column(directions[2]).z-zx*x.z-zy*yz;
        if(!(zz>0))return directional();
        z=(error.z-zx*u-zy*v)/zz;
    }
    const double dy=v/yy-zy*z;
    const V3 result{float(u/xx-yx*dy-zx*z),float(dy),float(z)};
    return valid(result)?result:directional();
}
void solveJoint(Joint& j,Body& a,Body& b,bool spatial,float dt,bool project){
    if(j.kind==4||j.kind==5){
        const bool rope=j.kind==5,hard=rope&&j.stiffness==0;
        const bool limited=j.winch&&j.pull>0;
        // A limited motor may stall under load. Position projection would
        // bypass the force cap and move a heavy payload without an impulse.
        if(!j.attached||(project&&(!hard||limited)))return;
        const V3 ra=rotateBy(a.orientation,j.localA),rb=rotateBy(b.orientation,j.localB);
        const V3 from=a.center+ra,to=b.center+rb;
        const float length=cableLength(j,from,to),stretch=length-j.length;
        // Derivatives of the full polyline length at the two hooks. In a
        // bend each body feels the same tension along its own end segment.
        V3 na=normalized(from-(j.pins.empty()?to:j.pins.front().point));
        if(dot(na,na)==0)na=directions[0];
        const V3 nb=j.pins.empty()?na*(-1.f):normalized(to-j.pins.back().point);
        const float k=effective(a,ra,na)+effective(b,rb,nb);
        if(k<=0)return;
        float force=0;
        if(project){
            if(stretch<=0)return;
            force=.8f*stretch/k;
        }else{
            const float speed=dot(speedAt(a,ra),na)+dot(speedAt(b,rb),nb);
            if(hard){
                // Leave inward motion entirely free. Reel motion gives an
                // inward target speed only once the slack is exhausted.
                const float bias=j.winch?std::min(stretch/dt,std::max(.1f,j.reel)):
                                         std::min(0.f,stretch/dt);
                // Retract any excess from earlier iterations while never
                // letting a slack rope push its endpoints apart.
                force=std::max(-j.axialImpulse,(speed+bias)/k);
            }else{
                if(rope&&stretch<0)return;
                // Implicit damped Hooke row, solved incrementally so a
                // constraint chain does not apply the spring once per pass.
                const float softness=j.damping+dt*j.stiffness;
                if(softness<=0)return;
                const float gamma=1.f/(dt*softness);
                force=(speed+stretch*j.stiffness/softness-gamma*j.axialImpulse)/(k+gamma);
                if(rope)force=std::max(force,-j.axialImpulse);
            }
            if(limited)force=std::min(force,std::max(0.f,j.pull*dt-j.axialImpulse));
            j.axialImpulse+=force;
            if(hard)j.anchorImpulse=na*(-j.axialImpulse);
        }
        push(a,ra,na*(-force),project);push(b,rb,nb*(-force),project);
        return;
    }
    // Target zero is an immovable frame with the identity pose.
    const V3 ra=rotateBy(a.orientation,j.localA),rb=rotateBy(b.orientation,j.localB);
    const V3 gap=(a.center+ra)-(b.center+rb);
    const V3 relative=project?gap*.78f:speedAt(a,ra)-speedAt(b,rb);
    V3 correction;
    if(j.kind==1&&j.length>1e-6f){
        const float len=magnitude(gap);
        const V3 n=len<1e-6f?directions[0]:gap*(1.f/len);
        const float inv=effective(a,ra,n)+effective(b,rb,n);
        correction=n*((dot(relative,n)-(project?.78f*j.length:0))/inv);
    }else correction=anchorCorrection(a,b,ra,rb,relative,spatial);
    if(!project)j.anchorImpulse=j.anchorImpulse-correction;
    push(a,ra,correction*(-1.f),project);push(b,rb,correction,project);
    if(j.kind==1||j.kind==2)return;
    auto angular=[&](V3 n,float error,bool motor,bool bilateral=true){
        const float inv=dot(n,invI(a,n)+invI(b,n));
        if(inv<1e-15f)return;
        float impulse=-error/inv;
        if(motor){
            const float cap=j.torque*dt;
            const float next=std::clamp(j.motorImpulse+impulse,-cap,cap);
            impulse=next-j.motorImpulse;j.motorImpulse=next;
        }
        if(!project&&!motor&&bilateral)j.angularImpulse=j.angularImpulse+n*impulse;
        angularPush(a,n*impulse,project);
        angularPush(b,n*(-impulse),project);
        if(project&&impulse!=0){
            // An angular correction also moves both anchor points. Restore
            // coincidence without projecting through the inertia tensor again
            // (that would undo the angular limit). Keep the centre of mass.
            const V3 drift=(a.center+rotateBy(a.orientation,j.localA))-
                           (b.center+rotateBy(b.orientation,j.localB));
            const V3 shift=drift*(1.f/(a.invMass+b.invMass));
            a.center=a.center-shift*a.invMass;b.center=b.center+shift*b.invMass;
        }
    };
    if(j.kind==3){
        const V3 error=rotationVector(mul(a.orientation,conjugate(mul(b.orientation,j.relative))));
        for(const auto& n:directions)angular(n,dot(project?error*.68f:omegaOf(a)-omegaOf(b),n),false);
        return;
    }
    // Hinge constraints remove two swing axes. Twist is measured from the
    // authored pose even when the target itself rotates in world space.
    const V3 axis=rotateBy(b.orientation,j.axisB),ref=rotateBy(b.orientation,j.refB);
    if(spatial){
        const V3 ownAxis=rotateBy(a.orientation,j.axisA);
        V3 swing=cross(axis,ownAxis);
        if(project&&dot(axis,ownAxis)<0){
            // A cross product alone vanishes at 180 degrees. Select the
            // authored reference as a deterministic escape direction.
            const float len=magnitude(swing);
            swing=len<1e-6f?ref:swing*(std::atan2(len,dot(axis,ownAxis))/len);
        }
        for(const auto& n:{ref,cross(axis,ref)})
            angular(n,dot(project?swing*.73f:omegaOf(a)-omegaOf(b),n),false);
    }
    const V3 u=rotateBy(a.orientation,j.refA);
    const float angle=std::atan2(dot(axis,cross(ref,u)),dot(ref,u));
    if(!project&&j.torque>0){
        float desired=j.motorSpeed;
        if(j.limit)desired=std::clamp(desired,(j.low-angle)/dt,(j.high-angle)/dt);
        angular(axis,dot(omegaOf(a)-omegaOf(b),axis)-desired,true);
    }
    if(j.limit){
        if(project)angular(axis,.8f*(angle-std::clamp(angle,j.low,j.high)),false);
        else{
            const float speed=dot(omegaOf(a)-omegaOf(b),axis);
            const float safe=std::clamp(speed,std::min(0.f,(j.low-angle)/dt),std::max(0.f,(j.high-angle)/dt));
            if(safe!=speed)angular(axis,speed-safe,false,false);
        }
    }
}
// Return the earliest time in [0,1] with |origin + velocity*t| <= radius.
// Use double precision and the stable small-root form for long, fast casts.
bool firstRoot(const double origin[3],const double velocity[3],double radius,
               double lo,double hi,float& t){
    double a=0,b=0,c=-radius*radius;
    for(int i=0;i<3;++i){
        a+=velocity[i]*velocity[i];b+=origin[i]*velocity[i];c+=origin[i]*origin[i];
    }
    if((a*lo+2*b)*lo+c<=0){t=float(lo);return true;}
    const double disc=b*b-a*c;
    if(a<=1e-20||disc<0||b>=0)return false;
    const double root=c/(-b+std::sqrt(disc));
    if(root<lo-1e-9||root>hi+1e-9)return false;
    t=float(std::clamp(root,lo,hi));return true;
}
// Bound the angular travel of the midpoint integrator, not just the current
// speed of a spinning corner. Its intermediate orientation is a turn about
// omega(0), so deviation from principal-axis rotation is proportional to
// |omega(0) x L|. The extra term vanishes for planar/principal-axis spin.
float rateBound(const Body& b,float h){
    if(!b.rotate||b.sphere)return 0;
    const V3 omega=omegaOf(b);
    const float speed=magnitude(omega);
    const auto& k=b.invInertia;
    const float drift=.5f*h*std::max({k.x,k.y,k.z})*magnitude(cross(omega,b.momentum));
    return speed+drift*(2+.5f*h*speed);
}
bool sphereCast(const Body& a,const Body& b,bool spatial,float h,float& t,V3& normal){
    // CCD uses relative motion, including an approaching dynamic obstacle.
    const V3 delta=a.center-b.center,travel=(a.speed-b.speed)*h;
    const V3 span=absolute(delta),motion=absolute(travel);
    const float turnSpeed=rateBound(b,h);
    const float reach=turnSpeed>0?magnitude(b.half):0;
    const V3 bounds=turnSpeed>0?V3{reach,reach,reach}:b.bounds;
    if(span.x>motion.x+bounds.x+a.radius+tolerance||span.y>motion.y+bounds.y+a.radius+tolerance||
       span.z>motion.z+bounds.z+a.radius+tolerance)return false;
    const bool sensor=a.mode==2||b.mode==2;
    Hit hit;
    if(intersect(a,b,spatial,hit)){
        t=0;normal=hit.n;
        const V3 p=contactPoint(a,b,hit);
        return sensor||dot(speedAt(a,p-a.center)-speedAt(b,p-b.center),normal)>1e-4f;
    }
    if(b.sphere){
        const double p[3]={delta.x,delta.y,delta.z},v[3]={travel.x,travel.y,travel.z};
        if(!firstRoot(p,v,double(a.radius)+b.radius,0,1,t))return false;
        V3 d=delta+travel*t;
        normal=d*(-1.f/std::max(magnitude(d),1e-10f));
        return true;
    }
    if(turnSpeed>1e-6f){
        // Rotating targets use conservative advancement with a bound on the
        // fastest corner's speed. Use the same orientation integrator as step().
        const float bound=magnitude(travel)+turnSpeed*reach*h;
        if(bound<=0)return false;
        t=0;
        for(int pass=0;pass<40&&t<=1;++pass){
            Body box=b;integrate(box,h*t);
            const V3 local=delta+travel*t;
            V3 d{};
            for(int i=0;i<(spatial?3:2);++i){
                const float v=dot(local,box.axes[i]),r=halfSize(box,i);
                d=d+box.axes[i]*(v-std::clamp(v,-r,r));
            }
            const float distance=magnitude(d);
            if(distance<=a.radius+1e-5f){
                normal=distance>1e-8f?d*(-1.f/distance):V3{1,0,0};return true;
            }
            t+=(distance-a.radius)/bound;
        }
        return false;
    }
    // Exact swept sphere versus a translating OBB. Slab crossings partition
    // the trajectory into face, edge and corner regions. In each region the
    // squared distance to the box is a quadratic, even at a rounded corner.
    const int count=spatial?3:2;
    double u[3]{},v[3]{},half[3]{},cuts[8]={0,1};
    int n=2;
    for(int i=0;i<count;++i){
        u[i]=dot(delta,b.axes[i]);v[i]=dot(travel,b.axes[i]);half[i]=halfSize(b,i);
        if(std::abs(v[i])<1e-12)continue;
        for(double k:{-half[i],half[i]}){
            const double when=(k-u[i])/v[i];
            if(when>0&&when<1)cuts[n++]=when;
        }
    }
    std::sort(cuts,cuts+n);
    for(int k=1;k<n;++k){
        if(cuts[k]<=cuts[k-1])continue;
        const double mid=.5*(cuts[k]+cuts[k-1]);
        double p[3]{},d[3]{};
        for(int i=0;i<count;++i){
            const double x=u[i]+v[i]*mid;
            if(std::abs(x)<=half[i])continue;
            p[i]=u[i]-std::copysign(half[i],x);d[i]=v[i];
        }
        if(!firstRoot(p,d,a.radius,cuts[k-1],cuts[k],t))continue;
        V3 q{};
        for(int i=0;i<count;++i){
            const double x=u[i]+v[i]*t;
            q=q+b.axes[i]*float(x-std::clamp(x,-half[i],half[i]));
        }
        const float len=magnitude(q);
        if(len<=1e-10f)continue;
        normal=q*(-1.f/len);
        return true;
    }
    return false;
}
// For constant orientations the exact swept SAT is the intersection of the
// time intervals in which each projected pair overlaps. This also handles a
// moving target, thin oblique walls and edge-edge contact in a single cast.
bool linearBoxes(const Body& a,const Body& b,bool spatial,V3 relative,float& t,V3& normal){
    const V3 delta=b.center-a.center;
    double begin=0,end=1;
    auto interval=[&](V3 n){
        const double d=dot(delta,n),v=dot(relative,n);
        const double r=double(extent(a,n))+extent(b,n);
        if(std::abs(v)<1e-12)return std::abs(d)<=r;
        double lo=(-r-d)/v,hi=(r-d)/v;
        if(lo>hi)std::swap(lo,hi);
        if(lo>begin){
            begin=lo;
            normal=n*(v>0?-1.f:1.f);
        }
        end=std::min(end,hi);
        return begin<=end;
    };
    if(!boxAxes(a,b,spatial,interval))return false;
    t=float(begin);
    return begin>0&&begin<=1;
}

bool rotatingBoxes(const Body& a,const Body& b,bool spatial,V3 relative,float h,
                   float rateA,float rateB,float& t,V3& normal){
    // Re-evaluate SAT at the exact pose of each candidate time. A separating
    // plane fixed in world space cannot be crossed until its gap is consumed
    // by the relative translation plus both shapes' angular support motion.
    // No overlap with an inflated box or bounding sphere constitutes a hit.
    const float spin=h*(rateA*magnitude(a.half)+rateB*magnitude(b.half));
    float time=0;
    for(int pass=0;pass<72;++pass){
        Body x=a,y=b;
        integrate(x,h*time);integrate(y,h*time);
        const V3 delta=y.center-x.center;
        float highest=-1e9f,advance=0;
        auto plane=[&](V3 axis){
            const float d=dot(delta,axis);
            const float gap=std::abs(d)-extent(x,axis)-extent(y,axis);
            const V3 n=axis*(d<0?-1.f:1.f);
            if(gap>highest){highest=gap;normal=n;}
            if(gap<=0)return true;
            const float closing=spin-dot(relative,n);
            // Even the fastest-moving corners cannot reach this plane.
            if(closing<=0||gap>closing*(1-time)+1e-5f)return false;
            advance=std::max(advance,gap/closing);
            return true;
        };
        if(!boxAxes(x,y,spatial,plane))return false;
        if(highest<=1e-5f){
            t=time;
            return true;
        }
        if(time>=1||advance<=0)return false;
        const float next=std::min(1.f,time+advance);
        if(next<=time)return false;
        time=next;
    }
    return false;
}
bool sweep(const Body& a,const Body& b,bool spatial,float h,float& t,V3& normal){
    if(a.sphere)return sphereCast(a,b,spatial,h,t,normal);
    if(b.sphere){
        // Either participant may request CCD, including a moving box striking
        // a spherical trigger or a ball whose own CCD is switched off.
        if(!sphereCast(b,a,spatial,h,t,normal))return false;
        normal=normal*(-1.f);
        return true;
    }
    const V3 relative=(b.speed-a.speed)*h;
    const float rateA=rateBound(a,h),rateB=rateBound(b,h);
    auto expanded=[](const Body& body,float rate){
        if(rate==0)return body.bounds;
        const float r=magnitude(body.half);
        return V3{r,r,r};
    };
    const V3 span=absolute(b.center-a.center);
    const V3 reach=absolute(relative)+expanded(a,rateA)+expanded(b,rateB);
    if(span.x>reach.x+tolerance||span.y>reach.y+tolerance||span.z>reach.z+tolerance)return false;
    Hit hit;
    if(intersect(a,b,spatial,hit)){
        t=0;normal=hit.n;
        const V3 p=contactPoint(a,b,hit);
        return b.mode==2||dot(speedAt(a,p-a.center)-speedAt(b,p-b.center),normal)>1e-4f;
    }
    if(rateA==0&&rateB==0)return linearBoxes(a,b,spatial,relative,t,normal);
    return rotatingBoxes(a,b,spatial,relative,h,rateA,rateB,t,normal);
}
bool sweepBodies(const Body& a,const Body& b,bool spatial,float h,float& best,V3& normal,V3& point){
    if(!a.geometry&&!b.geometry){
        if(!sweep(a,b,spatial,h,best,normal))return false;
        Body x=a,y=b;integrate(x,best*h);integrate(y,best*h);
        point=contactPoint(x,y,Hit{normal,0});return true;
    }
    const V3 travel=(b.speed-a.speed)*h;
    const float spin=h*(rateBound(a,h)*magnitude(a.half)+rateBound(b,h)*magnitude(b.half));
    const V3 gap=absolute(b.center-a.center),reach=a.bounds+b.bounds+absolute(travel);
    if(gap.x>reach.x+spin+tolerance||gap.y>reach.y+spin+tolerance||gap.z>reach.z+spin+tolerance)return false;
    best=2;
    for(std::size_t i=0;i<partCount(a);++i)for(std::size_t j=0;j<partCount(b);++j){
        // Every test evaluates child positions from the same parent pose. A
        // rotating offset part follows an arc, not the chord of its motion.
        float t=0;
        for(int pass=0;pass<72&&t<best&&t<=1;++pass){
            Body x=a,y=b;
            integrate(x,t*h);integrate(y,t*h);
            const Body pa=child(x,i),pb=child(y,j);
            if(spin==0&&!pa.hull&&!pb.hull){
                V3 n;
                if(sweep(pa,pb,spatial,h,t,n)&&t<best){
                    best=t;normal=n;
                    integrate(x,t*h);integrate(y,t*h);
                    point=contactPoint(child(x,i),child(y,j),Hit{n,0});
                }
                break;
            }
            Hit hit;float advance=0;
            if(!featureTest(pa,pb,spatial,hit,travel,spin,&advance,1-t))break;
            if(hit.penetration>=-1e-5f){
                const V3 p=featurePoint(pa,pb,hit);
                if(t>0||b.mode==2||dot(speedAt(x,p-x.center)-speedAt(y,p-y.center),hit.n)>1e-4f){
                    best=t;normal=hit.n;point=p;
                }
                break;
            }
            if(t+advance<=t)break;
            t=std::min(1.f,t+advance);
        }
    }
    return best<=1;
}

void control(Body& b,bool spatial,const Pad& pad,bool jump,float dt){
    if(b.driven){
        const bool planar=spatial||(b.jump==0&&b.gravity==0);
        const float x=float(pad.right)-float(pad.left);
        const float v=planar?(float(pad.up)-float(pad.down)):0;
        const float speed=b.driveSpeed/std::max(1.f,std::sqrt(x*x+v*v));
        V3 target={x*speed,spatial||!planar?b.speed.y:-v*speed,spatial?v*speed:0};
        V3 delta=target-b.speed;
        const float len=std::sqrt(dot(delta,delta));
        const float amount=b.acceleration*dt;
        b.speed=b.speed+delta*(len>amount?amount/len:1.f);
        // Keep short taps made during the last few frames of a landing.
        // Grace is consumed once and is never carried through a teleport.
        b.queuedJump=jump?.14f:std::max(0.f,b.queuedJump-dt);
        b.groundGrace=b.grounded?.065f:std::max(0.f,b.groundGrace-dt);
        if(b.queuedJump>0&&b.groundGrace>0&&b.jump>0){
            b.queuedJump=b.groundGrace=0;
            const bool downPositive=b.gravity==0?!spatial:b.gravity>0;
            b.speed.y=downPositive?-b.jump:b.jump;
        }
    }
    b.speed.y+=b.gravity*dt;
    b.speed=clipSpeed(b.speed,spatial);
    if(b.rotate)b.momentum=b.momentum*(1.f/(1.f+b.angularDrag*dt));
    b.grounded=false;
}

bool ray(const Body& b,V3 origin,V3 unit,float range,bool spatial,float& t){
    const V3 local=origin-b.center;
    t=0;
    if(b.sphere){
        const float c=dot(local,local)-b.radius*b.radius;
        if(c<=0)return true;
        const float v=dot(local,unit),disc=v*v-c;
        if(v>=0||disc<0)return false;
        t=c/(-v+std::sqrt(disc));
        return t<=range;
    }
    for(int i=0;i<(spatial?3:2);++i){
        const float p=dot(local,b.axes[i]),s=dot(unit,b.axes[i]),h=halfSize(b,i);
        if(std::abs(s)<1e-8f){if(std::abs(p)>h)return false;continue;}
        float a=(-h-p)/s,bound=(h-p)/s;
        if(a>bound)std::swap(a,bound);
        t=std::max(t,a);range=std::min(range,bound);
        if(t>range)return false;
    }
    return true;
}
bool surfaceRay(const Body& b,V3 origin,V3 unit,float range,bool spatial,float& distance,V3& normal){
    if(b.sphere){
        if(!ray(b,origin,unit,range,spatial,distance))return false;
        normal=normalized(origin-b.center+unit*distance);
        if(dot(normal,normal)==0)normal=unit*(-1.f);
        return true;
    }
    distance=0;
    const V3 delta=origin-b.center;
    float closest=-1e9f;
    auto plane=[&](V3 n,float r){
        const float height=dot(n,delta)-r,slope=dot(n,unit);
        if(distance==0&&height>closest){closest=height;normal=n;}
        if(std::abs(slope)<1e-8f)return height<=0;
        const float t=-height/slope;
        if(slope>0)range=std::min(range,t);
        else if(t>distance){distance=t;normal=n;}
        return distance<=range;
    };
    if(b.hull){
        for(const auto& f:b.hull->faces)
            if(!plane(rotateBy(b.orientation,f.n),f.h))return false;
    }else for(int i=0;i<(spatial?3:2);++i){
        const float h=halfSize(b,i);
        if(!plane(b.axes[i],h)||!plane(b.axes[i]*(-1.f),h))return false;
    }
    return true;
}
} // namespace

void Simulation::reset(const World& world){
    StepEnvironment environment;
    std::string error;
    if(!checkCapacity(world,error))throw std::length_error(error);
    stats_={};supports_.clear();workerCooldown_=workerBackoff_=0;
    contacts_.clear();events.clear();bodies_.clear();jumpHeld_=false;
    spatial_=world.space.enabled;
    joints_.clear();gravity_.clear();soil_={};
    sync(world,true);
    const Body anchor;
    for(const auto& a:bodies_)if(a.mode==1){
        const auto& list=spatial_?world.space.objects[a.index].behaviors:world.entities[a.index].behaviors;
        for(auto& item:list)if(item.enabled&&item.kind==ComponentKind::Joint){
            const auto* c=&item;
            const int target=int(field(*c,"target",0,0,1e9f));
            const Body* b=target?lookup(bodies_,target):&anchor;
            if(!b||a.id==target||b->mode==2)continue;
            Joint joint=bindJoint(*c,a,*b,spatial_);
            joint.slot=int(c-list.data());
            if(joint.kind==5){
                routeCable(joint,a,*b,bodies_,spatial_);
                if(c->value("length")==0)
                    joint.length=cableLength(joint,cableEnd(a,joint.localA),cableEnd(*b,joint.localB));
                if(joint.winch)joint.length=std::clamp(joint.length,joint.minLength,joint.maxLength);
            }
            joints_.push_back(std::move(joint));
        }
    }
    sync(world);
}
void Simulation::sync(const World& world,bool includeHidden,bool boundParameters){
    // Re-read authored transforms each tick so graph teleports, scripts, and
    // enable/disable all take effect. Velocities follow IDs, never array slots.
    scratch_.clear();
    // Adjacent prefab instances often carry identical parameter maps. Decode
    // the settings once per run. Compare keys and IEEE bits except for
    // initial velocity and spin, always read from the individual instance.
    // Lives only for this sync, so edits require no dirty-flag protocol.
    struct BodySettings {
        const Component* source{};
        int mode{};
        float friction{},bounce{},invMass{},gravity{},drag{};
        bool sphere{},rotate{};
        int ccd{-1};
        bool matches(const Component& c)const{
            if(!source||source->params.size()!=c.params.size())return false;
            auto it=source->params.begin();
            for(const auto& [key,value]:c.params){
                if(key!=it->first)return false;
                if(std::bit_cast<uint64_t>(value)!=std::bit_cast<uint64_t>(it->second)){
                    if(key.size()!=2||(key[0]!='v'&&key[0]!='w')||key[1]<'x'||key[1]>'z')return false;
                }
                ++it;
            }
            return true;
        }
        void decode(const Component& c){
            source=&c;
            sphere=field(c,"shape",0,0,1)>=.5f;
            mode=int(field(c,"mode",0,0,2));
            friction=field(c,"friction",.2f,0,2);
            bounce=field(c,"bounce",.1f,0,1);
            if(mode!=1)return;
            invMass=1.f/field(c,"mass",1,.01f,100000);
            gravity=field(c,"gravity",0,-100000,100000);
            rotate=c.value("rotate",0)!=0;
            const auto it=c.params.find("ccd");
            ccd=it==c.params.end()?-1:int(it->second!=0);
            drag=field(c,"angularDrag",.05f,0,10000);
        }
    } material;
    auto add=[&](std::size_t index,int id,V3 pos,V3 size,V3 angles,const std::vector<Component>& list){
        const auto* c=component(list,ComponentKind::Body);
        if(!c||id<=0||!valid(pos)||!valid(size)||!valid(angles))return;
        Body& b=scratch_.emplace_back();
        b.index=index;b.id=id;b.center=pos;
        b.half={std::max(.005f,size.x*.5f),std::max(.005f,size.y*.5f),spatial_?std::max(.005f,size.z*.5f):0};
        b.radius=std::min(b.half.x,b.half.y);
        if(spatial_)b.radius=std::min(b.radius,b.half.z);
        // Authored objects normally arrive in stable order. Preserve ID
        // validation even on this fast path (removal, filtering, reorder).
        const auto slot=scratch_.size()-1;
        const auto* prior=slot<bodies_.size()&&bodies_[slot].id==id
            ?&bodies_[slot]:lookup(bodies_,id);
        // Object slots may move during spawn, rewind or script execution.
        // Reuse decoded data only from the same stable entity ID. A compound
        // collider overrides the authored radius and sphere flag, so switching
        // to or from one must decode the base shape again.
        b.geometry=geometry(list,prior,spatial_);
        const bool reuse=boundParameters&&prior&&!b.geometry&&!prior->geometry;
        if(!reuse&&!material.matches(*c))material.decode(*c);
        b.sphere=reuse?prior->sphere:material.sphere;
        if(b.geometry){
            b.half=b.geometry->half;b.radius=b.geometry->smallest;b.sphere=false;
        }
        b.angles=angles;
        const bool samePose=prior&&prior->angles==angles;
        b.orientation=samePose?prior->orientation:orientation(angles);
        if(samePose&&b.half==prior->half&&b.sphere==prior->sphere&&b.radius==prior->radius){
            b.axes=prior->axes;
            b.bounds=prior->bounds;
        }else updateBasis(b);
        b.mode=reuse?prior->mode:material.mode;
        b.friction=reuse?prior->friction:material.friction;
        b.bounce=reuse?prior->bounce:material.bounce;
        if(b.mode!=1)return;
        b.invMass=reuse?prior->invMass:material.invMass;
        b.gravity=reuse?prior->gravity:material.gravity;
        if(auto it=gravity_.find(id);it!=gravity_.end())b.gravity=it->second;
        const bool vehicle=spatial_&&component(list,ComponentKind::Vehicle);
        b.activeDrive=vehicle;
        b.rotate=vehicle||(reuse?(prior->activeDrive?c->value("rotate",0)!=0:prior->rotate):material.rotate);
        // Old box scenes retain discrete substeps unless they explicitly opt
        // in. New components author the same CCD flag for both shapes.
        b.ccd=reuse?prior->ccd:(material.ccd<0?b.sphere:material.ccd!=0);
        b.angularDrag=reuse?prior->angularDrag:material.drag;
        if(reuse&&b.half==prior->half&&b.rotate==prior->rotate)b.invInertia=prior->invInertia;
        else inertia(b,spatial_);
        if(b.rotate){
            if(prior&&prior->rotate)b.momentum=prior->momentum;
            else{
                const V3 initial={field(*c,"wx",0,-9000,9000),field(*c,"wy",0,-9000,9000),
                                  field(*c,"wz",0,-9000,9000)};
                b.momentum=momentumOf(b,initial*deg);
            }
        }
        if(const auto* old=prior;old&&old->mode==1){
            b.speed=old->speed;
            b.grounded=old->grounded&&old->center==pos;
            if(old->center==pos&&old->driven){
                b.queuedJump=old->queuedJump;
                b.groundGrace=old->groundGrace;
            }
        }else{
            b.speed=clipSpeed({field(*c,"vx",0,-10000,10000),field(*c,"vy",0,-10000,10000),
                               field(*c,"vz",0,-10000,10000)},spatial_);
        }
        if(auto* drive=component(list,ComponentKind::Drive);drive&&!vehicle){
            b.driven=true;
            b.driveSpeed=field(*drive,"speed",spatial_?6.f:240.f,0,10000);
            b.acceleration=field(*drive,"accel",spatial_?40.f:1600.f,0,100000);
            b.jump=field(*drive,"jump",0,0,10000);
        }
    };
    if(spatial_&&world.space.scripted){
        for(std::size_t i=0;i<world.space.objects.size();++i){
            const auto& o=world.space.objects[i];
            if(o.visible||includeHidden)add(i,o.id,o.pos,o.size,o.rotation,o.behaviors);
        }
    }else if(!spatial_){
        for(std::size_t i=0;i<world.entities.size();++i){
            const auto& e=world.entities[i];
            if((e.visible||includeHidden)&&!screenSpace(e))add(i,e.id,{e.x,e.y,0},{e.w,e.h,0},{0,0,e.angle},e.behaviors);
        }
    }
    auto byId=[](const auto& a,const auto& b){return a.id<b.id;};
    if(!std::is_sorted(scratch_.begin(),scratch_.end(),byId))
        std::sort(scratch_.begin(),scratch_.end(),byId);
    // Keep stable support islands across reordering, but invalidate material,
    // geometry or authored pose changes, including removal of a static floor.
    // Only the affected island loses sleep. Unrelated stacks remain at rest.
    std::set<int> changed;
    if(!bodies_.empty()){
        // Both ranges are sorted. Validate cached contacts in a linear
        // merge instead of repeating a binary search for every body.
        size_t cursor=0;
        for(const auto& old:bodies_){
            while(cursor<scratch_.size()&&scratch_[cursor].id<old.id)++cursor;
            auto* b=cursor<scratch_.size()&&scratch_[cursor].id==old.id?&scratch_[cursor]:nullptr;
            if(!b||b->mode!=old.mode||b->center!=old.center||b->half!=old.half||
               b->angles!=old.angles||b->geometry!=old.geometry||b->sphere!=old.sphere||
               b->invMass!=old.invMass||b->gravity!=old.gravity||b->bounce!=old.bounce||
               b->friction!=old.friction||b->rotate!=old.rotate||b->ccd!=old.ccd||
               b->driven!=old.driven||b->activeDrive!=old.activeDrive){
                changed.insert(old.id);
                continue;
            }
            b->quiet=old.quiet;b->asleep=old.asleep;b->island=old.island;
        }
    }
    bodies_.swap(scratch_);
    scratch_.clear();
    if(!changed.empty()){
        auto dirty=[&](int id){return changed.contains(id);};
        for(auto [a,b]:contacts_){
            if(dirty(a))if(auto* other=lookup(bodies_,b))wake(*other);
            if(dirty(b))if(auto* other=lookup(bodies_,a))wake(*other);
        }
        std::erase_if(supports_,[&](const auto& e){return dirty(e.first.first)||dirty(e.first.second);});
        for(auto& j:joints_)if(dirty(j.owner)||dirty(j.target)){
            j.anchorImpulse={};j.angularImpulse={};j.previousStep=0;
        }
    }
    stats_.bodies=unsigned(bodies_.size());
    stats_.dynamic=unsigned(std::count_if(bodies_.begin(),bodies_.end(),[](const Body& b){return b.mode==1;}));
}

namespace {
struct WaterBox {
    Body shape;
    float drag{},buoyancy{};
};

// Clip nine columns through the body's oriented displacement volume against
// the six planes of the water box. Integrating the submerged segment lengths
// and their first moments gives continuous immersion and a local force arm.
// Compound bodies displace water according to their enclosing chassis box.
void immerse(Body& body,const WaterBox& water,float h){
    const Body& box=water.shape;
    const V3 d=absolute(box.center-body.center),reach=box.bounds+body.bounds;
    if(d.x>=reach.x||d.y>=reach.y||d.z>=reach.z)return;
    int vertical=0;
    for(int i=1;i<3;++i)if(std::abs(dot(body.axes[i],box.axes[1]))>
                             std::abs(dot(body.axes[vertical],box.axes[1])))vertical=i;
    const int a=(vertical+1)%3,b=(vertical+2)%3;
    const V3 direction=body.axes[vertical];
    float total=0,wet=0;
    V3 moment{};
    for(int i=-1;i<=1;++i)for(int j=-1;j<=1;++j){
        const V3 offset=body.axes[a]*(i*(2.f/3)*halfSize(body,a))+
                        body.axes[b]*(j*(2.f/3)*halfSize(body,b));
        const float span=body.sphere?std::sqrt(std::max(0.f,body.radius*body.radius-dot(offset,offset))):
                                     halfSize(body,vertical);
        total+=2*span;
        float lo=-span,hi=span;
        const V3 delta=body.center-box.center+offset;
        for(int k=0;k<3&&hi>lo;++k){
            const float pos=dot(delta,box.axes[k]),slope=dot(direction,box.axes[k]),r=halfSize(box,k);
            if(std::abs(slope)<1e-7f){
                if(std::abs(pos)>r)hi=lo;
                continue;
            }
            const float x=(-r-pos)/slope,y=(r-pos)/slope;
            lo=std::max(lo,std::min(x,y));hi=std::min(hi,std::max(x,y));
        }
        if(hi<=lo)continue;
        wet+=hi-lo;
        moment=moment+(offset+direction*(.5f*(lo+hi)))*(hi-lo);
    }
    if(wet<=0)return;
    const float fraction=std::min(1.f,wet/total);
    const V3 arm=moment*(1.f/wet);
    const V3 lift{0,-body.gravity*water.buoyancy*fraction*h,0};
    // Gravity has already been integrated. At unit buoyancy a fully
    // submerged stationary body remains neutrally buoyant.
    const float damp=std::exp(-water.drag*fraction*h);
    const V3 velocity=speedAt(body,arm);
    body.momentum=body.momentum*damp;
    push(body,arm,((velocity+lift)*damp-velocity)*(1.f/body.invMass));
}
}

// Use the same diagonal and barycentric coordinates as Terrain::elevation.
// This keeps the supported tire, the rendered mesh and the authored mask on
// the same surface even after a page-origin shift.
SoilSample soilSample(const Terrain& t,V3 point){
    SoilSample s;
    if(!t.deformable||!t.valid()||!valid(point))return s;
    const double u=t.gridX(point.x),v=t.gridZ(point.z);
    const float step=t.step();
    if(u<0||v<0||u>t.n-1||v>t.n-1){
        if(!t.endless)return s;
        s.height=t.height(point.x,point.z);
        s.normal=normalized({t.height(point.x-step,point.z)-t.height(point.x+step,point.z),
                             2*step,t.height(point.x,point.z-step)-t.height(point.x,point.z+step)});
        s.hit=true;
        return s;
    }
    const int x=std::min(int(u),t.n-2),z=std::min(int(v),t.n-2);
    const int k=z*t.n+x;
    const float a=float(u-x),b=float(v-z);
    const bool lower=a+b<=1;
    auto sample=[&](const auto& values){
        if(values.size()!=t.heights.size())return 0.f;
        const float p=float(values[k]),q=float(values[k+1]),r=float(values[k+t.n]),d=float(values[k+t.n+1]);
        return lower?p*(1-a-b)+q*a+r*b:d*(a+b-1)+q*(1-b)+r*(1-a);
    };
    const auto& h=t.heights;
    const float dx=lower?h[k]-h[k+1]:h[k+t.n]-h[k+t.n+1];
    const float dz=lower?h[k]-h[k+t.n]:h[k+1]-h[k+t.n+1];
    s.normal=normalized({dx,step,dz});
    s.height=sample(h);s.hit=true;
    s.mud=std::clamp(sample(t.mud)*(t.softness/255.f),0.f,1.f);
    s.sink=std::max(0.f,sample(t.rut));
    s.wet=std::clamp(sample(t.wet),0.f,1.f);
    const float depth=std::min(1.f,s.sink/std::max(.001f,t.maxRut));
    s.grip=std::clamp(1-s.mud*(.49f+.17f*s.wet+.2f*depth),.16f,1.f);
    s.drag=s.mud*(1.2f+2.2f*depth+.9f*s.wet);
    return s;
}
void SoilSolver::wake(unsigned i){
    if(marked_[i])return;
    active_.push_back(i);marked_[i]=1;
}
bool SoilSolver::prepare(Terrain& t){
    if(!t.deformable||!t.valid()){*this={};return false;}
    const auto size=t.heights.size();
    if(marked_.size()==size&&t.rut.size()==size&&t.wet.size()==size)return true;
    // The only full scan is when binding a fresh or restored grid.
    if(t.rut.size()!=size)t.rut.assign(size,0);
    if(t.wet.size()!=size)t.wet.assign(size,0);
    active_.clear();marked_.assign(size,0);
    for(unsigned i=0;i<size;++i)if(t.rut[i]!=0||t.wet[i]!=0)wake(i);
    return true;
}
void SoilSolver::press(V3 point,V3 forward,float width,float length,float load,float slip,float dt){
    if(!valid(point)||!valid(forward)||!std::isfinite(width)||!std::isfinite(length)||
       !std::isfinite(load)||!std::isfinite(slip)||!std::isfinite(dt)||dt<=0||
       width<=0||length<=0||load<=0)return;
    forward.y=0;forward=normalized(forward);
    if(dot(forward,forward)<.5f)forward={0,0,1};
    queued_.push_back({point,forward,std::clamp(width,.015f,100.f),std::clamp(length,.015f,100.f),
                       std::min(load,1e9f),std::abs(slip),std::min(dt,.25f)});
}
void SoilSolver::advance(Terrain& t,float dt){
    if(!prepare(t)||!std::isfinite(dt)||dt<=0){queued_.clear();return;}
    const float cap=t.maxRut,step=t.step();
    const int n=t.n;
    const bool painted=t.mud.size()==t.heights.size();
    auto write=[&](unsigned i,float depth,float wet){
        const float rest=t.heights[i]+t.rut[i];
        t.rut[i]=depth;t.heights[i]=rest-depth;
        t.wet[i]=std::clamp(wet,0.f,1.f);
    };
    struct Bank {unsigned index;float weight;};
    std::vector<Bank> banks;
    // Apply all patches after wheel and chassis impulses have been solved.
    // Pressure depends on the actual contact area. Shear from a spinning or
    // sliding tread increases compaction even when the vehicle stands still.
    if(painted&&cap>0&&t.softness>0)for(auto& patch:queued_){
        const float pressure=patch.load/(patch.width*patch.length);
        const float stress=std::min(4.f,std::log1p(pressure/20000.f));
        const float shear=patch.slip/(2.f+patch.slip);
        const float lateral=std::max(patch.width*.32f,step*.52f);
        const float along=std::max(patch.length*.32f,step*.52f);
        const V3 right{patch.forward.z,0,-patch.forward.x};
        const double px=t.gridX(patch.point.x),pz=t.gridZ(patch.point.z);
        const float span=std::hypot(3.8f*lateral,2.8f*along)/step;
        if(px+span<0||pz+span<0||px-span>n-1||pz-span>n-1)continue;
        const int x0=std::max(0,int(px-span)),x1=std::min(n-1,int(px+span));
        const int z0=std::max(0,int(pz-span)),z1=std::min(n-1,int(pz+span));
        float displaced=0,weight=0;
        banks.clear();
        for(int z=z0;z<=z1;++z)for(int x=x0;x<=x1;++x){
            const unsigned i=unsigned(z*n+x);
            if(!t.mud[i])continue;
            const float mask=t.mud[i]/255.f;
            const V3 offset{float(x-px)*step,0,float(z-pz)*step};
            const float u=std::abs(dot(right,offset))/lateral,v=dot(patch.forward,offset)/along;
            if(std::abs(v)>2.8f)continue;
            if(u>1.65f){
                if(u>3.8f)continue;
                const float side=(u-2.45f)/.65f;
                const float w=mask*std::exp(-.5f*(side*side+v*v));
                weight+=w;banks.push_back({i,w});
                continue;
            }
            const float area=std::exp(-.5f*(u*u+v*v));
            const float target=cap*mask*std::min(1.f,.18f+.65f*stress+.8f*shear);
            const float rate=1.65f*stress*(1+3.2f*shear)*mask*t.softness;
            const float gain=-std::expm1(-patch.dt*rate*area);
            const float delta=std::max(0.f,target-t.rut[i])*gain;
            const float wet=t.wet[i]+(1-t.wet[i])*std::min(1.f,gain*(1.4f+shear)+delta/cap);
            write(i,std::min(cap,t.rut[i]+delta),wet);
            displaced+=delta;wake(i);
        }
        // Most deformation is irreversible compaction. Only the displaced
        // fraction forms side ridges. Do not build ridges on hard vertices.
        if(weight>0&&displaced>0)for(auto& edge:banks){
            const auto i=edge.index;
            const float depth=std::max(-.22f*cap,t.rut[i]-.28f*displaced*edge.weight/weight);
            write(i,depth,t.wet[i]+.6f*(t.rut[i]-depth)/cap);wake(i);
        }
    }
    queued_.clear();
    if(active_.empty()||t.flow<=0)return;
    // Sparse double-buffered transport. The gradient term carries wet mud
    // downhill, while diffusion smooths wet ridges and fills the depression.
    const float rate=t.flow*std::min(dt,.25f);
    // Four outgoing neighbours each carry at most 1.55 times the local
    // activity. Keep the explicit flux below unity even on a steep crest.
    const float diffuse=std::min(.15f,rate*.08f/(step*step));
    auto neighbours=[&](unsigned i,const auto& visit){
        const auto stride=unsigned(n);
        if(i%stride)visit(i-1);
        if(i%stride!=stride-1)visit(i+1);
        if(i>=stride)visit(i-stride);
        if(i+stride<t.wet.size())visit(i+stride);
    };
    const auto count=active_.size();
    for(std::size_t k=0;k<count;++k){
        const auto i=active_[k];
        if(t.wet[i]>.035f)neighbours(i,[&](unsigned j){if(painted&&t.mud[j])wake(j);});
    }
    struct Update {float depth,wet;};
    std::vector<Update> next;
    next.reserve(active_.size());
    for(auto i:active_){
        const float wet=t.wet[i],depth=t.rut[i];
        float flow=0,silt=0;
        neighbours(i,[&](unsigned j){
            if(!marked_[j]||!painted||!t.mud[j]||!t.mud[i])return;
            const float slope=std::clamp((t.heights[j]-t.heights[i])/step,-1.f,1.f);
            const float gravity=.55f*slope*(slope>0?t.wet[j]:wet);
            flow+=t.wet[j]-wet+gravity;
            silt+=(t.rut[j]-depth)*.5f*(wet+t.wet[j]);
        });
        const float damp=std::exp(-rate*(depth<0?.6f:.16f+.5f*wet));
        next.push_back({(depth+.48f*diffuse*silt)*damp,(wet+diffuse*flow)*std::exp(-.88f*rate)});
    }
    std::size_t keep=0;
    for(std::size_t k=0;k<active_.size();++k){
        const auto i=active_[k];const auto [depth,wet]=next[k];
        if(std::abs(depth)<1e-5f&&wet<1e-4f){
            write(i,0,0);marked_[i]=0;
        }else{
            write(i,depth,wet);active_[keep++]=i;
        }
    }
    active_.resize(keep);
}

void Simulation::tireTerrain(const Terrain& terrain,Wheel3D& wheel)const{
    const SoilSample soil=soilSample(terrain,wheel.point);
    if(!soil.hit)return;
    wheel.surface=soil.mud>.01f?1:0;
    wheel.sink=soil.sink;wheel.mud=soil.mud;
    wheel.drag=soil.drag;wheel.grip*=soil.grip;
}
void Simulation::imprintTerrain(Terrain&,const Wheel3D& wheel,V3 forward,float radius,float width,float h){
    if(wheel.support!=terrainSupport||wheel.mud<=0||wheel.load<=0)return;
    const float length=.68f*radius+.35f*std::min(radius,wheel.sink);
    soil_.press(wheel.point,forward,width,length,wheel.load,wheel.slip,h);
}

namespace {
// Visit only the authored grid under a local footprint. Vertices complement
// the shape's own samples and catch crests narrower than a tire or crate.
template<class Visit>
void terrainVertices(const Terrain& t,V3 centre,V3 reach,Visit visit){
    const double u=t.gridX(centre.x),v=t.gridZ(centre.z);
    const float rx=reach.x/t.step(),rz=reach.z/t.step();
    if(u+rx<0||v+rz<0||u-rx>t.n-1||v-rz>t.n-1)return;
    const int x0=std::max(0,int(std::ceil(u-rx))),x1=std::min(t.n-1,int(u+rx));
    const int z0=std::max(0,int(std::ceil(v-rz))),z1=std::min(t.n-1,int(v+rz));
    const int stride=std::max(1,(std::max(x1-x0,z1-z0)+11)/12);
    for(int z=z0;z<=z1;z+=stride)for(int x=x0;x<=x1;x+=stride)
        visit(V3{t.localX(x),t.heights[z*t.n+x],t.localZ(z)});
}
struct GroundPatch {
    float depth{-1e9f},weight{};
    V3 point{},normal{};
    void sample(V3 p,V3 n,float d,float band=tolerance){
        if(d< -tolerance||d<depth-band)return;
        if(d>depth+band){point={};normal={};weight=0;}
        point=point+p;normal=normal+n;weight+=1;
        depth=std::max(depth,d);
    }
    bool finish(){
        if(weight<=0)return false;
        point=point*(1.f/weight);normal=normalized(normal);
        return true;
    }
};
bool groundContact(const Terrain& t,const Body& body,GroundPatch& out){
    for(std::size_t i=0;i<partCount(body);++i){
        const auto shape=child(body,i);
        auto probe=[&](V3 p){
            const auto s=soilSample(t,p);
            if(!s.hit)return;
            const float depth=(s.height-p.y)*s.normal.y;
            out.sample(p+s.normal*(depth*.5f),s.normal,depth);
        };
        if(shape.sphere){
            auto s=soilSample(t,shape.center);
            if(s.hit)probe(shape.center-s.normal*shape.radius);
        }else if(shape.hull){
            for(auto p:shape.hull->points)probe(shape.center+rotateBy(shape.orientation,p));
        }else{
            for(int k=0;k<8;++k){
                V3 p=shape.center;
                for(int j=0;j<3;++j)p=p+shape.axes[j]*(halfSize(shape,j)*((k&(1<<j))?1.f:-1.f));
                probe(p);
            }
        }
        const float low=shape.center.y-shape.bounds.y;
        terrainVertices(t,shape.center,shape.bounds,[&](V3 v){
            if(v.y<low+std::max(0.f,out.depth)+tolerance)return;
            V3 p{v.x,low-.01f,v.z},n;float distance{};
            if(!surfaceRay(shape,p,{0,1,0},2*shape.bounds.y+.02f,true,distance,n))return;
            p.y+=distance;
            if(v.y-p.y>out.depth+tolerance)probe(p);
        });
    }
    return out.finish();
}

// Sweep the oriented tread and shoulder vertices up the suspension axis.
// Also test landscape vertices against the tire hull for narrow ridges. A
// single vertical centre ray cannot support a tire straddling a deep rut.
RayHit terrainWheel(const Terrain& t,Body tire,V3 droop,V3 up,float radius,float travel){
    if(!t.deformable||!t.valid()||up.y<.25f)return {};
    const float stroke=travel+.5f*radius;
    const float band=std::max(.0002f,.004f*radius);
    GroundPatch patch;
    auto probe=[&](V3 p){
        float depth=0;
        for(int pass=0;pass<5;++pass){
            auto q=p+up*depth;
            const auto sample=soilSample(t,q);
            const float alignment=dot(sample.normal,up);
            if(!sample.hit||alignment<.4f||sample.normal.y<.2f)return;
            const float error=(sample.height-q.y)*sample.normal.y/alignment;
            if(std::abs(error)<.0001f){
                q.y=sample.height;
                patch.sample(q,sample.normal,depth,band);
                return;
            }
            depth+=error;
            if(depth<0||depth>stroke)return;
        }
    };
    const auto& points=tire.hull->points;
    for(std::size_t k=0;k+3<points.size();k+=4){
        for(int j=0;j<4;++j)if(dot(points[k+j],up)<=0)probe(droop+points[k+j]);
        if(dot(points[k+1],up)<=0)probe(droop+(points[k+1]+points[k+2])*.5f);
    }
    tire.center=droop;
    const V3 mid=droop+up*(stroke*.5f);
    const V3 reach=V3{tire.radius,tire.radius,tire.radius}+absolute(up)*(.5f*stroke);
    terrainVertices(t,mid,reach,[&](V3 v){
        if(v.y<droop.y-tire.radius)return;
        const float cast=stroke+2*tire.radius;
        V3 n;float distance{};
        if(!surfaceRay(tire,v-up*cast,up,cast,true,distance,n))return;
        const float depth=cast-distance;
        if(depth>stroke||depth<=patch.depth+band)return;
        const auto s=soilSample(t,v);
        if(s.hit&&s.normal.y>=.2f&&dot(s.normal,up)>=.4f)patch.sample(v,s.normal,depth,band);
    });
    if(!patch.finish())return {};
    return {terrainSupport,patch.point,patch.normal,std::max(0.f,patch.depth)};
}
}

bool Simulation::sleeping(int id)const{
    const auto* b=lookup(bodies_,id);
    return b&&b->asleep;
}
void Simulation::wake(Body& body){
    if(body.mode!=1||(!body.asleep&&!body.quiet))return;
    // Island keys are the minimum dynamic ID. A shared static ground is
    // never an edge between two independent stacks.
    const int root=body.island;
    for(auto& b:bodies_)if(&b==&body||(root&&b.island==root)){
        if(b.asleep&&stats_.sleeping)--stats_.sleeping;
        b.asleep=false;b.quiet=0;
    }
}
void Simulation::allowSleep(bool enabled){
    canSleep_=enabled;
    if(!enabled){
        for(auto& b:bodies_){b.asleep=false;b.quiet=0;}
        stats_.sleeping=0;
    }
}

void Simulation::updateSleep(float dt){
    struct Node {
        size_t parent{};
        float quiet{1.f};
        bool load{},fixed{},busy{};
    };
    std::vector<Node> nodes(bodies_.size());
    for(size_t i=0;i<nodes.size();++i)nodes[i].parent=i;
    auto root=[&](size_t i){
        while(nodes[i].parent!=i){
            nodes[i].parent=nodes[nodes[i].parent].parent;
            i=nodes[i].parent;
        }
        return i;
    };
    auto index=[&](const Body* b){return size_t(b-bodies_.data());};
    for(auto [a,b]:contacts_){
        auto* x=lookup(bodies_,a);auto* y=lookup(bodies_,b);
        if(!x||!y||x->mode==2||y->mode==2)continue;
        if(x->mode==1&&y->mode==1){
            const auto i=root(index(x)),j=root(index(y));
            nodes[std::max(i,j)].parent=std::min(i,j);
        }else nodes[index(x->mode==1?x:y)].fixed=true;
    }
    // Keep constraints active even at a turning point. Motor, vehicle,
    // deformable surface and buoyancy forces can vary without a pose edit.
    for(const auto& j:joints_)if(j.attached){
        if(auto* a=lookup(bodies_,j.owner))nodes[index(a)].busy=true;
        if(auto* b=lookup(bodies_,j.target))nodes[index(b)].busy=true;
    }
    stats_.islands=stats_.sleeping=0;
    for(size_t i=0;i<bodies_.size();++i){
        auto& b=bodies_[i];
        if(b.mode!=1)continue;
        const auto r=root(i);
        if(i==r)++stats_.islands;
        b.island=bodies_[r].id;
        if(!canSleep_){
            b.asleep=false;b.quiet=0;
            continue;
        }
        auto& group=nodes[r];
        group.fixed|=nodes[i].fixed;
        group.load|=b.gravity!=0;
        const auto spin=omegaOf(b);
        const float speedLimit=spatial_?.004f:.025f;
        group.busy|=nodes[i].busy||b.activeDrive||b.driven||b.disturbed||
            dot(b.speed,b.speed)>speedLimit*speedLimit||dot(spin,spin)>.0001f;
        group.quiet=std::min(group.quiet,b.quiet+dt);
    }
    if(!canSleep_)return;
    for(size_t i=0;i<bodies_.size();++i){
        auto& b=bodies_[i];
        if(b.mode!=1)continue;
        const auto& g=nodes[root(i)];
        b.quiet=g.busy||(g.load&&!g.fixed)?0:g.quiet;
        b.asleep=b.quiet>=.5f;
        if(b.asleep){b.speed={};b.momentum={};++stats_.sleeping;}
    }
}

void Simulation::step(World& world,const Pad& pad,float dt){
    stepImpl(world,pad,dt,false);
}
void Simulation::stepBound(World& world,const Pad& pad,float dt){
    stepImpl(world,pad,dt,true);
}
void Simulation::stepImpl(World& world,const Pad& pad,float dt,bool boundParameters){
    StepEnvironment environment;
    stats_={};
    events.clear();
    if(!std::isfinite(dt)||dt<=0)return;
    StepTimer timer(stats_.trace,traceSteps_);
    dt=std::min(dt,.25f);
    if(spatial_!=world.space.enabled)reset(world);
    else{
        std::string error;
        if(!checkCapacity(world,error))throw std::length_error(error);
        sync(world,false,boundParameters);
    }
    timer.synced();
    auto& terrain=world.space.terrain;
    const bool onTerrain=spatial_&&world.space.scripted&&soil_.prepare(terrain);
    Body ground;
    ground.id=terrainSupport;ground.index=std::size_t(-1);
    std::vector<std::size_t> supported;
    std::vector<WaterBox> pools;
    if(spatial_&&world.space.scripted)for(const auto& b:bodies_)if(b.mode==2){
        const auto* c=component(world.space.objects[b.index].behaviors,ComponentKind::Body);
        if(!c||c->value("water",0)!=1)continue;
        for(std::size_t i=0;i<partCount(b);++i){
            const Body volume=child(b,i);
            if(!volume.sphere&&!volume.hull)pools.push_back({volume,field(*c,"waterDrag",1.5f,0,10),
                                                           field(*c,"buoyancy",.45f,0,2)});
        }
    }
    const bool jump=pad.action&&!jumpHeld_;
    jumpHeld_=pad.action;
    Body anchor;
    struct Link { Joint* joint;Body* a;Body* b; };
    std::vector<Link> links;
    std::set<std::pair<int,int>> ignored;
    for(auto& j:joints_){
        auto* a=lookup(bodies_,j.owner);
        auto* b=j.target?lookup(bodies_,j.target):&anchor;
        if(!a||!b||a->mode!=1||!j.attached)continue;
        links.push_back({&j,a,b});
        if(j.target&&!j.collide)ignored.emplace(std::min(j.owner,j.target),std::max(j.owner,j.target));
    }
    auto excluded=[&](int a,int b){
        return !ignored.empty()&&ignored.contains({std::min(a,b),std::max(a,b)});
    };
    // Discrete pairs arrive once in key order. Keep only exceptional CCD
    // starts separately until the end-of-substep merge.
    std::set<Key> sweptStarts;
    bool continuous=false;
    // Most persistent discrete contacts arrive in the previous tick's
    // sequence. The hint is only an exact match; arbitrary CCD and terrain
    // events, insertions or out-of-order refreshes use a sorted lookup.
    size_t nextContact=0;
    auto wasTouching=[&](Key key){
        if(nextContact<contacts_.size()&&contacts_[nextContact]==key){
            ++nextContact;
            return true;
        }
        auto it=std::lower_bound(contacts_.begin(),contacts_.end(),key);
        nextContact=size_t(it-contacts_.begin());
        if(it==contacts_.end()||*it!=key)return false;
        ++nextContact;
        return true;
    };
    auto record=[&](const Body& a,const Body& b,V3 p,V3 n,float impulse,float time){
        if(spatial_&&impulse>0)vehicleImpact(world,a,b,p,n,impulse);
        const int lo=std::min(a.id,b.id),hi=std::max(a.id,b.id);
        if(!wasTouching({lo,hi})&&(continuous?sweptStarts.emplace(lo,hi).second:
                                  !sweptStarts.contains({lo,hi})))
            events.push_back({lo,hi,true,p,a.id==lo?n:n*(-1.f),impulse,std::clamp(time,0.f,1.f)});
    };

    // Discrete bodies retain bounded microsteps. CCD bodies solve time of
    // impact directly and do not inflate the scene's microstep count.
    float smallest=1e6f,fastest=0;
    std::vector<std::size_t> order;
    bool swept=false;
    order.reserve(bodies_.size());
    for(std::size_t i=0;i<bodies_.size();++i){
        const auto& b=bodies_[i];order.push_back(i);
        if(b.ccd)swept=true;
        else{
            smallest=std::min(smallest,b.radius);
            if(b.mode==1)fastest=std::max(fastest,std::max({magnitude(b.speed),b.driveSpeed,b.jump})+std::abs(b.gravity)*dt);
        }
    }
    const int steps=int(std::clamp(std::ceil(std::max(dt*120,fastest*dt/smallest)),1.f,16.f));
    const float h=dt/float(steps);
    stats_.substeps=unsigned(steps);
    struct Impact {std::size_t a,b;float t;V3 n,point;};
    std::vector<Impact> sensors;
    // Sweeps and discrete narrow phase share a deterministic sweep-and-prune.
    // Pick the widest centre axis, then canonicalise every pair by stable ID.
    // A rotating shape needs the envelope of its whole arc, not just the end poses.
    struct IntervalBox {V3 low,high;};
    std::vector<IntervalBox> extents(bodies_.size());
    using IndexPair=std::pair<size_t,size_t>;
    std::vector<IndexPair> pairs;
    // A few changing contacts should not force fresh heap growth in every
    // temporary vector. Small headroom is bounded by the number of bodies.
    const size_t rowHint=ContactPlan::capacityHint(contacts_.size(),bodies_.size());
    pairs.reserve(rowHint);
    auto broadphase=[&](float time){
        pairs.clear();
        if(order.size()<2)return;
        V3 lo=bodies_.front().center,hi=lo;
        for(size_t i=0;i<bodies_.size();++i){
            const auto& b=bodies_[i];
            const V3 movement=b.speed*(time*.5f),mid=b.center+movement;
            V3 half=b.bounds;
            if(time&&rateBound(b,time)>0){
                const auto radius=magnitude(b.half);
                half={radius,radius,radius};
            }
            half=half+absolute(movement);
            extents[i]={mid-half,(mid+half)+V3{tolerance,tolerance,tolerance}};
            lo={std::min(lo.x,mid.x),std::min(lo.y,mid.y),std::min(lo.z,mid.z)};
            hi={std::max(hi.x,mid.x),std::max(hi.y,mid.y),std::max(hi.z,mid.z)};
        }
        const V3 span=hi-lo;
        const int axis=span.x>=span.y&&span.x>=span.z?0:span.y>=span.z?1:2;
        auto coord=[axis](V3 p){return axis==0?p.x:axis==1?p.y:p.z;};
        auto left=[&](size_t i){return coord(extents[i].low);};
        auto earlier=[&](size_t i,size_t j){return left(i)==left(j)?i<j:left(i)<left(j);};
        if(!std::is_sorted(order.begin(),order.end(),earlier))std::sort(order.begin(),order.end(),earlier);
        for(size_t i=0;i<order.size();++i){
            const auto u=order[i];
            const auto& a=bodies_[u];
            const auto& x=extents[u];
            const float end=coord(x.high);
            for(size_t j=i+1;j<order.size();++j){
                const auto v=order[j];
                if(left(v)>end)break;
                // Reject on compact bounds before pulling a full body
                // and its joint exclusions into the cache.
                const auto& y=extents[v];
                // The sorted axis already overlaps. Test the other horizontal
                // axis first for common ground-plane distributions. Tolerance
                // is folded into each upper bound once, including sweep end.
                if((axis!=2&&(x.high.z<y.low.z||y.high.z<x.low.z))||
                   (axis!=0&&(x.high.x<y.low.x||y.high.x<x.low.x))||
                   (axis!=1&&(x.high.y<y.low.y||y.high.y<x.low.y)))continue;
                const auto& b=bodies_[v];
                if((time&&!a.ccd&&!b.ccd)||(!a.mode&&!b.mode)||excluded(a.id,b.id))continue;
                pairs.emplace_back(std::min(u,v),std::max(u,v));
            }
        }
        if(pairs.size()<512||bodies_.size()>maxBodies){
            std::sort(pairs.begin(),pairs.end());
        }else{
            // Stable radix ordering by secondary then primary body slot.
            // This retains exactly the lexicographic ordering used by CCD.
            std::vector<IndexPair> scratch(pairs.size());
            std::array<unsigned,maxBodies+1> counts{};
            for(auto [i,j]:pairs)++counts[j+1];
            for(size_t i=1;i<bodies_.size();++i)counts[i]+=counts[i-1];
            for(auto p:pairs)scratch[counts[p.second]++]=p;
            counts.fill(0);
            for(auto [i,j]:scratch)++counts[i+1];
            for(size_t i=1;i<bodies_.size();++i)counts[i]+=counts[i-1];
            for(auto p:scratch)pairs[counts[p.first]++]=p;
        }
    };
    std::vector<Constraint> rows;
    decltype(supports_) active;
    std::vector<Key> now;
    // Hints do not cap the number of contacts or candidates.
    rows.reserve(rowHint);
    active.reserve(supports_.size());
    auto supportAt=[&](Key key){
        return std::lower_bound(active.begin(),active.end(),key,[](const auto& a,Key k){return a.first<k;});
    };
    auto sleepingPair=[](const Body& a,const Body& b){
        return (a.asleep||b.asleep)&&(a.mode==0||a.asleep)&&(b.mode==0||b.asleep);
    };
    auto jointPass=[&](bool project,bool reverse=false){
        for(size_t i=0;i<links.size();++i){
            auto& link=links[reverse?links.size()-1-i:i];
            solveJoint(*link.joint,*link.a,*link.b,spatial_,h,project);
        }
    };
    auto advanceAll=[&](float time){for(auto& b:bodies_)if(!b.asleep)integrate(b,time);};
    // Reuse storage within this tick, including warm starts, substeps and
    // projection refreshes. Never retain dense-scene scratch in snapshots.
    ContactPlan plan;
    // A stalled helper can be preempted through multiple barriers. Finish
    // such steps on the caller. Back off after repeated incidents and
    // reduce the penalty after each successful parallel step.
    // Colour order and all rows stay identical, even with tracing disabled.
    const auto lanes=workerCooldown_?1u:workerLimit_;
    if(workerCooldown_)--workerCooldown_;
    for(int s=0;s<steps;++s){
        if(s)timer.mark(stats_.trace.finish);
        // A distant river should not keep every stack in the scene awake.
        for(auto& b:bodies_)if(b.mode==1){
            b.disturbed=false;
            for(const auto& water:pools){
                const auto d=absolute(water.shape.center-b.center);
                const auto r=water.shape.bounds+b.bounds;
                if(d.x<r.x&&d.y<r.y&&d.z<r.z){b.disturbed=true;break;}
            }
            if(onTerrain&&b.asleep){
                GroundPatch patch;
                if(groundContact(terrain,b,patch))b.disturbed=true;
            }
            if(b.asleep&&b.disturbed)wake(b);
        }
        for(auto& b:bodies_)if(b.mode==1&&!b.asleep)control(b,spatial_,pad,jump&&s==0,h);
        for(const auto& water:pools)for(auto& b:bodies_)if(b.mode==1)immerse(b,water,h);
        if(spatial_)driveVehicles(world,pad,h);
        timer.mark(stats_.trace.prepare);
        for(auto& link:links){
            auto& j=*link.joint;
            j.motorImpulse=j.axialImpulse=0;
            warmJoint(j,*link.a,*link.b,h);
            if(j.kind!=5)continue;
            if(j.wrap)routeCable(j,*link.a,*link.b,bodies_,spatial_);
            if(j.winch)j.length=std::clamp(j.length-j.action*j.reel*h,j.minLength,j.maxLength);
        }
        for(int pass=0;pass<6;++pass)jointPass(false,(pass&1)!=0);
        // Restore persistent support forces before integration. This cancels
        // gravity at rest instead of relying on projections to hide drift.
        // Validate the contact before applying any cached impulses, so order
        // cannot affect which rows qualify for warm starting.
        rows.clear();active.clear();
        rows.reserve(supports_.size());
        active.reserve(supports_.size());
        for(const auto& [key,old]:supports_){
            auto* a=lookup(bodies_,key.first);auto* b=lookup(bodies_,key.second);
            if(!a||!b||excluded(a->id,b->id)||sleepingPair(*a,*b))continue;
            Hit hit;V3 p;
            if(!contactBodies(*a,*b,spatial_,hit,p)||dot(old.normal,hit.n)<.995f)continue;
            const float scale=h/old.dt;
            const float radius=std::min(a->radius,b->radius);
            if(scale<.25f||scale>4||magnitude(p-old.point)>.25f*radius)continue;
            V3 rel=speedAt(*a,p-a->center)-speedAt(*b,p-b->center);
            const float limit=std::max(.10f,h*std::max(std::abs(a->gravity),std::abs(b->gravity))*1.5f);
            if(std::abs(dot(rel,hit.n))>limit)continue;
            const V3 tangent=(old.tangent-hit.n*dot(old.tangent,hit.n))*scale;
            rows.push_back({size_t(a-bodies_.data()),size_t(b-bodies_.data()),
                {{hit.n,0},p,tangent,0,old.impulse*scale,old.moment*scale}});
        }
        for(const auto& item:rows){
            auto& a=bodies_[item.a];auto& b=bodies_[item.b];
            const auto& row=item.row;
            const auto v=row.hit.n*row.normal-row.friction;
            const bool central=a.sphere&&b.sphere&&(a.friction==0||b.friction==0);
            push(a,central?V3{}:row.point-a.center,v*(-1.f));push(b,central?V3{}:row.point-b.center,v);
            angularPush(a,row.moment,false);angularPush(b,row.moment*(-1.f),false);
            ++stats_.warmStarts;
        }
        // Reuse leases for both velocity warm-up and the final contact
        // pass. Parked helpers are interruptible even during integration
        // and collision sorting, when no solver pass can wake them.
        ContactTeam team;
        if(!rows.empty()){
            team.recruit(stats_.blockingBarriers>=2?1u:lanes,rows.size());
            plan.prepare(bodies_,rows,stats_);
            for(int pass=0;pass<8;++pass)
                if(plan.solve(team,stats_,bodies_,rows,spatial_,h,-1).delta<1e-5f)break;
        }
        for(auto& item:rows){
            const auto& r=item.row;
            active.emplace_back(std::pair{bodies_[item.a].id,bodies_[item.b].id},
                detail::Support{r.hit.n,r.point,r.friction,r.normal,h,r.moment});
        }
        for(auto& b:bodies_)bound(b,spatial_);

        timer.mark(stats_.trace.warm);
        float remaining=h;
        sweptStarts.clear();continuous=true;
        // At each solid impact move the whole scene to time of impact, solve
        // the contact, then recast the remaining time with the new velocities.
        // Reports for sensors beyond that first hit would lie on a stale path.
        for(int pass=0;pass<24&&swept&&remaining>1e-9f;++pass){
            Impact first{0,0,2,{},{}};
            sensors.clear();
            broadphase(remaining);
            for(auto [i,k]:pairs){
                if(!bodies_[i].ccd)std::swap(i,k);
                const auto& a=bodies_[i];const auto& b=bodies_[k];
                if(sleepingPair(a,b))continue;
                const V3 relative=a.speed-b.speed;
                if(dot(relative,relative)<1e-12f&&rateBound(a,remaining)==0&&rateBound(b,remaining)==0)continue;
                float t{};V3 n,point;
                ++stats_.sweeps;
                if(!sweepBodies(a,b,spatial_,remaining,t,n,point))continue;
                if(b.mode==2)sensors.push_back({i,k,t,n,point});
                else if(t<first.t){
                    // Resting constraints already solved above must not consume
                    // the entire CCD budget in repeated zero-time hits.
                    const Key key{std::min(a.id,b.id),std::max(a.id,b.id)};
                    const auto it=t==0?supportAt(key):active.end();
                    if(it!=active.end()&&it->first==key&&
                       dot(speedAt(a,point-a.center)-speedAt(b,point-b.center),n)<.1f)continue;
                    first={i,k,t,n,point};
                }
            }
            std::stable_sort(sensors.begin(),sensors.end(),[](auto& a,auto& b){return a.t<b.t;});
            const float elapsed=float(s)*h+h-remaining;
            for(const auto& impact:sensors){
                if(impact.t>first.t)break;
                const auto& a=bodies_[impact.a];const auto& b=bodies_[impact.b];
                const float t=remaining*impact.t;
                record(a,b,impact.point,impact.n,0,(elapsed+t)/dt);
            }
            if(first.t>1)break;
            auto& a=bodies_[first.a];auto& b=bodies_[first.b];
            const float travel=remaining*first.t;
            advanceAll(travel);
            remaining-=travel;
            Hit hit{first.n,0};
            V3 p=first.point;
            // At zero time one child may already rest on the surface while
            // another is still closing. Keep the child selected by the sweep;
            // selecting the deepest overlap again can discard that impulse.
            // Position projection below clears any residual interpenetration.
            if(first.t==0&&!a.geometry&&!b.geometry)contactBodies(a,b,spatial_,hit,p);
            if(a.asleep)wake(a);
            if(b.asleep)wake(b);
            const float normal=resolveImpact(a,b,hit,p,spatial_,h);
            record(a,b,p,hit.n,normal,(elapsed+travel)/dt);
            for(int iteration=0;iteration<3;++iteration)jointPass(false);
            bound(a,spatial_);bound(b,spatial_);
            if(first.t==0&&normal==0)break;
        }
        advanceAll(remaining);
        for(auto& link:links)if(link.joint->wrap)
            routeCable(*link.joint,*link.a,*link.b,bodies_,spatial_);

        continuous=false;
        now.clear();
        size_t warm=0;
        rows.clear();
        broadphase(0);
        stats_.candidates+=unsigned(pairs.size());
        const float fraction=float(s+1)/float(steps);
        now.reserve(contacts_.size());
        for(auto [i,j]:pairs){
            auto& a=bodies_[i];auto& b=bodies_[j];
            const std::pair key{a.id,b.id};
            if(sleepingPair(a,b)&&wasTouching(key)){
                now.push_back(key);
                continue;
            }
            Hit hit;V3 point;
            if(!contactBodies(a,b,spatial_,hit,point))continue;
            now.push_back(key);
            if(a.mode==2||b.mode==2){
                record(a,b,point,hit.n,0,fraction);
                continue;
            }
            if(a.asleep)wake(a);
            if(b.asleep)wake(b);
            const float closing=dot(speedAt(a,point-a.center)-speedAt(b,point-b.center),hit.n);
            const float rest=std::max(std::abs(a.gravity),std::abs(b.gravity))*h*1.5f;
            ContactRow row{hit,point,{},closing>rest?closing*std::max(a.bounce,b.bounce):0,0};
            while(warm<active.size()&&active[warm].first<key)++warm;
            if(warm<active.size()&&active[warm].first==key&&dot(active[warm].second.normal,hit.n)>.995f){
                const auto& old=active[warm].second;
                row.normal=old.impulse;
                row.friction=old.tangent;
                row.moment=old.moment;
            }
            rows.push_back({i,j,row});
        }
        timer.mark(stats_.trace.collision);
        supports_.clear();
        {
            team.recruit(stats_.blockingBarriers>=2?1u:lanes,rows.size());
            plan.prepare(bodies_,rows,stats_);
            if(links.empty()&&!onTerrain)solveColumns(bodies_,rows);
            stats_.contacts=unsigned(now.size());
            stats_.maxPenetration=stats_.maxResidual=0;
            supported.clear();
            if(onTerrain)for(std::size_t i=0;i<bodies_.size();++i)
                if(bodies_[i].mode==1)supported.push_back(i);
            // Resolve densely compressed contacts further when the usual six
            // projection sweeps leave excessive penetration. Do not overdrive
            // coupled joints, terrain or the restitution pass.
            const bool dense=rows.size()>=256&&links.empty()&&!onTerrain;
            // Projection can push a third body into a neighbour that was
            // separated at the start of the substep. Refresh compressed
            // manifolds, including previously absent wall contacts. Rebuild
            // the colouring after the merge, before any lane writes again.
            auto refresh=[&]{
                broadphase(0);
                stats_.candidates+=unsigned(pairs.size());
                const size_t prior=rows.size(),priorKeys=now.size();
                size_t cursor=0;
                for(auto [i,j]:pairs){
                    auto& a=bodies_[i];auto& b=bodies_[j];
                    if(a.mode==2||b.mode==2||sleepingPair(a,b))continue;
                    const Key pair{a.id,b.id};
                    while(cursor<priorKeys&&now[cursor]<pair)++cursor;
                    if(cursor<priorKeys&&now[cursor]==pair)continue;
                    Hit hit;V3 point;
                    if(!contactBodies(a,b,spatial_,hit,point)||hit.penetration<=tolerance)continue;
                    if(a.asleep)wake(a);
                    if(b.asleep)wake(b);
                    now.push_back(pair);
                    // Projection-created contact is inelastic. The original
                    // restitution impulse has already been taken this tick.
                    rows.push_back({i,j,ContactRow{hit,point}});
                }
                if(rows.size()==prior)return;
                for(size_t k=prior;k<rows.size();++k){
                    auto& item=rows[k];
                    auto& a=bodies_[item.a];auto& b=bodies_[item.b];
                    relax(a,b,item.row,spatial_,h);
                    record(a,b,item.row.point,item.row.hit.n,item.row.normal,fraction);
                    ++stats_.serialRows;
                }
                std::inplace_merge(now.begin(),now.begin()+priorKeys,now.end());
                std::inplace_merge(rows.begin(),rows.begin()+prior,rows.end(),
                    [](const auto& a,const auto& b){return a.a==b.a?a.b<b.b:a.a<b.a;});
                stats_.contacts=unsigned(now.size());
                plan.prepare(bodies_,rows,stats_);
            };
            int projections=6,limit=40;
            for(int pass=0;pass<limit;++pass){
                std::size_t keep=0;
                for(auto i:supported){
                    auto& b=bodies_[i];
                    GroundPatch patch;
                    if(!groundContact(terrain,b,patch))continue;
                    b.disturbed=true;
                    supported[keep++]=i;
                    const auto soil=soilSample(terrain,patch.point);
                    ground.friction=.85f*soil.grip;
                    const float impulse=resolve(ground,b,{patch.normal,patch.depth},patch.point,true,h);
                    if(pass==0){
                        now.emplace_back(terrainSupport,b.id);
                        record(ground,b,patch.point,patch.normal,impulse,fraction);
                        if(soil.mud>0&&impulse>0){
                            const V3 v=speedAt(b,patch.point-b.center);
                            const float slip=magnitude(v-patch.normal*dot(v,patch.normal));
                            soil_.press(patch.point,b.axes[2],2*b.half.x,2*b.half.z,impulse/h,slip,h);
                        }
                    }
                }
                supported.resize(keep);
                const int phase=pass<projections?std::min(pass,5):6;
                auto [error,depth]=plan.solve(team,stats_,bodies_,rows,spatial_,h,phase);
                if(dense&&pass==5&&depth>.003f){
                    refresh();
                    projections=14;
                }
                if(dense&&pass==13&&depth>.002f){
                    refresh();
                    projections=24;
                }
                if(dense&&pass==39&&error>.001f)limit=72;
                // Publish events only on the simulation thread in canonical order.
                if(pass==0)for(const auto& item:rows){
                    const auto& r=item.row;
                    record(bodies_[item.a],bodies_[item.b],r.point,r.hit.n,r.normal,fraction);
                }
                if(pass<projections){
                    jointPass(true,(pass&1)!=0);
                    jointPass(false,(pass&1)!=0);
                    if(onTerrain||!rows.empty())stats_.maxPenetration=depth;
                }
                if(!rows.empty()||!links.empty()||!supported.empty())++stats_.iterations;
                if(pass+1>=projections&&(error<1e-5f||!links.empty()||!supported.empty()))break;
            }
        }
        timer.mark(stats_.trace.solve);
        for(const auto& item:rows){
            auto& a=bodies_[item.a];auto& b=bodies_[item.b];
            const auto& row=item.row;
            const auto v=speedAt(a,row.point-a.center)-speedAt(b,row.point-b.center);
            const float residual=dot(v,row.hit.n)+row.rebound;
            stats_.maxResidual=std::max(stats_.maxResidual,row.normal>0?std::abs(residual):residual);
            if(row.normal>0&&row.rebound==0&&!a.activeDrive&&!b.activeDrive&&
               !a.driven&&!b.driven&&std::isfinite(row.normal)){
                supports_.emplace_back(std::pair{a.id,b.id},detail::Support{
                    row.hit.n,row.point,row.friction,row.normal,h,row.moment});
            }
        }
        if(onTerrain)std::sort(now.begin(),now.end());
        if(!sweptStarts.empty()){
            const auto end=contacts_.size();
            contacts_.insert(contacts_.end(),sweptStarts.begin(),sweptStarts.end());
            std::inplace_merge(contacts_.begin(),contacts_.begin()+end,contacts_.end());
        }
        size_t cursor=0;
        for(auto p:contacts_){
            while(cursor<now.size()&&now[cursor]<p)++cursor;
            if(cursor==now.size()||now[cursor]!=p)events.push_back({p.first,p.second,false,{},{},0,fraction});
        }
        contacts_.swap(now);nextContact=0;
        updateSleep(h);
        if(onTerrain)soil_.advance(terrain,h);
        for(auto& link:links)if(link.joint->kind==5){
            auto& j=*link.joint;
            j.tension=j.axialImpulse/h;
            if(j.wrap)routeCable(j,*link.a,*link.b,bodies_,spatial_);
        }
        for(auto& b:bodies_)bound(b,spatial_);
    }
    if(stats_.blockingBarriers>=2){
        workerBackoff_=std::min(workerBackoff_+1,4u);
        workerCooldown_=1u<<workerBackoff_;
    }else if(stats_.parallelBatches&&workerBackoff_)--workerBackoff_;
    for(auto& b:bodies_)if(b.mode==1){
        if(b.rotate)b.angles=readAngles(b,spatial_);
        if(spatial_){
            auto& o=world.space.objects[b.index];o.pos=b.center;
            if(b.rotate)o.rotation=b.angles;
        }else {
            auto& e=world.entities[b.index];
            e.x=b.center.x;e.y=b.center.y;e.vx=b.speed.x;e.vy=b.speed.y;
            if(b.rotate){e.angle=b.angles.z;e.spin=omegaOf(b).z/deg;}
        }
    }
}
bool Simulation::impulseAt(int id,V3 momentum,V3 worldPoint){
    auto* b=lookup(bodies_,id);
    if(!b||b->invMass==0||!valid(momentum)||!valid(worldPoint))return false;
    if(!spatial_){momentum.z=0;worldPoint.z=0;}
    if(momentum!=V3{})wake(*b);
    push(*b,worldPoint-b->center,momentum);
    bound(*b,spatial_);
    return true;
}
bool Simulation::torqueImpulse(int id,V3 angularMomentum){
    auto* b=lookup(bodies_,id);
    if(!b||!b->rotate||!valid(angularMomentum))return false;
    if(angularMomentum!=V3{})wake(*b);
    angularPush(*b,angularMomentum,false);
    bound(*b,spatial_);
    return true;
}
bool Simulation::angularVelocity(int id,V3 speed){
    auto* b=lookup(bodies_,id);
    if(!b||!b->rotate||!valid(speed))return false;
    if(speed!=V3{})wake(*b);
    b->momentum=momentumOf(*b,speed*deg);
    bound(*b,spatial_);
    return true;
}
V3 Simulation::angularVelocity(int id)const{
    const auto* b=lookup(bodies_,id);
    return b?omegaOf(*b)*(1.f/deg):V3{};
}
bool Simulation::motor(int owner,float speedDeg,float maxTorque){
    if(!std::isfinite(speedDeg)||!std::isfinite(maxTorque)||std::abs(speedDeg)>9000||
       maxTorque<0||maxTorque>1e6f)return false;
    bool changed=false;
    for(auto& j:joints_)if(j.owner==owner&&j.kind==0){
        j.motorSpeed=speedDeg*deg;j.torque=maxTorque;changed=true;
    }
    return changed;
}
bool Simulation::winch(int owner,float action){
    if(!std::isfinite(action)||action<-2||action>2||action!=std::floor(action))return false;
    for(auto& j:joints_)if(j.owner==owner&&j.winch){
        if(action==-2){
            j.attached=false;j.pins.clear();
            j.action=j.axialImpulse=j.tension=0;
            return true;
        }
        if(action==2){
            if(j.attached)return true;
            const Body anchor;
            const auto* a=lookup(bodies_,owner);
            const auto* b=j.target?lookup(bodies_,j.target):&anchor;
            if(!a||!b)return false;
            // A failed latch leaves both attachment and drum unchanged.
            Joint candidate=j;candidate.attached=true;
            if(!routeCable(candidate,*a,*b,bodies_,spatial_))return false;
            const float distance=cableLength(candidate,cableEnd(*a,j.localA),cableEnd(*b,j.localB));
            if(distance>j.maxLength)return false;
            candidate.length=std::max(j.length,distance);
            candidate.action=candidate.axialImpulse=candidate.tension=0;
            j=std::move(candidate);
            return true;
        }
        if(!j.attached&&action!=0)return false;
        j.action=action;
        return true;
    }
    return false;
}
std::vector<Cable> Simulation::cables()const{
    std::vector<Cable> result;
    const Body anchor;
    for(const auto& j:joints_)if(j.kind==5){
        const auto* a=lookup(bodies_,j.owner);
        const auto* b=j.target?lookup(bodies_,j.target):&anchor;
        if(!a||!b)continue;
        const V3 from=cableEnd(*a,j.localA),to=cableEnd(*b,j.localB);
        auto& entry=result.emplace_back();
        entry.owner=j.owner;entry.slot=j.slot;
        entry.length=j.length;entry.distance=cableLength(j,from,to);
        entry.winch=j.winch;entry.attached=j.attached;entry.wrapped=!j.pins.empty();
        entry.tension=j.attached?j.tension:0;
        entry.points.reserve(j.pins.size()+2);
        entry.points.push_back(from);
        for(auto& p:j.pins)entry.points.push_back(p.point);
        entry.points.push_back(to);
    }
    return result;
}
bool Simulation::releaseJoint(int owner){
    return std::erase_if(joints_,[owner](const Joint& j){return j.owner==owner;})!=0;
}
bool Simulation::gravity(int owner,float y){
    auto* b=lookup(bodies_,owner);
    if(!b||b->invMass==0||!std::isfinite(y)||std::abs(y)>1e5f)return false;
    if(b->gravity!=y)wake(*b);
    b->gravity=y;
    gravity_[owner]=y;return true;
}
bool Simulation::impulse(int id,V3 momentum){
    auto* b=lookup(bodies_,id);
    if(!b||b->invMass==0||!valid(momentum))return false;
    if(momentum!=V3{})wake(*b);
    b->speed=clipSpeed(b->speed+momentum*b->invMass,spatial_);
    return true;
}
bool Simulation::velocity(int id,V3 speed){
    auto* b=lookup(bodies_,id);
    if(!b||b->invMass==0||!valid(speed))return false;
    if(speed!=b->speed)wake(*b);
    b->speed=clipSpeed(speed,spatial_);
    return true;
}
V3 Simulation::velocity(int id) const{
    auto* b=lookup(bodies_,id);
    return b?b->speed:V3{};
}
bool Simulation::grounded(int id) const{
    auto* b=lookup(bodies_,id);
    return b&&b->grounded;
}
bool Simulation::pose(int id,BodyPose& out) const{
    out={};
    auto* b=lookup(bodies_,id);
    if(!b)return false;
    out.center=b->center;out.angles=readAngles(*b,spatial_);
    out.right=b->axes[0];out.up=b->axes[1];out.forward=b->axes[2];
    out.velocity=b->speed;out.angularVelocity=omegaOf(*b)*(1.f/deg);
    out.dynamic=b->mode==1;
    if(b->invMass>0)out.mass=1.f/b->invMass;
    return true;
}
V3 Simulation::pointVelocity(int id,V3 worldPoint) const{
    if(!valid(worldPoint))return {};
    const auto* b=lookup(bodies_,id);
    if(!spatial_)worldPoint.z=0;
    return b?speedAt(*b,worldPoint-b->center):V3{};
}
float Simulation::inverseMassAt(int id,V3 worldPoint,V3 unitDirection) const{
    const auto* b=lookup(bodies_,id);
    if(!b||!valid(worldPoint)||!valid(unitDirection))return 0;
    if(!spatial_)worldPoint.z=unitDirection.z=0;
    if(dot(unitDirection,unitDirection)<1e-12f)return 0;
    return effective(*b,worldPoint-b->center,normalized(unitDirection));
}
int Simulation::raycast(V3 origin,V3 direction,float range,int ignore) const{
    RayHit result;
    return raycastHit(origin,direction,range,result,ignore,true)?result.id:0;
}
bool Simulation::raycastHit(V3 origin,V3 direction,float range,RayHit& out,int ignore,bool sensors) const{
    out={};
    if(!valid(origin)||!valid(direction)||!std::isfinite(range)||range<0)return false;
    if(!spatial_)origin.z=direction.z=0;
    const float d=dot(direction,direction);
    if(d<1e-12f)return false;
    const V3 unit=direction*(1.f/std::sqrt(d));
    for(const auto& b:bodies_)if(b.id!=ignore&&(sensors||b.mode!=2)){
        for(std::size_t i=0;i<partCount(b);++i){
            V3 n;float t{};
            if(!surfaceRay(child(b,i),origin,unit,range,spatial_,t,n))continue;
            if(out.id&&t>=range)continue;
            out={b.id,origin+unit*t,n,t};range=t;
        }
    }
    return out.id!=0;
}
std::vector<int> Simulation::overlap(V3 center,float radius,int ignore) const{
    std::vector<int> ids;
    if(!valid(center)||!std::isfinite(radius)||radius<0)return ids;
    if(!spatial_)center.z=0;
    Body probe;
    probe.center=center;probe.sphere=true;probe.radius=radius;probe.bounds={radius,radius,radius};
    for(const auto& b:bodies_)if(b.id!=ignore){
        Hit hit;V3 point;
        if(contactBodies(probe,b,spatial_,hit,point))ids.push_back(b.id);
    }
    return ids;
}
} // namespace fuya::studio::physics

namespace fuya::studio::physics {
namespace {
// World-oriented vertices about the hub. The flat tread spans both inner
// rings. A bevel on each shoulder connects it to the two solid sidewalls.
// The wheel is rotationally symmetric for contact; only steering and camber
// turn its axes, so spinning does not introduce artificial bumps on flats.
detail::Hull tireHull(V3 axle,V3 up,float radius,float halfWidth){
    constexpr unsigned segments=24;
    constexpr float sector=2*std::numbers::pi_v<float>/segments;
    const V3 forward=normalized(cross(axle,up));
    const float bevel=.30f*std::min(halfWidth,radius*.5f);
    detail::Hull hull;
    hull.points.reserve(segments*4);
    hull.faces.reserve(segments*3+2);
    hull.edges.reserve(segments*7);
    auto radial=[&](float theta){return up*std::cos(theta)+forward*std::sin(theta);};
    auto plane=[&](V3 n,float h){
        const float len=magnitude(n);
        hull.faces.push_back({n*(1.f/len),h/len,{}});
    };
    const float cosine=std::cos(.5f*sector);
    plane(axle,halfWidth);plane(axle*(-1.f),halfWidth);
    for(unsigned i=0;i<segments;++i){
        const V3 ray=radial(i*sector);
        for(float side:{-1.f,1.f}){
            const V3 across=axle*side;
            const V3 inner=across*(halfWidth-bevel)+ray*radius;
            const V3 outer=across*halfWidth+ray*(radius-bevel);
            hull.points.push_back(side<0?outer:inner);
            hull.points.push_back(side<0?inner:outer);
        }
        const V3 tread=radial((i+.5f)*sector);
        plane(tread,radius*cosine);
        for(float side:{-1.f,1.f})plane(tread+axle*(side*cosine),(radius+halfWidth-bevel)*cosine);
        for(unsigned j=0;j<4;++j){
            const unsigned index=4*i+j;
            hull.edges.emplace_back(index,(index+4)%(4*segments));
            if(j<3)hull.edges.emplace_back(index,index+1);
        }
    }
    return hull;
}

// Sweep the actual convex wheel against a solid child. SAT gives a lower
// bound on the time of contact for every separating axis. Sphere/edge axes
// change as we advance and are therefore rebuilt at the candidate pose.
bool sweepTire(const Body& surface,Body tire,V3 movement,float& time,Hit& hit,V3& point){
    const V3 start=tire.center;
    time=0;
    // A large road slab commonly encloses the complete wheel sweep on two
    // local axes. Its remaining slab is then the exact separating axis.
    // Still use the actual oriented tread support, including shoulder bevel.
    if(!surface.hull&&!surface.sphere){
        int plane=-1;
        const V3 offset=start-surface.center;
        for(int i=0;i<3;++i){
            const V3 axis=surface.axes[i];
            const float span=std::max(std::abs(dot(offset,axis)),std::abs(dot(offset+movement,axis)));
            if(span+tire.radius<=halfSize(surface,i))continue;
            if(plane>=0){plane=-1;break;}
            plane=i;
        }
        if(plane>=0){
            const V3 axis=surface.axes[plane];
            const float p=dot(offset,axis);
            const float distance=std::abs(p)-halfSize(surface,plane);
            if(distance>=0){
                const V3 n=axis*(p>=0?1.f:-1.f);
                const float support=projectOnto(tire,n).lo,faceDistance=extent(surface,n);
                const float gap=dot(offset,n)+support-faceDistance;
                const float closing=-dot(movement,n);
                if(gap>1e-5f){
                    if(closing<=0||gap>closing+1e-5f)return false;
                    time=std::min(1.f,gap/closing);
                    tire.center=start+movement*time;
                }
                hit={n,faceDistance-(dot(tire.center-surface.center,n)+support)};
                point=featurePoint(surface,tire,hit);
                return true;
            }
        }
    }
    for(int pass=0;pass<16;++pass){
        tire.center=start+movement*time;
        float step=0;
        if(!featureTest(surface,tire,true,hit,movement,0,&step,1-time))return false;
        if(hit.penetration>=-1e-5f){
            point=featurePoint(surface,tire,hit);
            return true;
        }
        if(step<=0||time+step<=time)return false;
        time=std::min(time+step,1.f);
    }
    return false;
}
}

WheelHit Simulation::wheelContact(const Terrain& terrain,int ignore,V3 mount,V3 axle,V3 up,float radius,float width,
                                  float rest,float travel,float h)const{
    WheelHit result;
    const auto* car=lookup(bodies_,ignore);
    if(!car)return result;
    const auto hull=tireHull(axle,up,radius,.5f*width);
    Body tire;
    tire.hull=&hull;
    const V3 droop=mount-up*rest;
    const float stroke=travel+std::min(rest-travel,.35f*radius);
    const float bound=std::hypot(radius,.5f*width);
    tire.radius=bound;
    const V3 mid=droop+up*(stroke*.5f);
    const V3 rim=V3{bound,bound,bound}+absolute(up)*(.5f*stroke);
    result.tread=terrainWheel(terrain,tire,droop,up,radius,travel);
    std::size_t supportingPart{};
    // Locate the highest tread contact first. Then sweep from the resulting
    // hub pose along the wheel's motion to catch a separate side impact, even
    // when both surfaces are children of a single compound body.
    for(bool side:{false,true}){
        tire.center=droop+up*(side?std::min(travel,result.tread.distance):stroke);
        const V3 hubSpeed=speedAt(*car,tire.center-car->center);
        for(const auto& b:bodies_){
            if(b.id==ignore||b.mode==2)continue;
            const V3 groundSpeed=speedAt(b,tire.center-b.center);
            const V3 motion=side?(hubSpeed-groundSpeed)*h:up*(-stroke);
            const V3 span=absolute(b.center-mid);
            const V3 reach=b.bounds+rim+(side?absolute(motion):V3{});
            if(span.x>reach.x||span.y>reach.y||span.z>reach.z)continue;
            for(std::size_t i=0;i<partCount(b);++i){
                if(side&&result.tread.id==b.id&&supportingPart==i)continue;
                Hit hit;
                V3 point;
                float time{};
                if(!sweepTire(child(b,i),tire,motion,time,hit,point))continue;
                const float axis=dot(hit.n,up);
                if(!side){
                    if(axis<.4f||hit.n.y<.2f||up.y<.25f)continue;
                    const float compressed=stroke*(1-time)+std::max(0.f,hit.penetration)/axis;
                    if(compressed>travel+.5f*radius)continue;
                    if(!result.tread.id||compressed>result.tread.distance){
                        result.tread={b.id,point,hit.n,compressed};
                        supportingPart=i;
                    }
                }else if(axis<.4f&&axis>-.7f){
                    // A negative gap is a speculative constraint. It only
                    // removes the velocity that would penetrate this tick.
                    const float depth=time>0?dot(motion,hit.n)*time:std::max(0.f,hit.penetration);
                    if(!result.wall.id||depth>result.wall.distance)
                        result.wall={b.id,point+groundSpeed*(h*time),hit.n,depth};
                }
            }
        }
    }
    return result;
}
} // namespace fuya::studio::physics
