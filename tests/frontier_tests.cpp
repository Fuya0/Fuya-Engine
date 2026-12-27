#include "session.hpp"
#include "frontier_route.hpp"
#include "fuya/stream.hpp"
#include <windows.h>
#include <objbase.h>
#include <iostream>
#include <thread>

namespace {
using namespace studio;
void check(bool ok,const std::string& text){if(!ok)throw std::runtime_error(text);}
void run(){
    auto dir=fs::current_path()/".codex"/"qa"/("open-"+std::to_string(GetTickCount64()));
    Session editor;
    auto file=dir/"Mist.fuya";
    if(!editor.ruins(file,false,true,false,true))throw std::runtime_error(utf8(editor.message));
    std::string error;
    Project p;
    if(!loadProject(p,file,error))throw std::runtime_error(error);
    check(p.space==editor.project.space&&p.story==editor.project.story,"world serialization");
    auto& m=p.space;
    check(m.frontier.enabled&&!m.find(1)->tracks.empty(),"missing world / layers");
    m.frontier.radius=6;check(!saveProject(p,file,error),"unbounded streaming radius");m.frontier.radius=2;
    auto& event=m.find(1)->tracks.front().events.front();
    auto old=event;event={.5f,3,"missing.wav"};check(!saveProject(p,file,error),"missing event audio");event=old;
    Game g;g.saveFolder(dir/"saves");
    if(!g.start(p,error,true))throw std::runtime_error(error);
    auto& live=g.world().space;
    check(live.objects.size()<m.objects.size(),"defer region props");
    SceneStream pages;pages.reset(p);
    auto visit=[&](V3 pos){
        for(int i=0;i<1200;++i){
            auto& view=pages.view(p,p,live,pos);
            if(!pages.profile().streaming)return &view;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        throw std::runtime_error("async region timeout");
    };
    auto* v=visit({-130,0,-36});
    check(v->asset("clan0.png")&&v->asset("clan0.png")->decoded&&!v->asset("clan1.png"),"cold cell texture");
    auto first=live.scenery;
    auto stat=pages.profile();check(stat.cells==25&&stat.instances>150&&stat.built==25,"fixed page budget");
    visit({-123,0,-36});check(pages.profile().built==30&&pages.profile().retired==5,"edge reuse");
    pages.view(p,p,live,{0,0,0}); // Obsolete request before it publishes.
    v=visit({127,0,34});
    check(v->asset("clan1.png")&&!v->asset("clan0.png")&&pages.profile().cellDrops>0,"evict far texture");
    visit({255,0,255});check(pages.profile().cells==9,"finite world boundary");
    visit({-130,0,-36});check(*live.scenery==*first,"stable regeneration");
    g.tick(.02f,{.interact=true});g.tick(.02f,{});
    check(g.world().journal.node==2,"opening");
    auto initial=g.world().entities.front().text;
    check(initial.find("1 / 7")!=std::string::npos,"Lua logbook: "+initial);
    bool sprint=false;
    for(int t=0;t<1600;++t){
        g.tick(1.f/120,{.left=true,.sprint=true});
        auto& o=*live.find(1);sprint|=o.motion==Motion3D::Sprint;
        if(t%15==0)pages.view(p,p,live,o.pos);
        check(g.world().sceneId==2&&o.pos.y>m.fall,"continuous physics");
        if(o.pos.x< -119)break;
    }
    auto here=live.find(1)->pos;
    check(here.x< -116&&sprint,"crossed four cells in one scene");
    check(g.world().entities.front().text.find("2 / 7")!=std::string::npos,"second landmark");
    if(!g.saveSlot(dir/"trip.sav",error))throw std::runtime_error(error);
    Game fresh;check(fresh.start(p,error),"restart");if(!fresh.loadSlot(dir/"trip.sav",error))throw std::runtime_error(error);
    check(fresh.world().space.find(1)->pos==here,"restored hero position");
    fresh.tick(.01f,{});
    check(fresh.world().entities.front().text.find("2 / 7")!=std::string::npos,"persistent Lua exploration");
    survey_qa::Route trip;
    Game flight;if(!flight.start(p,error))throw std::runtime_error(error);
    flight.saveFolder(dir/"journey");
    int last=-1;
    while(!trip.end){
        auto input=trip.next(flight.world());
        flight.tick(1/120.f,input);input.lookX=0;flight.tick(1/120.f,input);
        check(flight.error().empty(),flight.error());
        auto& frame=flight.world();
        if(frame.sceneId==2&&(last!=trip.leg||trip.frame%600==0)){
            last=trip.leg;auto pos=frame.space.find(1)->pos;
            std::cout<<"Leg "<<trip.leg<<" t="<<trip.frame<<" pos="<<pos.x<<","<<pos.z<<" stamps="<<frame.score
                     <<" hp="<<frame.lives<<" kills="<<frame.expedition.kills<<" "<<frame.entities.front().text<<std::endl;
        }
    }
    check(flight.world().sceneId==4&&flight.world().totalScore==3,"full survey ending");
    Game restart;check(restart.start(p,error),"restart after ending");
    restart.saveFolder(dir/"journey");restart.tick(.016f,{.resume=true});restart.tick(.016f,{});
    check(restart.world().sceneId==2&&restart.world().entities.at(0).text.find("7 / 7")!=std::string::npos,"seven landmarks");
    auto stat2=pages.profile();
    std::cout<<"OPEN OK "<<stat2.built<<" loaded "<<stat2.retired<<" retired, "
             <<stat2.cellImports<<" decoded "<<stat2.cellDrops<<" released, x="<<here.x<<"\n";
}
}
int main(){
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try{run();}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
    CoUninitialize();
}
