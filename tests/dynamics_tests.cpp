#include "fuya/dynamics.hpp"
#include "fuya/rigid.hpp"
#include <numbers>
#include <iostream>
#include <stdexcept>
#include <limits>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <filesystem>
#if defined(_M_X64) || defined(__SSE2__)
#include <xmmintrin.h>
#endif
#include <fstream>
#include <iomanip>
#include <string_view>

namespace {
using namespace fuya::studio;
using R=Role3D;
constexpr float dt=1.f/120;
void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
int add(Space& s,R role,V3 pos,V3 size,float mass=12){
    Object3D o;
    o.id=s.nextId();o.role=role;o.pos=pos;o.size=size;o.mass=mass;
    s.objects.push_back(o);return o.id;
}
void start(Dynamics& sim,const Space& s){
    std::string err;
    if(!sim.build(s,err))throw std::runtime_error(err);
}
void move(Dynamics& sim,Space& s,int id,int steps,V3 v={}){
    for(int i=0;i<steps;++i){sim.drive(id,v);sim.step(s,dt);}
}
void switchedLayerCapacity(){
    World w;
    w.space.scripted=true;
    w.space.enabled=false;
    auto& obj=w.space.objects.emplace_back();
    obj.id=1;obj.behaviors.push_back(makeComponent(ComponentKind::Body,true));
    auto c=makeComponent(ComponentKind::Body,false);
    for(size_t i=0;i<physics::maxBodies;++i){
        auto& e=w.entities.emplace_back();
        e.id=int(i+1);e.behaviors.push_back(c);
    }
    physics::Simulation sim;
    sim.reset(w);
    auto& extra=w.entities.emplace_back();
    extra.id=int(physics::maxBodies+1);
    extra.behaviors.push_back(c);
    bool resetRejected=false,stepRejected=false;
    try{sim.step(w,{},dt);}catch(const std::length_error&){stepRejected=true;}
    try{sim.reset(w);}catch(const std::length_error&){resetRejected=true;}
    check(stepRejected&&resetRejected,"dormant 3D layer bypassed 2D capacity");
}
void boundBodyStep(){
    World w;
    w.space.enabled=w.space.scripted=true;
    for(int i=0;i<12;++i){
        auto& o=w.space.objects.emplace_back();
        o.id=2+i*9;o.pos={0,float(i)-.5f,0};o.size={1,1,1};
        auto body=makeComponent(ComponentKind::Body,true);
        body.params["mode"]=i?1:0;body.params["rotate"]=1;
        body.params["gravity"]=-9.81;body.params["bounce"]=0;
        if(i==9){o.pos={3,4,0};body.params["shape"]=1;}
        o.behaviors.push_back(std::move(body));
        if(i==8)o.behaviors.push_back(makeComponent(ComponentKind::Drive,true));
        if(i==10){
            o.pos={5,2,0};
            auto hinge=makeComponent(ComponentKind::Joint,true);
            hinge.params["ay"]=1;hinge.params["bx"]=5;hinge.params["by"]=3;
            o.behaviors.push_back(std::move(hinge));
        }
    }
    physics::Simulation live;
    live.reset(w);
    auto bound=live;auto level=w;
    for(int i=0;i<180;++i){
        auto change=[&](World& state){
            auto& o=state.space.objects;
            if(i==12)o[6].visible=false;
            if(i==20)o[6].visible=true;
            if(i==32)o[4].size.x=1.5f;
            if(i==35)std::swap(o[1],o[5]);
            if(i==46)o[8].behaviors.back().params["speed"]=2;
            if(i==50)o[9].behaviors.push_back(makeComponent(ComponentKind::Collider,true));
            if(i==54)o[9].behaviors.back().params["x"]=.2;
            if(i==56)o[2].rotation={0,10,0};
            if(i==60)o[9].behaviors.pop_back();
            if(i==70)o[3].pos={0,16,1};
            if(i==86)o.pop_back();
            if(i==110)o[4].behaviors.front().params["mass"]=3;
        };
        change(w);change(level);
        if(i==41){
            check(live.gravity(11,-1)&&bound.gravity(11,-1),"bound gravity");
            check(live.impulse(20,{0,3,0})&&bound.impulse(20,{0,3,0}),"bound impulse");
        }
        if(i==48)check(live.motor(92,30,5)&&bound.motor(92,30,5),"bound joint motor");
        if(i==95)check(live.releaseJoint(92)&&bound.releaseJoint(92),"bound joint release");
        Pad pad;pad.up=i>=40&&i<60;
        live.step(w,pad,dt);
        // A parameter edit uses the ordinary path once before binding again.
        if(i==110)bound.step(level,pad,dt);else bound.stepBound(level,pad,dt);
        check(live.touching()==bound.touching()&&live.events.size()==bound.events.size(),
              "bound contact stream changed");
        for(size_t k=0;k<live.events.size();++k){
            const auto& a=live.events[k];const auto& b=bound.events[k];
            check(a.a==b.a&&a.b==b.b&&a.began==b.began&&a.impulse==b.impulse&&
                  a.fraction==b.fraction&&a.normal==b.normal&&a.point==b.point,"bound event diverged");
        }
        for(const auto& o:w.space.objects){
            const auto* peer=level.space.find(o.id);
            check(peer&&peer->pos==o.pos&&peer->rotation==o.rotation&&
                  live.velocity(o.id)==bound.velocity(o.id)&&
                  live.angularVelocity(o.id)==bound.angularVelocity(o.id)&&
                  live.sleeping(o.id)==bound.sleeping(o.id),"bound state diverged");
        }
    }
    auto saved=bound;auto rewind=level;
    saved.stepBound(rewind,{},dt);bound.step(level,{},dt);
    check(rewind.space.objects==level.space.objects,"bound rewind diverged");
}
void adjacentBodySettings(){
    World w;
    w.space.enabled=w.space.scripted=true;
    for(int id=1;id<=5;++id){
        auto& o=w.space.objects.emplace_back();
        o.id=id;o.pos={10.f*id,0,0};o.size={.25f,.25f,.25f};
        auto b=makeComponent(ComponentKind::Body,true);
        b.params["mode"]=1;b.params["gravity"]=0;b.params["mass"]=2;
        b.params["vz"]=id;
        o.behaviors.push_back(b);
    }
    auto params=[&](int id)->auto&{return w.space.objects[id-1].behaviors[0].params;};
    params(3)["mass"]=4;
    physics::Simulation sim;
    sim.reset(w);
    check(sim.gravity(2,-12),"per-instance gravity override");
    sim.step(w,{},dt);
    for(int id=1;id<=5;++id){
        check(sim.impulse(id,{4,0,0}),"missing adjacent body");
        const auto v=sim.velocity(id);
        check(v.z==float(id)&&v.x==(id==3?1.f:2.f)&&std::abs(v.y-(id==2?-12.f*dt:0.f))<1e-5f,
              "settings leaked across adjacent bodies");
    }
    params(1)["mode"]=0;
    params(3)["mass"]=2;
    params(4)["mass"]=8;
    sim.step(w,{},dt);
    check(!sim.impulse(1,{4,0,0}),"mode edit ignored");
    for(int id=2;id<=5;++id){
        const auto before=sim.velocity(id);
        check(sim.impulse(id,{4,0,0})&&sim.velocity(id).x-before.x==(id==4?.5f:2.f),
              "stale mass after live edit");
    }
}
// All distances are metres. Sample the full trace and the last two seconds
// separately: projection can conceal large residual velocity in an idle chain.
void jointStability(){
    auto body=[](World& w,int kind,int target,V3 pos,float gravity=-9.81f)->Component&{
        w.space.enabled=w.space.scripted=true;
        auto& o=w.space.objects.emplace_back();
        o.id=int(w.space.objects.size());o.size={.1f,.1f,.1f};o.pos=pos;
        auto b=makeComponent(ComponentKind::Body,true);
        b.params["rotate"]=1;b.params["angularDrag"]=0;b.params["ccd"]=0;
        b.params["gravity"]=gravity;b.params["mass"]=1;b.params["mode"]=1;
        o.behaviors.push_back(b);
        auto j=makeComponent(ComponentKind::Joint,true);
        j.params["kind"]=kind;j.params["target"]=target;
        o.behaviors.push_back(j);return o.behaviors.back();
    };
    auto norm=[](V3 v){
        const auto n=std::hypot(v.x,v.y,v.z);
        check(std::isfinite(n),"non-finite joint state");return n;
    };
    for(int kind:{0,1,2,3,5}){
        World w;physics::Simulation sim;
        const int count=kind==2||kind==5?24:12;
        for(int i=1;i<=count;++i){
            auto& j=body(w,kind,i-1,{0,.5f-i,0});
            if(kind==1||kind==5){
                j.params["length"]=i==1?.5:1;j.params["stiffness"]=0;
            }else{
                j.params["ay"]=.5;j.params["by"]=i==1?0:-.5;
            }
        }
        if(count==12)w.space.objects.back().behaviors[0].params["mass"]=4;
        sim.reset(w);
        float peak=0,drift=0,speed=0;
        for(int tick=0;tick<1200;++tick){
            sim.step(w,{},dt);
            for(int i=1;i<=count;++i){
                const float e=norm(w.space.objects[i-1].pos-V3{0,.5f-i,0});
                peak=std::max(peak,e);
                if(tick>=960){
                    speed=std::max(speed,norm(sim.velocity(i)));
                    drift=std::max(drift,e);
                }
            }
        }
        std::cout<<"joint_chain kind="<<kind<<" links="<<count<<" peak_m="<<peak
                 <<" rest_error_m="<<drift<<" rest_speed_mps="<<speed<<'\n';
        check(peak<.06f&&drift<.001f&&speed<.0001f,"loaded joint chain did not settle");
        auto backup=w;
        auto restored=sim;
        for(auto* s:{&sim,&restored})check(s->impulse(count,{.2f,0,0}),"chain impulse");
        for(int tick=0;tick<60;++tick){
            sim.step(w,{},dt);restored.step(backup,{},dt);
            for(int i=1;i<=count;++i)
                check(w.space.objects[i-1].pos==backup.space.objects[i-1].pos&&
                      sim.velocity(i)==restored.velocity(i),"joint cache changed on rewind");
        }
    }
    float peakGap=0,peakSpeed=0;
    for(int kind:{0,2,3}){
        World w;physics::Simulation sim;
        auto& j=body(w,kind,0,{-1,-1,0},0);
        j.params["ax"]=1;j.params["ay"]=1;
        sim.reset(w);check(sim.impulse(1,{12,12,0}),"radial impulse");
        for(int tick=0;tick<120;++tick){
            sim.step(w,{},dt);
            physics::BodyPose p;check(sim.pose(1,p),"missing eccentric body");
            peakGap=std::max(peakGap,norm(p.center+p.right+p.up));
            peakSpeed=std::max(peakSpeed,norm(p.velocity));
        }
    }
    std::cout<<"joint_eccentric peak_m="<<peakGap<<" peak_speed_mps="<<peakSpeed<<'\n';
    check(peakGap<.0001f&&peakSpeed<.001f,"eccentric anchor leaked radial motion");
    // The angular limit must not displace an eccentric anchor. Exercise both
    // 120 Hz and 60 Hz external steps with the same internal motor budget.
    for(float step:{dt,2*dt}){
        World trial;physics::Simulation driven;
        auto& hinge=body(trial,0,0,{});
        hinge.params["axis"]=2;hinge.params["ay"]=1;hinge.params["by"]=1;
        hinge.params["limit"]=1;hinge.params["min"]=-45;hinge.params["max"]=45;
        trial.space.objects.front().size={.25f,2,.25f};
        driven.reset(trial);
        float drift=0,lo=0,hi=0;
        for(int tick=0;tick<7200;++tick){
            if(tick%120==0)
                check(driven.motor(1,(tick/120)%2?-120.f:120.f,80),"motor reversal");
            driven.step(trial,{},step);
            physics::BodyPose p;check(driven.pose(1,p)&&std::isfinite(p.angles.z),"hinge pose");
            drift=std::max(drift,norm(p.center+p.up-V3{0,1,0}));
            lo=std::min(lo,p.angles.z);hi=std::max(hi,p.angles.z);
        }
        std::cout<<"joint_motor step_s="<<step<<" peak_m="<<drift<<" min_deg="<<lo<<" max_deg="<<hi<<'\n';
        check(drift<.00002f&&lo>=-45.01f&&lo< -44.9f&&hi>44.9f&&hi<=45.01f,"motor anchor drift or limit");
    }
    World w;physics::Simulation sim;
    auto& spring=body(w,4,0,{0,-3,0},-10);
    spring.params["length"]=1;spring.params["stiffness"]=1000;spring.params["damping"]=40;
    sim.reset(w);
    for(int i=0;i<600;++i)sim.step(w,{},dt);
    const auto error=std::abs(w.space.objects.front().pos.y+1.01f); // mg/k = 1 cm.
    const auto speed=norm(sim.velocity(1));
    std::cout<<"joint_spring error_m="<<error<<" rest_speed_mps="<<speed<<'\n';
    check(error<.0001f&&speed<.001f,"spring load equilibrium");
}
void controller(){
    Space s;Dynamics sim;
    add(s,R::Platform,{0,-.5f,0},{16,1,16});
    int hero=add(s,R::Player,{0,1,0},{.84f,1.9f,.84f},70);
    int wall=add(s,R::Wall,{0,1.5f,4},{6,3,1});
    start(sim,s);move(sim,s,hero,90);
    auto& p=s.find(hero)->pos;
    check(sim.grounded(hero)&&std::abs(p.y-.95f)<.04f,"land");
    sim.drive(hero,{},8);sim.step(s,dt);move(sim,s,hero,24);
    check(!sim.grounded(hero)&&p.y>1.8f,"take off");
    sim.drive(hero,{},8);sim.step(s,dt);
    check(sim.velocity(hero).y<4,"prevent jump in air");
    move(sim,s,hero,100);
    check(sim.grounded(hero),"land after jump");
    check(!sim.clear(p,{0,1,8}),"wall visibility");
    check(!sim.clear(p,{0,1,8},hero)&&sim.clear(p,{0,1,8},wall),"ignore only selected obstacle");
    auto cam=sim.camera(p,{0,1,8});
    check(cam.z>3&&cam.z<3.32f,"camera wall clearance");
    move(sim,s,hero,150,{0,0,5});
    check(p.z>2.98f&&p.z<3.15f,"capsule blocks against wall");
    sim.enable(wall,false);
    check(sim.clear(p,{0,1,8}),"disable");
    move(sim,s,hero,60,{0,0,5});
    check(p.z>5,"pass through disabled wall");
    sim.enable(wall,true);
    check(!sim.clear(p,{0,1,0}),"enable");
    Space bad=s;bad.objects.back().size.x=std::numeric_limits<float>::quiet_NaN();
    std::string error;
    check(!sim.build(bad,error)&&!error.empty()&&!sim.clear(p,{0,1,0}),"atomic rebuild");
    sim.impulse(hero,{350,0,0});
    check(std::abs(sim.velocity(hero).x-5)<.02f,"impulse divided by mass");
}
void navigation(){
    Space s;Dynamics sim;
    add(s,R::Platform,{0,-.5f,0},{16,1,16});
    int wall=add(s,R::Wall,{0,1,0},{5,2,.9f});
    s.find(wall)->rotation.y=20;
    int foe=add(s,R::Enemy,{0,1.05f,-5},{.95f,2.1f,.95f},85);
    start(sim,s);
    const V3 end{0,1,5};
    auto& p=s.find(foe)->pos;
    auto route=sim.path(p,end,.475f);
    check(route.size()>=2&&route.back().z==5&&std::abs(route.back().y)<.01f,"route around rotated wall");
    for(auto waypoint:route){
        for(int i=0;i<480;++i){
            V3 d=waypoint-p;d.y=0;
            float n=std::hypot(d.x,d.z);
            if(n<.15f)break;
            sim.drive(foe,d*(2.8f/n));sim.step(s,dt);
        }
    }
    check(std::hypot(p.x,p.z-5)<.25f,"enemy follows actual route");
    sim.enable(wall,false);
    check(sim.path({0,1,-5},end).size()==1,"invalidate grid after removing wall");
    s.find(wall)->rotation={};s.find(wall)->size.x=20;
    start(sim,s);
    check(sim.path({0,1,-5},end).empty(),"solid barrier");
    Space islands;
    add(islands,R::Platform,{0,-.5f,3},{5,1,4});
    add(islands,R::Platform,{0,-.5f,-3},{5,1,4});
    start(sim,islands);
    check(sim.path({0,1,-3},{0,1,3}).empty(),"no path across void");
    check(sim.path({0,1,-3},{20000,0,0}).empty(),"no path outside bounds");
}
void terrain(){
    Space s;Dynamics sim;
    add(s,R::Platform,{0,-.5f,0},{10,1,8});
    add(s,R::Platform,{0,.13f,1.6f},{5,.26f,2.4f});
    int hero=add(s,R::Player,{0,.95f,-1.4f},{.84f,1.9f,.84f},70);
    start(sim,s);move(sim,s,hero,125,{0,0,3});
    check(s.find(hero)->pos.z>1&&s.find(hero)->pos.y>1.16f,"step onto low platform");
    Space ramp;
    int floor=add(ramp,R::Platform,{0,-.5f,0},{10,1,12});
    ramp.find(floor)->rotation.x=-18;
    hero=add(ramp,R::Player,{0,1.2f,-1},{.84f,1.9f,.84f},70);
    start(sim,ramp);move(sim,ramp,hero,100);
    auto before=ramp.find(hero)->pos;
    move(sim,ramp,hero,130,{0,0,3});
    auto after=ramp.find(hero)->pos;
    check(after.y>before.y+.6f&&after.z>before.z+2&&sim.grounded(hero),"walk up ramp");
}
Space landscape(int n=65,float span=64){
    Space s;s.enabled=s.adventure=true;
    s.terrain.n=n;s.terrain.span=span;
    s.terrain.heights.resize(size_t(n)*n,2);
    s.terrain.paint.resize(size_t(n)*n);
    return s;
}
void hills(){
    auto s=landscape(33);
    auto& t=s.terrain;
    for(int z=0;z<t.n;++z)for(int x=0;x<t.n;++x)t.heights[z*t.n+x]=2.f+.24f*t.point(x,z).x;
    int hero=add(s,R::Player,{0,2.96f,0},{.84f,1.9f,.84f},70);
    int crate=add(s,R::Crate,{-4,5,4},{1,1,1},9);
    Dynamics sim;start(sim,s);
    move(sim,s,hero,120);
    auto& p=s.find(hero)->pos;
    check(sim.grounded(hero)&&std::abs(p.y-2.95f)<.06f,"terrain supports capsule at world height");
    check(s.find(crate)->pos.y>1&&s.find(crate)->pos.y<2,"terrain supports box");
    move(sim,s,hero,240,{0,0,0});
    check(std::abs(p.x)<.2f,"controller holds a slope");
    move(sim,s,hero,240,{4,0,0});
    check(sim.grounded(hero)&&p.x>7&&std::abs(p.y-.95f-t.height(p.x,p.z))<.07f,"walk up height field");
    sim.drive(hero,{},8);sim.step(s,dt);move(sim,s,hero,22);
    check(!sim.grounded(hero)&&p.y>t.height(p.x,p.z)+1.55f,"jump from terrain");
    auto route=sim.path({-9,0,0},{12,4,0});
    check(route.size()==1&&std::abs(route[0].y-t.height(12,0))<.01f,"terrain projection");
    auto bad=s;bad.terrain.heights.back()=std::numeric_limits<float>::infinity();
    std::string error;
    check(!sim.build(bad,error)&&!error.empty()&&!sim.navTriangles().empty(),"reject invalid terrain atomically");
    auto ridge=landscape();
    for(int x=0;x<65;++x)ridge.terrain.heights[32*65+x]=6;
    start(sim,ridge);
    check(!sim.clear({0,3,-8},{0,3,8})&&sim.clear({0,7,-8},{0,7,8}),"terrain occlusion");
    check(sim.camera({0,3,-8},{0,3,8}).z<-.75f,"terrain camera clearance");
    check(sim.path({0,3,-8},{0,3,8}).empty(),"steep ridge blocks routes");
}
void navmesh(){
    auto s=landscape();
    Dynamics sim;
    int wall=add(s,R::Wall,{.2f,3.4f,.2f},{11,2.8f,1.1f});
    s.find(wall)->rotation.y=-16;
    int foe=add(s,R::Enemy,{0,3.06f,-7},{.96f,2.1f,.96f},85);
    start(sim,s);
    auto& p=s.find(foe)->pos;
    const V3 end{0,3,7};
    auto route=sim.path(p,end,.48f);
    check(route.size()>=2&&route.size()<8&&route.back().z==7,"funnel around rotated wall");
    auto faces=sim.navTriangles(.48f);
    check(!faces.empty()&&faces.size()%3==0,"editor triangles");
    for(auto v:faces)check(std::abs(v.y-2)<.01f&&std::max(std::abs(v.x),std::abs(v.z))<31.52f,"triangle on eroded surface");
    for(auto waypoint:route){
        check(sim.clear(p,{waypoint.x,p.y,waypoint.z}),"no path through wall");
        for(int i=0;i<750;++i){
            V3 d=waypoint-p;d.y=0;
            float n=std::hypot(d.x,d.z);
            if(n<.12f)break;
            sim.drive(foe,d*(2.8f/n));sim.step(s,dt);
        }
    }
    check(std::hypot(p.x,p.z-7)<.25f,"actor traverses NavMesh route");
    sim.enable(wall,false);
    check(sim.path({0,3,-7},end).size()==1,"invalidate mesh after removing wall");
    auto narrow=landscape();
    for(float sign:{-1.f,1.f})add(narrow,R::Wall,{sign*17.62f,3,0},{34,2,1});
    start(sim,narrow);
    check(sim.path({0,3,-7},end,.33f).size()==1,"small capsule fits");
    check(sim.path({0,3,-7},end,.68f).empty(),"large capsule blocked");
    auto big=landscape(129,160);
    for(int i=0;i<6;++i)add(big,R::Wall,{i%2?-23.f:23.f,3,float(i*20-50)},{116,2,1});
    start(sim,big);
    auto path=sim.path({0,3,-75},{0,3,75},.48f);
    check(path.size()>6&&path.size()<36&&path.back().z==75,"large map corridor");
    V3 from{0,3,-75};
    for(auto p2:path){
        p2.y=3;
        check(sim.clear(from,p2),"maze corners avoid walls");
        from=p2;
    }
}
void rigidStack(){
    Space s;Dynamics sim;
    add(s,R::Platform,{0,-.5f,0},{18,1,18});
    int a=add(s,R::Crate,{0,2,0},{1,1,1}),b=add(s,R::Crate,{0,4,0},{1,1,1});
    int hero=add(s,R::Player,{-.21f,1,-3},{.84f,1.9f,.84f},70);
    start(sim,s);move(sim,s,hero,360);
    check(std::abs(s.find(a)->pos.y-.5f)<.08f&&std::abs(s.find(b)->pos.y-1.5f)<.08f,"stack at rest");
    check(!sim.clear(s.find(hero)->pos,s.find(a)->pos)&&sim.clear(s.find(hero)->pos,s.find(a)->pos,a),"ignore target crate");
    move(sim,s,hero,135,{0,0,5});
    check(s.find(a)->pos.z>1&&std::abs(s.find(a)->rotation.y)>.1f,"off-centre push");
    sim.impulse(b,{15,85,0});sim.step(s,dt);
    check(sim.velocity(b).y>3,"launch crate");
}

// Scripted scenes exercise the component solver, independently of the RP3D
// character and navigation tests above. ID 1 is the road and ID 2 the car.
World testTrack(bool fullWheel=false){
    World w;
    w.space.enabled=w.space.scripted=true;
    add(w.space,R::Platform,{0,-.5f,0},{120,1,200});
    add(w.space,R::Decor,{0,.77f,0},{2,.7f,3.6f},1200);
    auto body=makeComponent(ComponentKind::Body,true);
    w.space.objects[0].behaviors={body};
    body.params["mode"]=1;
    body.params["mass"]=1200;
    body.params["gravity"]=-18;
    body.params["angularDrag"]=.9;
    w.space.objects[1].behaviors={body,makeComponent(ComponentKind::Vehicle,true)};
    if(fullWheel)w.space.objects[1].behaviors[1].params["fullWheel"]=1;
    return w;
}
void driveFor(physics::Simulation& sim,World& w,Pad pad,int steps){
    for(int i=0;i<steps;++i)sim.step(w,pad,dt);
}
void suspension(){
    auto w=testTrack();
    // A thin trigger above the road must never be treated as the road.
    add(w.space,R::Decor,{0,.18f,0},{6,.02f,8});
    auto trigger=makeComponent(ComponentKind::Body,true);
    trigger.params["mode"]=2;
    w.space.objects.back().behaviors={trigger};
    physics::Simulation sim;
    auto& car=w.space.objects[1];
    car.pos.y=1.5f;
    sim.reset(w);
    Pad pad;pad.up=pad.right=true;
    driveFor(sim,w,pad,20);
    check(!sim.grounded(2)&&sim.velocity(2).z==0&&car.wheels[0].support==0,"no traction in air");
    driveFor(sim,w,{},240);
    check(sim.grounded(2)&&std::abs(car.pos.y-.77f)<.01f,"suspension ride height");
    for(auto& wheel:car.wheels){
        check(wheel.support==1&&std::abs(wheel.load-5400)<100,"corner weight and trigger filtering");
        check(std::abs(wheel.compression-.15f)<.01f&&std::abs(wheel.local.y+.38f)<.01f,"spring deflection");
    }
    auto bump=testTrack();
    add(bump.space,R::Platform,{-.89f,.05f,1.28f},{.5f,.1f,.5f});
    bump.space.objects.back().behaviors={makeComponent(ComponentKind::Body,true)};
    sim.reset(bump);sim.step(bump,{},dt);
    const auto& tires=bump.space.objects[1].wheels;
    check(tires[0].support==3&&tires[1].support==1&&tires[2].support==1&&
          tires[0].compression>tires[1].compression+.09f&&tires[0].load>tires[1].load,
          "one front tire compresses independently");
}
void drivetrain(bool fullWheel=false){
    auto w=testTrack(fullWheel);
    auto& car=w.space.objects[1];
    physics::Simulation sim;sim.reset(w);
    Pad gas,handbrake,reverse;
    gas.up=true;handbrake.action=true;reverse.down=true;
    driveFor(sim,w,gas,300);
    check(car.pos.z>20&&std::abs(car.pos.x)<.2f&&std::abs(sim.velocity(2).z-14)<.3f,"forward speed governor");
    const float spin=car.wheels[2].spin;
    driveFor(sim,w,handbrake,36);
    check(car.wheels[2].spin==spin&&car.wheels[2].slip>4&&sim.velocity(2).z<12,"rear axle handbrake");
    driveFor(sim,w,reverse,36);
    check(sim.velocity(2).z>0&&sim.velocity(2).z<9,"brake before reversing");
    driveFor(sim,w,reverse,240);
    check(std::abs(sim.velocity(2).z+6)<.3f,"reverse speed governor");
    driveFor(sim,w,handbrake,180);
    check(std::abs(sim.velocity(2).z)<.1f,"handbrake stops reverse travel");
    for(bool right:{false,true}){
        auto bend=testTrack(fullWheel);
        sim.reset(bend);
        sim.velocity(2,{0,0,14});
        Pad steering=gas;steering.right=right;steering.left=!right;
        driveFor(sim,bend,steering,120);
        auto& body=bend.space.objects[1];
        const float sign=right?1.f:-1.f;
        check(body.pos.x*sign>2&&body.rotation.y*sign>15&&std::abs(body.rotation.z)<16&&sim.grounded(2),
              "sustained high-speed turn stays upright");
        check(std::abs(body.wheels[right?1:0].steer)>std::abs(body.wheels[right?0:1].steer)&&
              body.wheels[2].steer==0,"inside front wheel turns more");
    }
}
void traction(bool fullWheel=false){
    Pad gas;gas.up=true;
    physics::Simulation sim;
    auto hill=testTrack(fullWheel);
    constexpr float angle=15.f*std::numbers::pi_v<float>/180.f;
    auto& road=hill.space.objects[0];
    auto& car=hill.space.objects[1];
    road.rotation.x=car.rotation.x=-15;
    road.pos={0,-.5f*std::cos(angle),.5f*std::sin(angle)};
    car.pos.y=.77f/std::cos(angle);
    sim.reset(hill);driveFor(sim,hill,gas,210);
    check(car.pos.z>4&&car.pos.y>1.75f&&sim.grounded(2),"wheel traction climbs a 15 degree slope");

    auto bridge=testTrack(fullWheel);
    auto& deck=bridge.space.objects[0];
    deck.size={6,1,12};
    auto& params=deck.behaviors[0].params;
    params["mode"]=1;params["mass"]=800;
    sim.reset(bridge);sim.step(bridge,gas,dt);
    const auto a=sim.velocity(1),b=sim.velocity(2);
    check(a.y<0&&a.z<0&&b.z>0&&std::abs(a.z*800+b.z*1200)<.1f&&
          std::abs(a.y*800+(b.y+18*dt)*1200)<.1f,"equal and opposite suspension and traction impulses");

    // Cross a hinged deck which is free to pitch about the X axis.
    auto crossing=testTrack(fullWheel);
    auto& beam=crossing.space.objects[0];
    beam.size={6,1,14};
    beam.behaviors[0].params["mode"]=1;
    beam.behaviors[0].params["mass"]=2000;
    auto hinge=makeComponent(ComponentKind::Joint,true);
    hinge.params["axis"]=0;hinge.params["by"]=-.5;
    hinge.params["limit"]=1;hinge.params["min"]=-3;hinge.params["max"]=3;
    beam.behaviors.push_back(hinge);
    auto& rider=crossing.space.objects[1];
    rider.pos.z=-4;
    sim.reset(crossing);driveFor(sim,crossing,gas,60);
    check(beam.rotation.x<-.5f,"car weight deflects bridge");
    driveFor(sim,crossing,gas,95);
    check(rider.pos.z>1&&sim.grounded(2)&&std::abs(rider.rotation.z)<10,"car traverses moving bridge");
}

void treadAndShoulder(){
    physics::Simulation sim;
    auto shaft=[&](bool full,float width){
        auto w=testTrack(full);
        w.space.objects[1].behaviors[1].params["wheelWidth"]=width;
        // Only the outer edge of the front-left tread overlaps the ledge.
        add(w.space,R::Platform,{-1.015f,.055f,1.28f},{.044f,.11f,.5f});
        w.space.objects.back().behaviors={makeComponent(ComponentKind::Body,true)};
        sim.reset(w);sim.step(w,{},dt);
        return w.space.objects[1].wheels[0];
    };
    auto shoulder=shaft(true,.32f);
    check(shoulder.support==3&&shoulder.compression>.24f&&shoulder.point.x<-.99f,
          "outer tread contacts narrow ledge outside suspension ray");
    check(shaft(true,.13f).support==1&&shaft(false,.32f).support==1,
          "narrow wheel clears ledge and old ray mode is unchanged");

    auto w=testTrack(true);
    add(w.space,R::Platform,{0,.06f,6.45f},{6,.12f,10});
    w.space.objects.back().behaviors={makeComponent(ComponentKind::Body,true)};
    add(w.space,R::Decor,{0,.21f,1.4f},{5,.06f,1});
    auto trigger=makeComponent(ComponentKind::Body,true);
    trigger.params["mode"]=2;
    w.space.objects.back().behaviors={trigger};
    sim.reset(w);sim.velocity(2,{0,0,4});sim.step(w,{},dt);
    auto& car=w.space.objects[1];
    const auto& front=car.wheels[0];
    check(front.support==3&&front.compression>.19f&&front.normal.z<-.1f&&front.point.z>1.4f,
          "leading circumference finds step before hub, skipping trigger");
    Pad gas;gas.up=true;
    driveFor(sim,w,gas,100);
    check(car.pos.z>3&&car.pos.y>.8f&&sim.grounded(2),"wheel climbs curb and continues on tread");

    auto ball=testTrack(true);
    add(ball.space,R::Platform,{-.89f,.02f,1.28f},{.2f,.2f,.2f});
    auto round=makeComponent(ComponentKind::Body,true);round.params["shape"]=1;
    ball.space.objects.back().behaviors={round};
    sim.reset(ball);sim.step(ball,{},dt);
    check(ball.space.objects[1].wheels[0].support==3,"finite tire against spherical obstacle");
}
void sidewall(){
    auto w=testTrack(true);
    // The entire chassis misses a moving bumper. Only the left sidewall
    // reaches it during this tick. A frictionless road isolates its impulse.
    w.space.objects[0].behaviors[0].params["friction"]=0;
    add(w.space,R::Crate,{-1.11f,.32f,1.28f},{.09f,.46f,.6f});
    auto block=makeComponent(ComponentKind::Body,true);
    block.params["mode"]=1;block.params["mass"]=80;
    w.space.objects.back().behaviors={block};
    physics::Simulation sim;
    sim.reset(w);sim.velocity(2,{-3.5f,0,0});sim.step(w,{},dt);
    const auto& wheel=w.space.objects[1].wheels[0];
    const float car=sim.velocity(2).x,bumper=sim.velocity(3).x;
    check(wheel.support==1&&wheel.sideHit==3&&wheel.sideLoad>10&&wheel.sideNormal.x>.9f,
          "tread and swept sidewall make separate contacts");
    check(bumper<0&&car>-3.5f&&std::abs((car+3.5f)*1200+bumper*80)<.1f,
          "sidewall sends equal and opposite impulse to moving obstacle");

    auto compound=testTrack(true);
    auto deck=makeComponent(ComponentKind::Collider,true);
    deck.params["sx"]=6;deck.params["sz"]=12;
    auto rim=deck;
    rim.params["x"]=-1.075;rim.params["y"]=.82;rim.params["z"]=1.28;
    rim.params["sx"]=.09;rim.params["sy"]=.46;rim.params["sz"]=.6;
    auto& parts=compound.space.objects[0].behaviors;
    parts.push_back(deck);parts.push_back(rim);
    sim.reset(compound);sim.step(compound,{},dt);
    const auto& tire=compound.space.objects[1].wheels[0];
    check(tire.support==1&&tire.sideHit==1&&tire.sideLoad>0,"compound road and kerb retain both contacts");
}
void tireMaterials(){
    Pad gas;gas.up=true;
    auto run=[](int surface,Pad controls,float speed,float gripScale=1,float drag=0){
        auto w=testTrack(true);
        auto& road=w.space.objects[0].behaviors[0].params;
        road["surface"]=surface;road["gripScale"]=gripScale;road["drag"]=drag;
        physics::Simulation sim;
        sim.reset(w);sim.velocity(2,{0,0,speed});
        driveFor(sim,w,controls,60);
        return std::pair{sim.velocity(2).z,w.space.objects[1].wheels[0]};
    };
    const auto [dry,road]=run(0,gas,0);
    const auto [frozen,ice]=run(4,gas,0);
    check(dry>3.5f&&frozen<1.6f&&ice.surface==4&&ice.grip<road.grip*.15f,"ice reduces traction");
    check(ice.rpm>road.rpm&&ice.longitudinalSlip>5&&ice.slip>=ice.longitudinalSlip,
          "tire angular inertia and wheelspin on ice");
    const auto [mudSpeed,mud]=run(1,{},9);
    const auto [waterSpeed,water]=run(2,{},9);
    const auto [rockSpeed,rock]=run(3,{},9);
    check(waterSpeed<mudSpeed&&mudSpeed<rockSpeed&&water.drag>mud.drag&&rock.grip>road.grip,
          "water, mud and rock apply distinct drag and grip");
    const auto [slow,custom]=run(0,{},9,.5f,5);
    check(slow<waterSpeed&&std::abs(custom.grip-.5f*road.grip)<.01f,"authored grip and drag overrides");
}

void buoyancy(){
    auto sample=[](float height,bool water,float lift,float drag,bool vehicle){
        auto w=testTrack(vehicle);
        auto& pool=w.space.objects[0];
        pool.size={8,6,8};pool.pos={0,height-3,0};
        auto& p=pool.behaviors[0].params;
        p["mode"]=2;p["water"]=water?1:0;p["buoyancy"]=lift;p["waterDrag"]=drag;
        auto& box=w.space.objects[1];
        box.pos={};
        if(!vehicle){box.size={2,2,2};box.behaviors.resize(1);}
        physics::Simulation sim;
        sim.reset(w);sim.velocity(2,{6,0,0});sim.step(w,{},dt);
        check(!sim.grounded(2),"water trigger is not solid support");
        return sim.velocity(2);
    };
    const V3 dry=sample(-2,true,1,10,false),sensor=sample(2,false,1,10,false);
    const V3 half=sample(0,true,1,10,false),neutral=sample(2,true,1,10,false);
    check(std::abs(dry.y+18*dt)<.001f&&dry==sensor&&dry.x==6,"outside water and ordinary trigger unchanged");
    check(half.y>dry.y&&half.y<neutral.y&&std::abs(neutral.y)<.001f&&neutral.x<half.x&&half.x<dry.x,
          "partial immersion scales drag and buoyancy");
    check(sample(2,true,1.6f,0,false).y>0,"floating crate rises");
    auto car=sample(2,true,.45f,1.5f,true);
    check(car.x<dry.x&&car.y>dry.y&&car.y<0,"car body displaces water without wheel support");
}

World transmissionTrack(int layout=0,bool low=false,bool locked=false){
    auto w=testTrack();
    auto& p=w.space.objects[1].behaviors[1].params;
    p["drivetrain"]=1;p["layout"]=layout;p["low"]=low?1:0;p["diffLock"]=locked?1:0;
    return w;
}
void gearbox(){
    Pad gas;gas.up=true;
    physics::Simulation sim;
    auto road=transmissionTrack();
    sim.reset(road);driveFor(sim,road,gas,360);
    auto& state=road.space.objects[1].drive;
    check(state.initialized&&state.gear==4&&state.rpm>1400&&sim.velocity(2).z>12,
          "automatic gearbox reaches fourth");
    Pad reverse;reverse.down=true;
    driveFor(sim,road,reverse,300);
    check(state.gear==-1&&sim.velocity(2).z<-4,"service braking and reverse gear");
    for(int layout:{1,2}){
        auto w=transmissionTrack(layout);
        sim.reset(w);sim.step(w,gas,dt);
        const auto& wheel=w.space.objects[1].wheels;
        const auto delta=wheel[0].rpm-wheel[2].rpm;
        check(layout==1?delta>0:delta<0,"front/rear shaft selection");
    }
    auto launch=[&](bool low,float torque,float mass){
        auto w=transmissionTrack(0,low);
        auto& car=w.space.objects[1];
        car.behaviors[1].params["engineTorque"]=torque;
        car.behaviors[0].params["mass"]=mass;
        sim.reset(w);driveFor(sim,w,gas,18);
        const float start=sim.velocity(2).z;
        if(low){
            driveFor(sim,w,gas,180);
            check(car.drive.low&&car.drive.gear==1&&sim.velocity(2).z<4.4f,"low gearbox redline");
        }
        return start;
    };
    const float direct=launch(false,180,1200),low=launch(true,180,1200),heavy=launch(false,180,2000);
    check(low>1.5f*direct&&heavy<.85f*direct&&launch(false,0,1200)<.01f,"gear reduction, mass and torque");
    std::cout<<"0.15 s launch at 180 Nm: high "<<direct<<" low "<<low<<" heavy "<<heavy<<" m/s\n";
}
void splitGrip(){
    // Two flush, non-overlapping lanes. Sample the differential before
    // asymmetric traction can steer the vehicle off the centre line.
    auto run=[](bool locked){
        auto w=transmissionTrack(0,false,locked);
        auto& dry=w.space.objects[0];
        dry.pos.x=4;dry.size.x=8;
        add(w.space,R::Platform,{-4,-.5f,0},{8,1,200});
        auto mud=makeComponent(ComponentKind::Body,true);
        mud.params["surface"]=1;mud.params["gripScale"]=.055;
        w.space.objects.back().behaviors={mud};
        physics::Simulation sim;
        Pad gas;gas.up=true;
        sim.reset(w);driveFor(sim,w,gas,18);
        const auto& wheels=w.space.objects[1].wheels;
        const float slip=std::abs(wheels[0].rpm-wheels[1].rpm);
        std::cout<<"Axle "<<(locked?"locked":"open")<<" surfaces "<<wheels[0].surface<<","<<wheels[1].surface
                 <<" delta "<<slip<<" rpm\n";
        check(wheels[0].surface==1&&wheels[1].surface==0,"split left mud and right dry road");
        check(locked?slip<.01f:slip>20,"axle shaft speeds couple only under lock");
        driveFor(sim,w,gas,42);
        return sim.velocity(2).z;
    };
    const float open=run(false),locked=run(true);
    std::cout<<"0.50 s split grip: open "<<open<<" locked "<<locked<<" m/s\n";
    check(locked>2&&locked>open+1.2f,"locked differential gets traction from the dry wheel");
}
void mechanicalDamage(){
    auto crash=transmissionTrack();
    crash.space.objects[1].behaviors[1].params["damage"]=1;
    add(crash.space,R::Wall,{0,.77f,3.5f},{8,2,.5f});
    crash.space.objects.back().behaviors={makeComponent(ComponentKind::Body,true)};
    physics::Simulation sim;
    sim.reset(crash);sim.velocity(2,{0,0,12});
    driveFor(sim,crash,{},23);
    const auto broken=crash.space.objects[1].drive;
    check(broken.engine>.3f&&broken.steering>0&&broken.suspension>0&&broken.impact>4,
          "front impact damages powertrain, steering and springs");
    Pad gas;gas.up=true;
    auto compare=[&](bool repair){
        auto w=transmissionTrack();
        auto& car=w.space.objects[1];
        car.behaviors[1].params["damage"]=1;
        car.drive=broken;
        if(repair)car.drive.engine=car.drive.suspension=car.drive.steering=car.drive.impact=car.drive.heat=0;
        sim.reset(w);driveFor(sim,w,{},120);
        const float ride=car.pos.y;
        Pad turn;turn.right=true;
        driveFor(sim,w,turn,24);
        const float angle=car.wheels[1].steer;
        driveFor(sim,w,{},60);driveFor(sim,w,gas,60);
        return V3{sim.velocity(2).z,angle,ride};
    };
    const auto damaged=compare(false),fixed=compare(true);
    std::cout<<"0.50 s acceleration after impact: damaged "<<damaged.x<<" repaired "<<fixed.x<<" m/s\n";
    check(fixed.x>damaged.x*1.3f&&fixed.y>damaged.y+1&&fixed.z>damaged.z+.005f,
          "repair restores acceleration, steering angle and ride height");

    auto stranded=transmissionTrack();
    stranded.space.objects[0].behaviors[0].params["gripScale"]=0;
    stranded.space.objects[1].behaviors[1].params["damage"]=1;
    sim.reset(stranded);driveFor(sim,stranded,gas,840);
    auto& power=stranded.space.objects[1].drive;
    check(power.heat>.95f&&power.engine>.01f,"sustained wheelspin overheats under load");
    driveFor(sim,stranded,{},240);
    check(power.heat<.9f,"idling cools the powertrain");
}

void rutTraction(){
    auto w=transmissionTrack(0,true,true);
    w.space.objects[0].visible=false;
    auto& soil=w.space.terrain;
    soil.n=65;soil.span=16;soil.deformable=true;
    soil.heights.resize(65*65);soil.paint.resize(65*65);soil.mud.resize(65*65,255);
    physics::Simulation sim;sim.reset(w);
    Pad gas;gas.up=true;
    driveFor(sim,w,gas,60);
    const auto& wheel=w.space.objects[1].wheels[0];
    check(wheel.support==physics::terrainSupport&&wheel.load>0&&wheel.mud>.1f,
          "volume wheel samples deformable soil");
    check(!soil.rut.empty()&&*std::max_element(soil.rut.begin(),soil.rut.end())>0,
          "driven tire imprints wet soil");
}

// Release qualification runs alone. Compare field-by-field IEEE values
// across separate processes, excluding padding, addresses and clock timings.
namespace qualification {
using Sim=physics::Simulation;
using Pose=physics::BodyPose;
using Words=std::vector<std::uint32_t>;
constexpr int frames=1200;
static std::ofstream csv;
static int failures{};
static void expect(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
static float length3(V3 p){return std::hypot(p.x,p.y,p.z);}
static void metric(const std::string& trial,const std::string& key,double value,const char* op="",double limit=0){
    expect(std::isfinite(value),"non-finite result");
    const bool equal=std::string_view(op)=="==";
    const bool pass=!*op||(equal?value==limit:*op=='>'?value>=limit:value<=limit);
    failures+=!pass;
    csv<<trial<<','<<key<<','<<value<<','<<op<<',';
    if(*op)csv<<limit;
    csv<<','<<(!*op?"info":pass?"pass":"fail")<<'\n';
    if(!pass)std::cout<<"FAIL "<<trial<<' '<<key<<" = "<<value<<" expected "<<op<<' '<<limit<<'\n';
}
static Object3D& add(World& w,V3 p,V3 size,bool movable=true,bool ccd=true){
    auto& s=w.space;
    s.enabled=s.scripted=true;s.gravity=9.81f;
    auto& o=s.objects.emplace_back();
    o.id=int(s.objects.size());o.role=movable?Role3D::Crate:Role3D::Platform;
    o.pos=p;o.size=size;o.mass=1;
    auto body=makeComponent(ComponentKind::Body,true);
    body.params["mode"]=movable?1:0;
    body.params["mass"]=1;
    body.params["gravity"]=-9.81;
    body.params["rotate"]=1;
    body.params["bounce"]=0;
    body.params["friction"]=.5;
    body.params["shape"]=0;
    body.params["ccd"]=ccd?1:0;
    o.behaviors.push_back(body);
    return o;
}
static bool sleeping(const Sim& sim,int id){
    return sim.sleeping(id);
}
static World boxes(int n,bool ccd=true){
    World w;add(w,{0,-.5f,0},{40,1,40},false);
    for(int i=0;i<n;++i)add(w,{0,.51f+1.01f*i,0},{1,1,1},true,ccd);
    return w;
}
static void stepN(Sim& s,World& w,int n){while(n-->0)s.step(w,{},dt);}
static void append(Words& trace,float x){
    expect(std::isfinite(x),"non-finite state");trace.push_back(std::bit_cast<std::uint32_t>(x));
}
static void append(Words& trace,V3 p){append(trace,p.x);append(trace,p.y);append(trace,p.z);}
static void capture(Words& trace,const Sim& s,int last){
    for(int id=1;id<=last;++id){
        Pose p{};
        const bool active=s.pose(id,p);
        trace.push_back(active);
        if(!active){expect(id==1,"dynamic pose missing from trace");continue;}
        for(auto v:{p.center,p.angles,p.right,p.up,p.forward,p.velocity,p.angularVelocity})append(trace,v);
        trace.push_back(s.grounded(id));trace.push_back(sleeping(s,id));
    }
    trace.push_back(std::uint32_t(s.events.size()));
    for(auto& c:s.events){
        trace.push_back(c.a);trace.push_back(c.b);trace.push_back(c.began);
        append(trace,c.point);append(trace,c.normal);append(trace,c.impulse);append(trace,c.fraction);
    }
}
static void stack(int n,bool allow,bool ccd=true){
    auto w=boxes(n,ccd);
    Sim s;s.reset(w);
    s.allowSleep(allow);
    const std::string label=(allow?"sleep":"awake")+std::to_string(n)+(ccd?"":"_discrete");
    std::vector<V3> prior(n);
    float drop=0,drift=0,vpeak=0,dpeak=0,peakAngular=0,overlap=0;
    int everSlept=0,count=0,firstAll=-1,chatter=0;
    unsigned long long warm=0;
    for(int tick=1;tick<=frames;++tick){
        for(int i=0;i<n;++i)prior[i]=w.space.objects[i+1].pos;
        s.step(w,{},dt);
        warm+=s.stats().warmStarts;
        count=0;
        for(int i=0;i<n;++i){
            const auto& o=w.space.objects[i+1];
            const auto vel=s.velocity(o.id);const auto pos=o.pos;
            expect(std::isfinite(length3(vel))&&std::isfinite(length3(pos)),"invalid stack state");
            count+=sleeping(s,o.id);
            if(tick<=frames-240)continue;
            drift=std::max(drift,std::hypot(pos.x,pos.z));
            drop=std::max(drop,std::abs(i+.5f-pos.y));
            overlap=std::max(overlap,1-(pos.y-w.space.objects[i].pos.y));
            vpeak=std::max(vpeak,length3(vel));
            peakAngular=std::max(peakAngular,length3(s.angularVelocity(o.id)));
            dpeak=std::max(dpeak,length3(pos-prior[i])/dt);
        }
        everSlept=std::max(count,everSlept);
        if(count==n&&firstAll<0)firstAll=tick;
        if(tick>frames-240)chatter+=int(s.events.size());
    }
    metric(label,"top_m",w.space.objects.back().pos.y);
    metric(label,"top_vy_mps",s.velocity(n+1).y);
    metric(label,"peak_speed_mps",vpeak,"<=",.020);
    metric(label,"peak_position_speed_mps",dpeak,"<=",.020);
    metric(label,"peak_angular_degps",peakAngular,"<=",1.);
    metric(label,"height_error_m",drop,"<=",n*.0025);
    metric(label,"max_overlap_m",overlap,"<=",.005);
    metric(label,"lateral_m",drift,"<=",.01);
    metric(label,"rest_contact_transitions",chatter,"==",0);
    metric(label,"first_all_sleep_tick",firstAll);
    metric(label,"warm_starts",double(warm),">=",1);
    metric(label,"sleeping",allow?count:everSlept,"==",allow?n:0);
}
static void wakes(){
    World w=boxes(8);Sim s;s.reset(w);stepN(s,w,900);
    Sim saved=s;const auto scene=w;
    const auto top=w.space.objects.back().pos;
    metric("wake","was_asleep",sleeping(s,9),"==",1);
    expect(s.impulse(9,{0,2,0}),"missing impulse target");
    s.step(w,{},dt);
    metric("wake","impulse_awake",!sleeping(s,9),"==",1);
    metric("wake","upward_mps",s.velocity(9).y,">=",1.8);
    metric("wake","vertical_travel_m",w.space.objects.back().pos.y-top.y,">=",.01);
    for(bool hide:{false,true}){
        w=scene;s=saved;
        auto& floor=w.space.objects.front();
        if(hide)floor.visible=false;
        else floor.pos.y=-10;
        stepN(s,w,30);
        int falling=0;
        for(int i=2;i<=9;++i)falling+=!sleeping(s,i)&&s.velocity(i).y<-2;
        metric("wake",hide?"hidden_falling":"moved_falling",falling,"==",8);
        metric("wake",hide?"hide_drop_m":"move_drop_m",top.y-w.space.objects.back().pos.y,">=",.25);
    }
}
static void projectile(bool sphere,bool ccd){
    int impacts=0,stops=0;float error=0;
    for(int i=0;i<40;++i){
        World w;add(w,{0,0,0},{.02f,2,2},false);
        const float x=-.85f-i*.01f;
        auto& p=add(w,{x,0,0},{.04f,.04f,.04f},true,ccd);
        auto& params=p.behaviors.front().params;
        params["shape"]=sphere?1:0;params["gravity"]=0;
        Sim s;s.reset(w);expect(s.velocity(2,{600,0,0}),"missing projectile");
        s.step(w,{},dt);
        stops+=p.pos.x<=-.029f&&std::abs(s.velocity(2).x)<.03f;
        for(const auto& e:s.events)if(e.began&&e.a==1&&e.b==2){
            ++impacts;error=std::max(error,std::abs(e.fraction-(-x-.03f)/(dt*600)));break;
        }
    }
    const std::string label=std::string(ccd?"ccd_":"control_")+(sphere?"sphere":"cube");
    metric(label,"impacts",impacts,ccd?"==":"",40);
    metric(label,"stops",stops,ccd?"==":"",40);
    metric(label,"toi_fraction_error",error,ccd?"<=":"",1e-4);
}
static void independentIslands(){
    World w;add(w,{0,-.5f,0},{40,1,40},false);
    for(float x:{0.f,6.f})for(int i=0;i<3;++i)add(w,{x,.51f+1.01f*i,0},{1,1,1});
    auto& p=add(w,{-1.4f,2.5f,0},{.5f,.5f,.5f});
    p.behaviors.front().params["gravity"]=0;
    Sim s;s.reset(w);stepN(s,w,480);
    metric("islands","all_at_rest",sleeping(s,4)&&sleeping(s,7)&&sleeping(s,8),"==",1);
    Sim saved=s;World snapshot=w;
    expect(s.velocity(8,{8,0,0}),"cannot set projectile velocity");
    bool event=false,woken=false;
    for(int tick=0;tick<20;++tick){
        s.step(w,{},dt);
        for(const auto& e:s.events)if(e.a==4&&e.b==8&&e.began)event=true;
        if(!sleeping(s,4)&&s.velocity(4).x>.25f)woken=true;
    }
    metric("islands","impact",event,"==",1);
    metric("islands","impact_woke_target",woken,"==",1);
    metric("islands","untouched_stack_slept",sleeping(s,5)&&sleeping(s,6)&&sleeping(s,7),"==",1);
    w=snapshot;s=saved;
    w.space.objects[3].pos.y+=.5f;
    stepN(s,w,12);
    metric("islands","teleported_falls",!sleeping(s,4)&&s.velocity(4).y<-.9f,"==",1);
    metric("islands","untouched_after_teleport",sleeping(s,7),"==",1);
    w=snapshot;s=saved;
    expect(s.gravity(4,5),"gravity override");
    stepN(s,w,10);
    metric("islands","gravity_override",!sleeping(s,4)&&s.velocity(4).y>.35f,"==",1);
    w=snapshot;s=saved;
    s.allowSleep(false);s.step(w,{},dt);
    metric("islands","disable_sleep",s.stats().sleeping,"==",0);
    s.allowSleep(true);stepN(s,w,180);
    metric("islands","reenable_sleep",s.stats().sleeping,"==",7);
}
static void planar(){
    World w;
    for(int i=0;i<=8;++i){
        Entity e;e.id=i+1;e.w=i?100.f:4000.f;e.h=100;e.x=0;e.y=i?50-101.f*i:50.f;
        auto c=makeComponent(ComponentKind::Body,false);
        c.params["mode"]=i?1:0;c.params["mass"]=1;c.params["gravity"]=981;
        c.params["rotate"]=1;c.params["friction"]=.5;c.params["bounce"]=0;
        c.params["shape"]=0;c.params["ccd"]=1;
        e.behaviors.push_back(c);w.entities.push_back(e);
    }
    Sim s;s.reset(w);
    float peak=0,depth=0;
    for(int i=0;i<frames;++i){
        s.step(w,{},dt);
        if(i>=frames-240)for(int k=1;k<=8;++k){
            const auto& e=w.entities[k];
            const auto v=s.velocity(k+1);expect(std::isfinite(length3(v))&&std::isfinite(e.y),"non-finite planar stack");
            peak=std::max(peak,length3(v));depth=std::max(depth,std::abs(e.y+100*k-50.f));
        }
    }
    metric("planar","peak_speed_pxps",peak,"<=",2);
    metric("planar","height_error_px",depth,"<=",2);
    metric("planar","asleep",sleeping(s,9),"==",1);
    w.entities.front().visible=false;stepN(s,w,30);
    metric("planar","fall_speed_pxps",s.velocity(9).y,">=",200);
}
static void variableStep(){
    World w=boxes(8);Sim s;s.reset(w);
    s.allowSleep(false);
    stepN(s,w,480);
    float peak=0,error=0;
    for(int hz:{60,120,90,240,120}){
        for(int tick=0;tick<hz;++tick){
            s.step(w,{},1.f/hz);
            const auto vel=s.velocity(9);
            expect(std::isfinite(length3(vel))&&std::isfinite(w.space.objects.back().pos.y),"variable dt invalid");
            peak=std::max(peak,length3(vel));
            error=std::max(error,std::abs(7.5f-w.space.objects.back().pos.y));
        }
    }
    metric("variable_step","top_speed_mps",peak,"<=",.1);
    metric("variable_step","height_error_m",error,"<=",.02);
}
static Words evolve(World& w,Sim& s,int start,int stop){
    Words trace;
    for(int tick=start;tick<stop;++tick){
        if(tick==400)expect(s.impulse(13,{0,1.8f,0}),"impulse");
        if(tick==530)expect(s.impulseAt(13,{.65f,.25f,.05f},{0,11.75f,.05f}),"impulseAt");
        if(tick==650)for(auto& o:w.space.objects)if(o.id==1)o.visible=false;
        s.step(w,{},dt);capture(trace,s,13);
    }
    return trace;
}
static Words traceTest(bool reverse){
    auto w=boxes(12);
    if(reverse)std::reverse(w.space.objects.begin(),w.space.objects.end());
    Sim s;s.reset(w);return evolve(w,s,0,720);
}
static void replay(const Words& full){
    metric("replay","words",double(full.size()));
    metric("replay","same_process_identical",full==traceTest(false),"==",1);
    metric("replay","reordered_identical",full==traceTest(true),"==",1);
    for(int tick:{24,360,544}){
        auto w=boxes(12);Sim s;s.reset(w);
        const auto prefix=evolve(w,s,0,tick);
        World restored=w;Sim backup=s;
        const auto a=evolve(w,s,tick,720),b=evolve(restored,backup,tick,720);
        metric("replay","snapshot_tick_"+std::to_string(tick),a==b&&prefix.size()+a.size()==full.size()&&
            std::equal(a.begin(),a.end(),full.begin()+prefix.size()),"==",1);
    }
}
static void hinge(){
    World w;auto& p=add(w,{0,0,0},{.25f,2,.25f});
    auto j=makeComponent(ComponentKind::Joint,true);
    j.params["kind"]=0;j.params["axis"]=2;j.params["ay"]=1;j.params["by"]=1;
    j.params["limit"]=1;j.params["min"]=-45;j.params["max"]=45;p.behaviors.push_back(j);
    Sim s;s.reset(w);float error=0,peak=0,low=0,high=0;
    for(int t=0;t<7200;++t){
        if(t%120==0)expect(s.motor(1,t/120%2?-120.f:120.f,80),"hinge motor");
        s.step(w,{},dt);Pose pose;expect(s.pose(1,pose),"hinge pose");
        error=std::max(error,length3(pose.center+pose.up-V3{0,1,0}));
        peak=std::max(peak,std::abs(pose.angles.z));
        low=std::min(low,pose.angles.z);high=std::max(high,pose.angles.z);
    }
    metric("hinge","peak_anchor_error_m",error,"<=",.001);
    metric("hinge","peak_angle_deg",peak,"<=",45.1);
    metric("hinge","swing_deg",high-low,">=",88);
}
static void sparse(int n){
    World w;w.space.objects.reserve(n);
    for(int i=0;i<n;++i){
        auto& o=add(w,{float((i%32)*3),0,float((i/32)*3)},{1,1,1});
        o.behaviors.front().params["gravity"]=0;
        o.behaviors.front().params["vx"]=(i%2?1.f:-1.f)*.25f;
    }
    Sim s;s.reset(w);
    stepN(s,w,8);
    std::vector<double> costs;
    using Clock=std::chrono::steady_clock;
    for(int tick=0;tick<60;++tick){
        auto before=Clock::now();
        s.step(w,{},dt);
        costs.push_back(std::chrono::duration<double,std::milli>(Clock::now()-before).count());
        expect(s.events.empty(),"unexpected sparse contact");
    }
    std::sort(costs.begin(),costs.end());
    std::string label="sparse"+std::to_string(n);
    int moving=0;Pose p;
    for(auto& o:w.space.objects){
        moving+=s.pose(o.id,p)&&std::abs(std::abs(p.velocity.x)-.25f)<1e-5f&&!sleeping(s,o.id);
    }
    metric(label,"active",moving,"==",n);
#if defined(NDEBUG) && !defined(FUYA_ASAN)
    metric(label,"p50_ms",costs[29],"<=",1000./120);
    metric(label,"p95_ms",costs[56],"<=",1000./120);
#else
    metric(label,"p50_ms",costs[29]);
    metric(label,"p95_ms",costs[56]);
#endif
    metric(label,"max_ms",costs.back());
    metric(label,"sweeps",s.stats().sweeps);
    metric(label,"broad_pairs",s.stats().candidates);
}
// Permanent full-capacity tests also run when the external A/B kit is absent.
// Keep the lattice translating and all bodies awake. A missing layer of
// contacts must fail, even if it makes the timing look better.
static void dense(){
    using Clock=std::chrono::steady_clock;
    World grid;
    grid.space.objects.reserve(1024);
    for(int z=0;z<8;++z)for(int x=0;x<16;++x)for(int y=0;y<8;++y){
        auto& o=add(grid,{float(x),float(y),float(z)},{1,1,1},true,false);
        auto& c=o.behaviors[0].params;
        c["shape"]=1;c["gravity"]=y<4?2:-2;c["friction"]=0;c["vx"]=120./512;
    }
    Sim sim;
    sim.setWorkers(4);
    sim.reset(grid);
    sim.allowSleep(false);
    stepN(sim,grid,16);
    std::vector<double> costs;
    unsigned used=0,colors=0,minPairs=~0u;
    float peak=0,residual=0;
    for(int t=1;t<=120;++t){
        const auto start=Clock::now();
        sim.step(grid,{},dt);
        costs.push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
        const auto& st=sim.stats();
        expect(st.dynamic==1024&&st.islands==1&&!st.sleeping,"lattice inactive");
        expect(st.contacts==2752&&sim.touching().size()==2752,"lattice neighbours missing");
        expect(sim.events.empty(),"lattice contact edges chattered");
        expect(st.workers<=4&&st.workers>0,"solver exceeded requested concurrency");
        minPairs=std::min(minPairs,st.contacts);
        colors=std::max(colors,st.colors);
        used+=st.parallelRows!=0;
        residual=std::max(residual,st.maxResidual);
        for(const auto& o:grid.space.objects){
            const int i=o.id-1;
            const auto d=o.pos-V3{float(i/8%16)+float(t+16)/512,float(i%8),float(i/128)};
            const float offset=length3(d);
            expect(std::isfinite(offset)&&std::isfinite(st.maxResidual),"invalid lattice state");
            peak=std::max(peak,offset);
        }
    }
    std::sort(costs.begin(),costs.end());
    metric("dense1024","contacts",minPairs,"==",2752);
    metric("dense1024","error_m",peak,"<=",.001);
    metric("dense1024","normal_residual_mps",residual,"<=",.005);
    metric("dense1024","colors",colors,">=",6);
    metric("dense1024","parallel_ticks",used,">=",fuya::taskPool().workerCount()?1:0);
#if defined(NDEBUG) && !defined(FUYA_ASAN)
    metric("dense1024","p50_ms",costs[59],"<=",1000./120);
    metric("dense1024","p95_ms",costs[113],"<=",1000./60);
#else
    metric("dense1024","p50_ms",costs[59]);
    metric("dense1024","p95_ms",costs[113]);
#endif
    metric("dense1024","p99_ms",costs[118]);

    // A shared *dynamic* plate has more incidences than available colours.
    // It must keep every row, and must never be written by two workers.
    World fan;
    auto& base=add(fan,{0,-.5f,0},{64,1,64},true,false);
    auto& cfg=base.behaviors.front().params;
    cfg["mass"]=10000;cfg["rotate"]=0;cfg["gravity"]=0;
    for(int i=0;i<320;++i)
        add(fan,{float(i%20)*2-19,.5f,float(i/20)*2-15},{1,1,1},true,false);
    std::array<Words,2> states;
    for(int n=0;n<2;++n){
        auto w=fan;Sim trial;
        trial.setWorkers(n?8:1);
        trial.reset(w);
        for(int t=0;t<8;++t){
            trial.step(w,{},dt);
            const auto& st=trial.stats();
            expect(st.contacts==320&&st.colors==32&&st.serialRows>=288,
                   "high-degree contact graph dropped spill rows");
            capture(states[n],trial,321);
        }
        expect(trial.velocity(1).y<0,"shared dynamic support received no load");
    }
    metric("dense_fan","spill_replay",states[0]==states[1],"==",1);
}
// Oblique contacts with changing normals stress the Coulomb cone and
// positional corrections. Check all sphere pairs independently of the
// solver's contact list so newly introduced overlaps cannot go unnoticed.
static void compression(){
    World source;
    add(source,{0,-.5f,0},{128,1,128},false,false);
    for(float sign:{-1.f,1.f}){
        add(source,{sign*4.7f,6,0},{1,14,10},false,false);
        add(source,{0,6,sign*4.7f},{10,14,1},false,false);
    }
    for(int z=0;z<8;++z)for(int y=0;y<8;++y)for(int x=0;x<8;++x){
        auto& ball=add(source,{x-3.5f+(y%2?.11f:-.11f),.502f+1.002f*y,
                                z-3.5f+((y/2)%2?.10f:-.10f)},{1,1,1},true,false);
        auto& c=ball.behaviors[0].params;
        c["shape"]=1;c["friction"]=.45;c["bounce"]=.025;c["gravity"]=-9.81f;
        c["vx"]=((x+y+3*z)%7-3)*.15f;c["vz"]=((2*x+y+z)%5-2)*.2f;c["wy"]=((3*x+y+z)%7-3)*15.f;
    }
    Sim one,many;
    auto serial=source;
    one.reset(serial);one.allowSleep(false);one.setWorkers(1);
    many.reset(source);many.allowSleep(false);many.setWorkers(4);
    std::vector<double> costs;
    Words left,right;
    float wall=0,overlap=0,residual=0;
    unsigned confirmed=0,changes=0,parallel=0,shortest=~0u,peakRun=0,run=0,late=0;
    for(int tick=1;tick<=108;++tick){
        if(tick%17==1){
            const int wave=tick/17;
            for(int i=0;i<512;++i){
                const int x=i%8,y=i/8%8,z=i/64;
                if((wave%2?x:z)!=(wave%4<2?0:7))continue;
                const float kick=(wave%4<2?1.f:-1.f)*(1.2f+.08f*y);
                const V3 impulse{wave%2?kick:0,.22f,wave%2?0:kick};
                expect(one.impulse(6+i,impulse)&&many.impulse(6+i,impulse),"wave impulse");
            }
        }
        one.step(serial,{},dt);
        using Clock=std::chrono::steady_clock;
        const auto start=Clock::now();
        many.step(source,{},dt);
        const double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        left.clear();right.clear();
        capture(left,one,517);capture(right,many,517);
        expect(left==right&&one.touching()==many.touching(),"oblique parallel replay changed");
        ++confirmed;
        if(tick<=48)continue;
        const auto& stats=many.stats();
        expect(stats.sleeping==0&&stats.dynamic==512&&std::isfinite(stats.maxResidual),"invalid wave state");
        parallel+=stats.parallelBatches>0;
        costs.push_back(ms);
        if(ms>1000./60){++late;++run;}else run=0;
        peakRun=std::max(peakRun,run);
        residual=std::max(residual,stats.maxResidual);
        changes+=unsigned(many.events.size());shortest=std::min(shortest,stats.contacts);
        const auto& bodies=source.space.objects;
        for(size_t i=5;i<bodies.size();++i){
            const auto p=bodies[i].pos;
            expect(p.y<12,"wave escaped top");
            wall=std::max({wall,.5f-p.y,std::abs(p.x)-3.7f,std::abs(p.z)-3.7f});
            for(size_t j=5;j<i;++j){
                const auto d=p-bodies[j].pos;
                const float d2=d.x*d.x+d.y*d.y+d.z*d.z;
                if(d2<1)overlap=std::max(overlap,1.f-std::sqrt(d2));
            }
        }
    }
    std::sort(costs.begin(),costs.end());
    metric("wave512","identical_ticks",confirmed,"==",108);
    metric("wave512","parallel_ticks",parallel,">=",fuya::taskPool().workerCount()?1:0);
    metric("wave512","min_contacts",shortest,">=",700);
    metric("wave512","event_changes",changes,">=",600);
    metric("wave512","boundary_mm",wall*1000,"<=",6);
    metric("wave512","all_pairs_peak_mm",overlap*1000,"<=",12);
    metric("wave512","normal_residual_mps",residual,"<=",.12);
    metric("wave512","p50_ms",costs[29]);
    metric("wave512","over_16ms",late);
#if defined(NDEBUG) && !defined(FUYA_ASAN)
    metric("wave512","p95_ms",costs[56],"<=",1000./60);
    metric("wave512","p99_ms",costs[59],"<=",1000./20);
    metric("wave512","worst_burst",peakRun,"<=",4);
#else
    metric("wave512","p95_ms",costs[56]);
    metric("wave512","p99_ms",costs[59]);
    metric("wave512","worst_burst",peakRun);
#endif
}
static void loadedColumn(int n,float stagger,float load,bool allow,const std::string& tag){
    auto w=boxes(n);
    for(int i=1;i<=n;++i)if(i%2==0)w.space.objects[i].pos.x=stagger;
    w.space.objects.back().behaviors.front().params["mass"]=load;
    Sim s;s.reset(w);s.allowSleep(allow);
    float error=0,speed=0;
    for(int tick=0;tick<frames;++tick){
        s.step(w,{},dt);
        if(tick<frames-240)continue;
        for(int i=1;i<=n;++i){
            const auto& o=w.space.objects[i];
            auto v=length3(s.velocity(o.id));
            expect(std::isfinite(o.pos.y)&&std::isfinite(v),"invalid loaded pose");
            error=std::max(error,std::abs(o.pos.y-(i-.5f)));
            speed=std::max(speed,v);
        }
    }
    metric(tag,"height_error_m",error,"<=",n*.001);
    metric(tag,"peak_speed_mps",speed,"<=",.02);
    metric(tag,"sleeping",s.stats().sleeping,"==",allow?n:0);
}
static void boundaries(){
    loadedColumn(8,.1f,4,true,"staggered");
    loadedColumn(8,.05f,1,false,"staggered_awake");
    loadedColumn(12,0,100,false,"heavy");
    loadedColumn(64,0,1,true,"tall");
    // A face patch must support a load only inside the footprint.
    auto w=boxes(1);
    w.space.objects[0].size={1,1,1};
    w.space.objects[1].pos.x=.85f;
    Sim s;s.reset(w);stepN(s,w,180);
    metric("overhang","fallen_m",.5-w.space.objects[1].pos.y,">=",1);
    const auto original=s.velocity(2);
    World bad;
    for(size_t i=0;i<=physics::maxBodies;++i)add(bad,{float(i*2),0,0},{1,1,1});
    bool rejected=false;
    try{s.reset(bad);}catch(const std::length_error&){rejected=true;}
    metric("overflow","rejected_and_preserved",rejected&&original==s.velocity(2)&&s.stats().bodies==2,"==",1);
}
static int run(bool replayOnly){
    auto full=traceTest(false);
    const auto bytes=std::streamsize(full.size()*sizeof(std::uint32_t));
    if(replayOnly){
        std::ifstream stream("trace.bin",std::ios::binary);
        Words prior(full.size());
        stream.read(reinterpret_cast<char*>(prior.data()),bytes);
        expect(stream&&stream.peek()==std::char_traits<char>::eof()&&prior==full,"cross-process physics replay changed");
        std::cout<<"Cross-process trajectory identical, "<<bytes<<" bytes\n";
        return 0;
    }
    std::ofstream stream("trace.bin",std::ios::binary);
    stream.write(reinterpret_cast<const char*>(full.data()),bytes);stream.close();
    expect(bool(stream),"cannot write physics replay");
    csv.open("metrics.csv");csv<<std::setprecision(12)<<"scenario,metric,value,operator,limit,status\n";
    for(int n:{2,5,8,12,20})stack(n,true);
    for(int n:{5,8,12,20})stack(n,false);
    stack(12,true,false);
    boundaries();wakes();independentIslands();planar();variableStep();replay(full);hinge();
    for(bool sphere:{false,true})for(bool ccd:{false,true})projectile(sphere,ccd);
    for(int n:{256,512,1024})sparse(n);
    dense();compression();
    csv.close();expect(bool(csv),"cannot write physics metrics");
    std::cout<<"Physics metric failures: "<<failures<<"\n";
    return failures?1:0;
}
} // namespace qualification

// Reproducibility contract for the component solver. Use integer IDs, no
// implementation-defined PRNG, no data-dependent clock, no struct padding.
// Separate IEEE and quantised outputs: a fixed match never masks raw drift.
namespace portable {
using namespace qualification;
namespace fs=std::filesystem;
constexpr int scale=100000, bodyWords=24, eventWords=11, headerWords=6;
static_assert(sizeof(float)==4&&std::numeric_limits<float>::is_iec559);
struct Frame {
    Words raw,fixed;
    void number(std::uint32_t v){raw.push_back(v);fixed.push_back(v);}
    void real(float f){
        expect(std::isfinite(f),"non-finite portable trace");
        double q=std::round(double(f)*scale); // nearest, ties away from zero
        expect(std::abs(q)<=2147483647.,"portable quantisation overflow");
        raw.push_back(std::bit_cast<std::uint32_t>(f));
        fixed.push_back(std::uint32_t(std::int32_t(q)));
    }
    void vector(V3 v){real(v.x);real(v.y);real(v.z);}
    Frame(int trial,int tick,const Sim& sim,int bodies){
        auto size=headerWords+bodyWords*bodies+sim.events.size()*eventWords;
        raw.reserve(size);fixed.reserve(size);
        number(0x35335946u);number(1);number(trial);number(tick);
        number(bodies);number(std::uint32_t(sim.events.size()));
        for(int id=1;id<=bodies;++id){
            Pose p;expect(sim.pose(id,p),"missing body in portable trace");
            number(id);
            for(auto v:{p.center,p.angles,p.right,p.up,p.forward,p.velocity,p.angularVelocity})vector(v);
            number(sim.grounded(id));number(sim.sleeping(id));
        }
        for(const auto& c:sim.events){
            number(c.a);number(c.b);number(c.began);
            vector(c.point);vector(c.normal);real(c.impulse);real(c.fraction);
        }
        expect(size==raw.size()&&size==fixed.size(),"portable trace schema mismatch");
    }
    bool equal(const Frame& f)const{return raw==f.raw&&fixed==f.fixed;}
};
// Each frame has six little-endian words then one 24-word record per body
// (ID, 7 V3s, grounded, asleep), then 11 words per ordered contact event.
void writeWords(std::ofstream& file,const Words& words){
    std::vector<unsigned char> bytes;bytes.reserve(words.size()*4);
    for(auto word:words)for(int shift:{0,8,16,24})bytes.push_back(static_cast<unsigned char>(word>>shift));
    file.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
    expect(bool(file),"cannot write portable trace");
}
struct Reader {
    std::ifstream file;
    std::string name;
    std::uint64_t offset{};
    bool different{};
    Reader(const fs::path& folder,const char* filename):name(filename){
        if(folder.empty())return;
        file.open(folder/name,std::ios::binary);
        expect(bool(file),"cannot open portable reference file");
    }
    void compare(const Words& words){
        if(!file.is_open()||different)return;
        std::vector<unsigned char> bytes(words.size()*4);
        file.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
        expect(!file.bad(),"cannot read portable reference");
        for(size_t i=0;i<words.size();++i){
            unsigned shift=0;
            for(;shift<32;shift+=8){
                size_t b=i*4+shift/8;
                if(b>=size_t(file.gcount())||bytes[b]!=static_cast<unsigned char>(words[i]>>shift))break;
            }
            if(shift==32)continue;
            different=true;
            std::cerr<<name<<" first mismatch: case="<<words[2]<<" tick="<<words[3]
                     <<" byte="<<(offset+i*4+shift/8);
            if(i<headerWords)std::cerr<<" header_field="<<i;
            else if(i<headerWords+bodyWords*words[4])
                std::cerr<<" body="<<(1+(i-headerWords)/bodyWords)<<" field="<<(i-headerWords)%bodyWords;
            else {
                const auto n=i-headerWords-bodyWords*words[4];
                std::cerr<<" event="<<n/eventWords<<" field="<<n%eventWords;
            }
            std::cerr<<'\n';
            return;
        }
        offset+=bytes.size();
    }
    bool finish(){
        if(!file.is_open())return true;
        if(!different&&file.peek()!=std::char_traits<char>::eof()){
            different=true;
            std::cerr<<name<<" trailing reference data at byte "<<offset<<'\n';
        }
        expect(!file.bad(),"portable reference read error");
        std::cout<<name<<" reference_identical="<<!different<<'\n';
        return !different;
    }
};
struct Trial {
    int id,ticks,count;
    const char* label;
    World make()const{
        World w;
        if(id==3){
            auto& arm=qualification::add(w,{0,0,0},{.25f,2,.25f});
            auto j=makeComponent(ComponentKind::Joint,true);
            j.params["kind"]=0;j.params["axis"]=2;j.params["ay"]=1;j.params["by"]=1;
            j.params["limit"]=1;j.params["min"]=-45;j.params["max"]=45;
            arm.behaviors.push_back(j);
            qualification::add(w,{10,0,0},{.02f,2,2},false);
            auto& p=qualification::add(w,{9,0,0},{.04f,.04f,.04f});
            p.behaviors.front().params["shape"]=1;
            p.behaviors.front().params["gravity"]=0;
        }else{
            qualification::add(w,{0,-.5f,0},{64,1,64},false);
            for(int i=0;i<count-1;++i){
                const auto pos=id==1?V3{float(i%24-12),.5f,float(i/24-10)}
                                    :V3{float(i%16*2-16),.5f+i/256,float(i/16%16*2-16)};
                auto& o=qualification::add(w,pos,{1,1,1},true,false);
                auto& p=o.behaviors.front().params;
                p["shape"]=id==1?1:0;
                p["vx"]=.9375; // exactly 1/128 metre per tick
                p["friction"]=0;
            }
        }
        expect(int(w.space.objects.size())==count,"portable fixture body count");
        return w;
    }
    void advance(Sim& s,World& w,int t,bool perturb=false)const{
        if(id==1){
            if(t==7)expect(s.impulse(242,{.75f,0,0}),"left edge impact");
            if(t==22)expect(s.impulse(265,{-.75f,0,0}),"right edge impact");
        }else if(id==2){
            if(t==5||t==23)expect(s.impulse(258+t,{.3f,.45f,.1f}),"isolated stack impulse");
        }else {
            if(t==0)expect(s.velocity(3,{600,0,0}),"portable projectile");
            if(t%90==0)expect(s.motor(1,t%180==0?120.f:-120.f,80),"portable motor");
        }
#if defined(_M_X64) || defined(__SSE2__)
        if(perturb){
            // Emulate another runtime leaving round-down and FTZ enabled.
            // Check the solver restores the caller's exact register on exit.
            struct Restore {unsigned csr=_mm_getcsr();~Restore(){_mm_setcsr(csr);}} restore;
            constexpr unsigned foreign=0xbf80u;
            _mm_setcsr(foreign);
            s.step(w,{},dt);
            expect(_mm_getcsr()==foreign,"solver changed caller's floating-point mode");
            return;
        }
#else
        (void)perturb;
#endif
        s.step(w,{},dt);
    }
};
struct Checks {
    unsigned minContacts=~0u, maxWorkers{},parallelTicks{},peakEvents{};
    float angle{},anchor{};
    double momentumError{};
    void sample(const Trial& test,const Sim& s,int tick){
        const auto& st=s.stats();
        minContacts=std::min(minContacts,st.contacts);
        peakEvents=std::max(peakEvents,unsigned(s.events.size()));
        maxWorkers=std::max(maxWorkers,st.workers);
        parallelTicks+=st.parallelBatches>0;
        expect(st.bodies==unsigned(test.count),"portable bodies disappeared");
        if(test.id==3){
            Pose p;expect(s.pose(1,p),"missing motor");
            angle=std::max(angle,std::abs(p.angles.z));
            anchor=std::max(anchor,length3(p.center+p.up-V3{0,1,0}));
            expect(s.pose(3,p)&&p.center.x<9.971f&&p.center.x>9.968f&&std::abs(p.velocity.x)<.03f,
                   "portable CCD projectile crossed or missed thin wall");
            if(!tick)expect(std::any_of(s.events.begin(),s.events.end(),[](const auto& c){
                return c.a==2&&c.b==3&&c.began&&std::abs(c.fraction-.194f)<.0001f;
            }),"missing CCD time of impact");
        }else{
            expect(!st.sleeping,"portable moving load went to sleep");
            if(!tick)expect(st.islands==(test.id==1?1u:256u),"unexpected initial island topology");
            double momentum=0;
            for(int i=2;i<=test.count;++i){
                Pose p;expect(s.pose(i,p)&&p.center.y>.47f&&p.center.y<1.6f,"portable load escaped floor");
                momentum+=p.velocity.x;
            }
            const auto input=test.id==1?.75*(tick>=7&&tick<22):.3*((tick>=5)+(tick>=23));
            momentumError=std::max(momentumError,std::abs(momentum-((test.count-1)*.9375+input)));
        }
    }
    void finish(const Trial& test,unsigned workers){
        expect(maxWorkers>=1&&maxWorkers<=workers,"worker budget exceeded");
        expect(workers>1||!parallelTicks,"unexpected serial parallelism");
        if(test.id==3){
            expect(angle>43&&angle<45.1f&&anchor<.001f,"portable hinge drift or inactive motor");
        }else{
            expect(minContacts>=(test.id==1?900u:500u),"insufficient portable contact density");
            expect(momentumError<.03,"unexpected horizontal momentum drift");
            if(workers>1&&fuya::taskPool().workerCount())expect(maxWorkers>1&&parallelTicks>0,"parallel portable case ran serially");
        }
    }
};
// Competing top-level callers may borrow idle lanes. Nested pool tasks
// must not wait for more pool tasks. All seven worlds share the immutable
// reference trajectory and exercise a single floor per hundreds of bodies.
void concurrent(const Trial& test,const World& initial,const std::vector<Frame>& baseline){
    constexpr int steps=12;
    auto task=[&](bool nested){
        auto scene=initial;
        Sim sim;sim.reset(scene);sim.setWorkers(4);sim.allowSleep(false);
        unsigned peak=1;
        for(int t=0;t<steps;++t){
            test.advance(sim,scene,t);
            const auto& st=sim.stats();
            if(nested)expect(st.workers==1&&!st.parallelBatches,"nested solver waited for workers");
            expect(st.workers<=4,"concurrent solver exceeded budget");
            peak=std::max(peak,st.workers);
            expect(Frame(test.id,t,sim,test.count).equal(baseline[t]),"shared floor or concurrent replay drift");
        }
        return peak;
    };
    auto& pool=fuya::taskPool();
    pool.waitIdle();
    auto initialPool=pool.stats();
    pool.setHelperLimit(0);
    expect(task(false)==1,"solver ignored the shared zero helper limit");
    pool.setHelperLimit(initialPool.helperLimit);
    std::vector<std::future<unsigned>> pending;
    pending.reserve(7);
    unsigned peak=1;
    try{
        for(int i=0;i<3;++i)pending.push_back(std::async(std::launch::async,task,false));
        for(int i=0;i<4;++i)pending.push_back(fuya::taskPool().submit([&]{return task(true);}));
        for(auto& run:pending){
            expect(run.wait_for(std::chrono::seconds(30))==std::future_status::ready,"concurrent solve timeout");
            peak=std::max(peak,run.get());
        }
    }catch(...){
        for(auto& run:pending)if(run.valid())run.wait();
        throw;
    }
    pool.waitIdle();
    auto finalPool=pool.stats();
    expect(!finalPool.helpers&&finalPool.peakHelpers<=finalPool.workers,
           "solver leaked helper slots or oversubscribed the pool");
    if(finalPool.workers)expect(finalPool.assistDenied>initialPool.assistDenied,
                              "concurrent solver bypassed admission control");
    std::cout<<test.label<<": 3 competing + 4 nested worlds matched, nested serial steps="
             <<steps*4<<", peak lanes per world="<<peak<<'\n';
}

int run(const fs::path& folder,const fs::path& reference){
    fs::create_directories(folder);
    if(!reference.empty()){
        // Refuse aliases, including a link to a file from the reference set.
        for(auto name:{"portable.raw","portable.fixed","portable.csv"})
            if(fs::exists(folder/name))expect(!fs::equivalent(folder/name,reference/name),"reference would be overwritten");
    }
    Reader rawRef(reference,"portable.raw"),fixedRef(reference,"portable.fixed");
    std::ofstream raw(folder/"portable.raw",std::ios::binary),fixed(folder/"portable.fixed",std::ios::binary);
    std::ofstream rows(folder/"portable.csv");
    expect(raw&&fixed&&rows,"cannot create portable output files");
    rows<<"case,workers_requested,workers_peak,shuffled,ticks,bodies,parallel_ticks,min_contacts,peak_events,"
          "momentum_error,anchor_error_m,angle_deg,restored_ticks,raw_identical,fixed_identical\n";
    for(auto test:{Trial{1,32,481,"grid"},Trial{2,32,513,"islands"},Trial{3,180,3,"motor_ccd"}}){
        const auto initial=test.make();
        std::vector<Frame> baseline;
        for(unsigned workers:{1u,2u,4u}){
            auto w=initial;
            if(workers>1){
                // Fisher-Yates with a specified sequence across STL versions.
                unsigned state=workers;
                auto& objects=w.space.objects;
                for(size_t n=objects.size();n>1;--n){
                    state=1664525u*state+1013904223u;
                    std::swap(objects[n-1],objects[state%n]);
                }
            }
            Sim sim;sim.reset(w);sim.setWorkers(workers);sim.allowSleep(false);
            Checks checks;
            const auto split=test.ticks/2;
            Sim snapshot;World backup;
            for(int t=0;t<test.ticks;++t){
                if(t==split){snapshot=sim;backup=w;}
                test.advance(sim,w,t,workers==4);
                checks.sample(test,sim,t);
                Frame frame(test.id,t,sim,test.count);
                if(workers==1){
                    writeWords(raw,frame.raw);writeWords(fixed,frame.fixed);
                    rawRef.compare(frame.raw);fixedRef.compare(frame.fixed);
                    baseline.push_back(std::move(frame));
                }else if(!frame.equal(baseline[t]))
                    throw std::runtime_error(std::string(test.label)+" worker/shuffle divergence at tick "+std::to_string(t));
            }
            checks.finish(test,workers);
            // Continue a live cache snapshot using a different worker budget.
            snapshot.setWorkers(workers==1?4:1);
            for(int t=split;t<test.ticks;++t){
                test.advance(snapshot,backup,t);
                expect(Frame(test.id,t,snapshot,test.count).equal(baseline[t]),"portable checkpoint drift");
            }
            rows<<test.label<<','<<workers<<','<<checks.maxWorkers<<','<<(workers>1)<<','<<test.ticks<<','
                <<test.count<<','<<checks.parallelTicks<<','<<checks.minContacts<<','<<checks.peakEvents<<','
                <<checks.momentumError<<','<<checks.anchor<<','<<checks.angle<<','<<test.ticks-split<<",1,1\n";
        }
        if(test.id!=3)concurrent(test,initial,baseline);
        if(test.id==1){
            // A real changed input must be visible in both representations
            // at the first modified tick, even in a densely connected island.
            auto w=initial;Sim sim;sim.reset(w);sim.setWorkers(1);sim.allowSleep(false);
            for(int t=0;t<=4;++t){
                if(t==4)expect(sim.impulse(2,{0,1,0}),"negative control impulse");
                test.advance(sim,w,t);
                Frame f(test.id,t,sim,test.count);
                expect((f.raw==baseline[t].raw)==(t<4)&&(f.fixed==baseline[t].fixed)==(t<4),
                       "portable replay missed injected input or diverged early");
            }
        }
        std::cout<<test.label<<": "<<test.ticks<<" ticks, 1/2/4 workers, shuffle + rewind matched\n";
    }
    raw.close();fixed.close();rows.close();
    expect(raw&&fixed&&rows,"cannot finish portable outputs");
    const bool rawOk=rawRef.finish(),fixedOk=fixedRef.finish();
    return rawOk&&fixedOk?0:2;
}
} // namespace portable

}
int main(int argc,char** argv){
    try{
        if((argc==3||argc==4)&&std::string_view(argv[1])=="--portable")
            return portable::run(argv[2],argc==4?argv[3]:"");
        if(argc==2&&std::string_view(argv[1])=="--physics-acceptance")return qualification::run(false);
        if(argc==2&&std::string_view(argv[1])=="--physics-replay")return qualification::run(true);
        if(argc!=1)throw std::runtime_error("Unknown dynamics test argument");
        switchedLayerCapacity();adjacentBodySettings();boundBodyStep();jointStability();controller();navigation();terrain();rigidStack();hills();navmesh();suspension();drivetrain();traction();
        treadAndShoulder();sidewall();tireMaterials();drivetrain(true);traction(true);buoyancy();
        gearbox();splitGrip();mechanicalDamage();rutTraction();
    }
    catch(const std::exception& err){std::cerr<<err.what()<<'\n';return 1;}
    std::cout<<"Dynamics tests passed\n";
}
