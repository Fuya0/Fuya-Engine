#pragma once
#include "fuya/dynamics.hpp"
#include "fuya/project.hpp"
#include <stdexcept>

// Play through normal input, without teleporting, unlocking or changing HP.
namespace survey_qa {
using namespace fuya::studio;
struct Route {
    int detour{},frame{},leg{},stall{},lastLeg{-1},corner{},lastTarget{-1},combat{};
    Dynamics map;
    std::vector<V3> path;
    bool mapped{},loaded{},saved{},lake{},boss{},end{};
    V3 last{};
    Pad next(const World& w){
        Pad pad;++frame;
        if(w.sceneId==1){pad.action=frame==18;return pad;}
        if(w.sceneId==4){end=true;return pad;}
        auto& f=w.expedition;
        if(w.sceneId!=2||!f.player)throw std::runtime_error("Lost the open-world route");
        auto here=w.space.design(w.space.find(f.player)->pos);
        if(frame>23500)throw std::runtime_error("Survey timed out at "+std::to_string(leg)+" x="+std::to_string(here.x)+" z="+std::to_string(here.z));
        if(!loaded){
            std::string error;
            auto design=w.space;
            for(auto& o:design.objects)o.pos=design.design(o.pos);
            design.terrain.offsetX=design.terrain.offsetZ=0;
            if(!map.build(design,error))throw std::runtime_error(error);
            loaded=true;
        }
        if(frame<42)return pad;
        if(w.journal.node==1||w.journal.node==6){pad.interact=frame%4==2;return pad;}
        if(frame>=76&&frame<=82){pad.atlas=true;pad.rightCam=frame==78||frame==79;return pad;}
        if(w.finishClock)return pad;
        const V3 stops[]={{0,0,-7},{-130,0,-36},{-130,0,125},{115,0,-110},{127,0,34},{0,0,145},{0,0,202},{0,0,222}};
        auto distance=[](V3 a,V3 b){return std::hypot(a.x-b.x,a.z-b.z);};
        if((leg==0||leg==2||leg==3)&&distance(here,stops[leg])<1.9f)++leg;
        if(leg==1&&w.score>=1)leg=2;
        if(leg==4&&w.score>=2)leg=5;
        if(leg==5&&w.score>=3)leg=6;
        if(leg==6&&!w.journal.node)leg=7;
        V3 goal=stops[leg];
        if(leg==3&&w.space.terrain.span>900&&detour<4){
            constexpr V3 outer[]={{-355,0,300},{352,0,300},{344,0,-320},{-350,0,-285}};
            if(distance(here,outer[detour])<12){++detour;lastLeg=-1;}
            if(detour<4)goal=outer[detour];
        }
        if(w.space.terrain.endless&&leg==0&&here.z< -48.f){
            // Follow the southern approach through streaming boundaries.
            pad.up=true;pad.walk=frame<111;pad.sprint=frame>=140;return pad;
        }
        int enemy=0;
        for(auto& a:f.actors)if(a.id!=f.player&&a.hp){
            auto& foe=*w.space.find(a.id);
            auto centre=w.space.design(foe.pos);
            if(distance(here,centre)>8.f)continue;
            pad.storm=frame%5==0;pad.ward=frame%7==0;
            enemy=a.id;goal=centre;
            if(distance(here,goal)<2.6f&&map.clear(here,goal)){
                pad.attack=true;return pad;
            }
        }
        if(leg!=lastLeg||enemy!=lastTarget||(enemy&&frame%18==0)||frame%212==0){
            path=map.path(here,goal,.48f);corner=0;lastLeg=leg;lastTarget=enemy;
        }
        while(corner<int(path.size())&&distance(here,path[corner])<.55f)++corner;
        auto dir=(corner<int(path.size())?path[corner]:goal)-here;
        float desired=std::atan2(dir.x,dir.z)*57.2957795f;
        pad.lookX=std::clamp(std::remainder(desired-f.heading,360.f),-12.f,12.f);
        pad.up=std::abs(std::remainder(desired-f.heading,360.f))<28;
        pad.sprint=!enemy;
        if(frame%54==0){
            if(distance(here,last)<.6f){stall=10;pad.action=true;lastLeg=-1;}
            last=here;
        }
        if(stall>0){--stall;pad.right=true;}
        return pad;
    }
};
}
