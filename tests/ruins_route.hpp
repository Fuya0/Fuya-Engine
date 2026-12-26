#pragma once
#include "fuya/dynamics.hpp"
#include "fuya/project.hpp"
#include <stdexcept>

namespace ruins_qa {
using namespace fuya::studio;
struct Route {
    int scene{},frame{},target{},corner{},defeated{};
    Dynamics map;
    std::vector<V3> corners;
    bool fight{},ready{},story{};
    V3 lastPosition{};
    int dodgeSteps{},recoveries{};
    Pad next(const World& w){
        if(scene!=w.sceneId){
            if(story?w.sceneId!=(scene==3?6:scene==6?4:scene+1):(w.sceneId!=scene+1||w.sceneId>4))throw std::runtime_error("Unexpected ruins scene "+std::to_string(w.sceneId));
            scene=w.sceneId;frame=target=dodgeSteps=recoveries=0;lastPosition={};
            if(scene==2||scene==3||scene==6){
                std::string error;
                if(!map.build(w.space,error))throw std::runtime_error(error);
            }
        }
        Pad p;++frame;
        if(scene==1||scene==4){p.action=scene==1&&frame==37;return p;}
        auto& f=w.expedition;
        const bool wide=w.space.terrain.valid();
        if(frame>(wide?5500:3300))throw std::runtime_error("Traversal timeout in "+std::to_string(scene)+" goal "+std::to_string(target)+
            " x="+std::to_string(w.space.find(f.player)->pos.x)+" z="+std::to_string(w.space.find(f.player)->pos.z)+
            " kills="+std::to_string(f.kills)+" seals="+std::to_string(w.score));
        if(frame<29)return p;
        if(story){
            auto& j=w.journal;
            p.interact=frame%12==1;
            p.storm=(j.gear&4)&&frame%31==3;
            p.ward=(j.gear&8)&&frame%61==7;
        }
        defeated=std::max(defeated,(scene==6?9:scene==3?(wide?4:3):0)+f.kills);
        if(w.finishClock>0)return p;
        auto pos=w.space.find(f.player)->pos;
        auto distance=[](V3 a,V3 b){return std::hypot(a.x-b.x,a.z-b.z);};
        const Object3D* goal=nullptr;
        const Object3D* enemy=nullptr;
        float best=100;
        for(auto& a:f.actors)if(a.id!=f.player&&a.hp>0){
            auto& o=*w.space.find(a.id);
            float d=distance(pos,o.pos);
            if(d<best){best=d;enemy=&o;}
        }
        if(enemy&&best<2.45f&&map.clear(pos,enemy->pos)){
            p.attack=true;return p;
        }
        for(auto& o:w.space.objects)if(o.visible&&o.role==Role3D::Pickup){goal=&o;break;}
        if(wide&&enemy&&best<8.f)goal=enemy;
        if(!goal)goal=enemy;
        if(!goal)for(auto& o:w.space.objects)if(o.role==Role3D::Exit){goal=&o;break;}
        if(!goal)throw std::runtime_error("Missing portal");
        if(target!=goal->id||frame%15==0){
            target=goal->id;corners=map.path(pos,goal->pos,wide?.45f:.53f);corner=0;
        }
        while(corner<int(corners.size())&&distance(pos,corners[corner])<.32f)++corner;
        auto dir=(corner<int(corners.size())?corners[corner]:goal->pos)-pos;
        float limit=std::max(.06f,.33f*std::max(std::abs(dir.x),std::abs(dir.z)));
        p.left=dir.x<-limit;p.right=dir.x>limit;p.up=dir.z>limit;p.down=dir.z<-limit;
        if(enemy&&best<2.82f)p.attack=true;
        // Moving crates are absent from the baked route. If forward
        // progress stops, sidestep and jump just as a player can.
        if(wide&&frame%42==0){
            if(distance(pos,lastPosition)<.52f){
                dodgeSteps=17;++recoveries;target=0;p.action=true;
            }
            lastPosition=pos;
        }
        if(wide&&dodgeSteps){
            --dodgeSteps;
            if(std::abs(dir.z)>=std::abs(dir.x)){
                p.left=recoveries%3==0;p.right=!p.left;
            }else{
                p.down=recoveries%3==0;p.up=!p.down;
            }
        }
        return p;
    }
};
}
