#include "session.hpp"
#include "ruins_route.hpp"
#include <windows.h>
#include <objbase.h>
#include <fstream>
#include <iostream>
namespace {
using namespace studio;
void check(bool result,std::string reason){if(!result)throw std::runtime_error(reason);}
void run(){
    auto root=fs::current_path()/".codex"/"qa"/("dawn-"+std::to_string(GetTickCount64()));
    Session editor;
    auto file=root/"Dawn.fuya";
    check(editor.ruins(file,false,true,true),"generate adventure");
    auto& p=editor.project;std::string error;
    Project copy;check(loadProject(copy,file,error),error);
    check(p.story==copy.story&&p.scenes==copy.scenes&&p.story.nodes.size()==8,"roundtrip");
    copy.story.nodes.front().next=999;
    check(!saveProject(copy,file,error),"missing link");
    copy=p;copy.story.boss=1;check(!saveProject(copy,file,error),"bad boss");
    auto enter=[&](Game& g,bool armor){
        check(g.start(p,error,true),error);g.saveFolder(root/"saves");
        g.tick(.02f,{.interact=true});g.tick(.02f,{});
        g.tick(.02f,{.interact=!armor,.choice=armor});g.tick(.02f,{});
        g.tick(.02f,{.interact=true});g.tick(.02f,{});
        check(g.world().journal.node==5&&g.world().journal.gear==(armor?2:1),"dialogue and choice");
    };
    Game g;enter(g,true);
    g.tick(.015f,{.gear=true});g.tick(.015f,{.ward=true});
    check(g.world().journal.bag&&g.world().journal.equipped==0,"unequip");
    g.tick(.015f,{});g.tick(.015f,{.ward=true});g.tick(.015f,{.gear=true});
    check(!g.world().journal.bag&&g.world().journal.equipped==2,"equip");
    check(g.saveSlot(root/"armor.sav",error),error);
    Game fresh;check(fresh.start(p,error),error);check(fresh.loadSlot(root/"armor.sav",error),error);
    check(fresh.world().journal.choice==2&&fresh.world().journal.gear==2,"load branch");
    std::ofstream(root/"broken.sav")<<"invalid";
    check(!fresh.loadSlot(root/"broken.sav",error)&&fresh.world().journal.gear==2,"invalid save rollback");
    check(g.start(p,error,true),error);
    g.tick(.02f,{.interact=true});g.tick(.02f,{});
    g.tick(.02f,{.interact=true});g.tick(.02f,{});
    g.tick(.02f,{.interact=true});g.tick(.02f,{});
    for(int i=0;i<3200&&g.world().sceneId==2;++i)g.tick(1/60.f,{});
    check(g.world().sceneId==5&&g.world().journal.gear==0,"failure restores original loadout");
    g.tick(.02f,{.action=true});
    check(g.world().sceneId==2&&g.world().journal.completed==0&&g.world().journal.node==1,"retry chapter");
    copy=p;copy.story.nodes[4].next=5;
    check(!g.start(copy,error,true)&&!saveProject(copy,file,error),"automatic task cycle rejected");
    check(g.start(p,error),error);g.saveFolder(root/"route");
    ruins_qa::Route route;route.story=true;
    bool rage=false,warning=false,checkpoint=false,cast=false,shield=false;
    for(int t=0;t<17000&&g.world().sceneId!=4;++t){
        auto input=route.next(g.world());
        g.tick(1/120.f,input);g.tick(1/120.f,input);
        check(g.error().empty(),g.error());
        auto& w=g.world();auto& f=w.expedition;auto& j=w.journal;
        if(!f.player)continue;
        auto& hero=*w.space.find(f.player);
        if(t%180==0)std::cout<<w.sceneId<<"/"<<j.node<<" x="<<hero.pos.x<<" z="<<hero.pos.z<<" hp="<<w.lives
            <<" kills="<<f.kills<<" clues="<<w.score<<" gear="<<j.gear<<" casts="<<j.casts<<std::endl;
        if(w.sceneId==6){
            warning|=j.windup>0;
            rage|=f.actors.back().hp*2<=f.actors.back().maxHp&&f.actors.back().hp>0;
        }
        cast|=j.wave>0;shield|=j.shield>0;
        if(!checkpoint&&w.sceneId==3&&w.score>=1&&f.kills>=1&&w.ground&&j.node>=4){
            auto location=hero.pos;int dead=f.kills,clues=w.score,task=j.node;
            check(g.saveSlot(root/"travel.sav",error),error);
            Game resumed;check(resumed.start(p,error),error);
            check(resumed.loadSlot(root/"travel.sav",error),error);
            auto& world=resumed.world();
            check(world.sceneId==3&&world.score==clues&&world.expedition.kills==dead&&
                world.journal.node==task&&world.journal.gear==15&&world.space.find(1)->pos==location,"restore state");
            int count=0;for(auto& o:world.space.objects)if(o.role==Role3D::Pickup&&o.visible)++count;
            check(count+clues==3,"restore collectibles");
            resumed.tick(.1f,{.up=true});check(resumed.world().lives>0,"restored physics");
            checkpoint=true;
        }
    }
    check(g.world().sceneId==4&&g.world().totalScore==6&&route.defeated==10&&g.world().journal.choice==1,"victory");
    check(rage&&warning&&checkpoint&&cast&&shield,"boss stages, save, abilities");
    check(fresh.start(p,error),error);fresh.saveFolder(root/"route");fresh.tick(.01f,{.resume=true});
    check(fresh.world().sceneId==6&&fresh.world().journal.gear==15&&fresh.world().expedition.kills==1,"automatic continue");
    std::cout<<"DAWN OK: both choices, 3 chapters, 6 clues, 10 opponents, both skills, boss, restart, checkpoint, credits\n";
}
}
int main(){
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try{run();}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
    CoUninitialize();
}
