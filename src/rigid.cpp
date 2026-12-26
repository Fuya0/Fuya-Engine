#include "fuya/rigid.hpp"

#include <cmath>
#include <numbers>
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
               Vec2 cursor,float dt) {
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
    simulate(fx,scene,dt,out);
    fx.resolve(dt,out);
    if(launcher) {
        finishShot(fx,*launcher,dt,recall,width,height);
        out.outOfShots=scene.ammo>0&&w.shots>=scene.ammo&&!w.inFlight&&
                       w.cooldown<=0&&state.fuses.empty();
    }
    return out;
}
} // namespace fuya::studio::rigid
