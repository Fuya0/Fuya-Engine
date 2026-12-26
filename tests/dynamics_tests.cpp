#include "fuya/dynamics.hpp"
#include <iostream>
#include <stdexcept>
#include <limits>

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
void rigid(){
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
}
int main(){
    try{controller();navigation();terrain();rigid();hills();navmesh();}
    catch(const std::exception& err){std::cerr<<err.what()<<'\n';return 1;}
    std::cout<<"Dynamics tests passed\n";
}
