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
    try{controller();navigation();terrain();rigid();}
    catch(const std::exception& err){std::cerr<<err.what()<<'\n';return 1;}
    std::cout<<"Dynamics tests passed\n";
}
