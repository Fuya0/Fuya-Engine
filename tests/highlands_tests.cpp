#include "session.hpp"
#include "ruins_route.hpp"
#include <windows.h>
#include <objbase.h>
#include <iostream>

namespace {
using namespace studio;
void check(bool ok,const char* s){if(!ok)throw std::runtime_error(s);}
void run(){
    std::string error;
    const auto root=fs::current_path()/".codex"/"qa"/("valley-"+std::to_string(GetTickCount64()));
    auto path=root/"valley.fuya";
    Session s;
    if(!s.ruins(path,false,true))throw std::runtime_error(utf8(s.message));
    Project p;
    if(!loadProject(p,path,error))throw std::runtime_error(error);
    check(p.space==s.project.space&&p.scenes==s.project.scenes,"version 7 round trip");
    check(p.space.terrain.valid()&&p.space.objects.size()>300,"landscape");
    check(!s.removeResource(12)&&!s.removeResource(15),"keep texture references");
    auto& t=p.space.terrain;
    float old=t.heights[13];t.heights[13]=150;
    check(!saveProject(p,path,error),"altitude bounds");t.heights[13]=old;
    auto& first=*p.space.find(2);
    auto original=first.brain;first.brain.resize(18);
    check(!saveProject(p,path,error),"tree size");first.brain=original;
    first.normalMap="missing.png";
    check(!saveProject(p,path,error),"texture reference");first.normalMap.clear();
    Game game;
    if(!game.start(p,error))throw std::runtime_error(error);
    ruins_qa::Route route;
    bool attack=false,blend=false,patrol=false,hunt=false;
    for(int i=0;i<12000&&game.world().sceneId!=4;++i){
        auto command=route.next(game.world());
        game.tick(1/120.f,command);game.tick(1/120.f,command);const auto& w=game.world();
        if(!game.error().empty())throw std::runtime_error(game.error());
        if(!w.expedition.player)continue;
        auto* hero=w.space.find(w.expedition.player);
        attack|=hero->motion==Motion3D::Attack;
        blend|=!hero->previousClip.empty()&&hero->blend>0&&hero->blend<1;
        for(auto& a:w.expedition.actors){
            patrol|=a.task==Task3D::Patrol;
            hunt|=a.task==Task3D::Pursue||a.task==Task3D::Flank;
        }
        if(i%150==0)std::cout<<w.sceneId<<" x="<<hero->pos.x<<" z="<<hero->pos.z<<" y="<<hero->pos.y
           <<" hp="<<w.lives<<" kills="<<w.expedition.kills<<" stones="<<w.score<<" target="<<route.target
           <<" corner="<<route.corner<<"/"<<route.corners.size()<<" detours="<<route.recoveries<<std::endl;
    }
    check(game.world().sceneId==4&&game.world().totalScore==6&&route.defeated==9,"adventure clear");
    check(attack&&blend&&patrol&&hunt,"state machine and behavior tree");
    Project training=p;
    auto& guard=*training.space.find(2);
    guard.brain={{Condition3D::Always,Task3D::Guard},{Condition3D::Sees,Task3D::Pursue}};
    auto& actor=*training.space.find(1);
    actor.states[5]={"sprint",.32f,1.06f};
    check(game.start(training,error,true),"custom controller");
    game.tick(.12f,{.up=true,.sprint=true});
    const auto& pose=*game.world().space.find(1);
    check(pose.clip=="sprint"&&pose.motion==Motion3D::Sprint&&pose.blend>0&&pose.blend<1,"sprint crossfade");
    check(game.world().expedition.actors.at(1).branch==0&&game.world().expedition.actors.at(1).task==Task3D::Guard,
          "selector priority");
    game.tick(.06f,{.dodge=true});
    check(game.world().space.find(1)->clip=="dash","dash override");
    check(game.start(p,error,true),"local play");
    for(int i=0;i<3200&&game.world().sceneId==2;++i)game.tick(1/60.f,{});
    check(game.world().sceneId==5,"defeat");
    game.tick(.02f,{.action=true});
    check(game.world().sceneId==2&&game.world().lives==155,"retry");
    std::cout<<"Highlands complete: 2 areas, 6 seals, 9 opponents, defeat and retry\n";
}
}
int main(){
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try{run();}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
    CoUninitialize();
}
