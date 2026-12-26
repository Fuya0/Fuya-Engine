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
    auto root=fs::current_path()/".codex"/"qa"/("adventure-"+std::to_string(GetTickCount64()));
    auto path=root/"temple"/"expedition.fuya";
    Session s;
    if(!s.ruins(path))throw std::runtime_error(utf8(s.message));
    Project p;
    check(loadProject(p,path,error)&&p.scenes==s.project.scenes&&p.space==s.project.space,"v6 round trip");
    check(p.space.adventure&&p.space.objects.size()>30&&p.assets.size()>=10,"template");
    check(!s.removeResource(0)&&!s.removeResource(1),"protect glb references");
    Project bad=p;bad.space.objects.front().metallic=1.5f;
    check(!saveProject(bad,path,error),"invalid pbr");
    bad=p;bad.space.objects.front().mass=-2;
    check(!saveProject(bad,path,error),"invalid rigid body");
    Game game;
    if(!game.start(p,error))throw std::runtime_error(error);
    ruins_qa::Route route;
    bool nav=false,attack=false,death=false;
    for(int i=0;i<7000&&game.world().sceneId!=4;++i){
        auto command=route.next(game.world());game.tick(1/60.f,command);
        auto& w=game.world();check(game.error().empty(),"runtime error");
        if(!w.expedition.player)continue;
        auto* hero=w.space.find(w.expedition.player);
        nav|=w.expedition.paths>0;attack|=hero->clip=="attack";death|=w.expedition.kills>0;
        if(i%90==0)std::cout<<w.sceneId<<"  x="<<hero->pos.x<<" z="<<hero->pos.z<<" y="<<hero->pos.y
           <<" hp="<<w.lives<<" kills="<<w.expedition.kills<<" stones="<<w.score<<" target="<<route.target<<std::endl;
    }
    check(game.world().sceneId==4&&game.world().totalScore==6&&route.defeated==7&&nav&&attack&&death,"clear expedition");
    check(game.start(p,error,true),"local play");
    game.tick(.1f,{});auto y=game.world().space.find(1)->pos.y;
    game.tick(.1f,{.action=true});check(game.world().space.find(1)->pos.y>y+.2f,"jump");
    game.tick(.82f,{});game.tick(.08f,{.dodge=true,.lookX=26});
    check(game.world().expedition.actors.front().dash>0&&game.world().expedition.heading==26,"dash and orbit");
    check(game.start(p,error,true),"new life");
    for(int i=0;i<2200&&game.world().sceneId==2;++i)game.tick(1/60.f,{});
    check(game.world().sceneId==5,"lose without attacking");
    game.tick(.02f,{.action=true});check(game.world().sceneId==2&&game.world().lives==125,"retry");
    game.tick(.2f,{.up=true});
    V3 from=game.world().space.find(1)->pos;
    check(game.reload(p,error)&&game.world().space.find(1)->pos==from,"hot reload preserves player");
    // A screen button must coexist with movement, and a portal is edge-triggered.
    Project controls=p;
    controls.space.camera.follow=false;
    controls.space.camera.yaw=0;
    controls.space.clearEnemies=false;controls.goal=0;
    controls.graph.nodes={{1,GraphOp::Portal,0,0,0,"",2},{2,GraphOp::AddScore,210,0,1,""}};
    for(auto& o:controls.space.objects){
        if(o.role==Role3D::Exit)o.pos={0,1,0};
        if(o.role==Role3D::Enemy)o.visible=false;
    }
    Entity home;home.id=32;home.ui=true;home.shape=Shape::Button;home.x=300;home.y=120;
    home.w=200;home.h=64;home.target=1;controls.entities.push_back(home);
    check(game.start(controls,error,true),"HUD controls");
    game.tick(.18f,{.rightCam=true,.lookX=75});
    check(game.world().score==1&&game.world().expedition.heading==0,"portal fired twice or camera drifted");
    game.tick(.12f,{.action=true});
    check(game.world().sceneId==2&&game.world().space.find(1)->pos.y>1.25f,"jump with HUD");
    game.tick(.03f,{.click=true,.mx=300,.my=120});
    check(game.world().sceneId==1,"click on HUD");
    auto blank=root/"empty"/"studio.fuya";
    check(s.ruins(blank,true)&&s.project.space.adventure&&s.project.space.objects.empty(),"empty template");
    check(s.addScene("Zone")&&s.project.space.adventure,"new scene preserves game mode");
}
}
int main(){
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try{run();}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
    CoUninitialize();
}
