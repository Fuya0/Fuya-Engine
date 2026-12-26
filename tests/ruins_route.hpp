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
    bool fight{},ready{};
    Pad next(const World& w){
        if(scene!=w.sceneId){
            if(w.sceneId!=scene+1||w.sceneId>4)throw std::runtime_error("Unexpected ruins scene "+std::to_string(w.sceneId));
            scene=w.sceneId;frame=target=0;
            if(scene==2||scene==3){
                std::string error;
                if(!map.build(w.space,error))throw std::runtime_error(error);
            }
        }
        Pad p;++frame;
        if(scene==1||scene==4){p.action=scene==1&&frame==37;return p;}
        auto& f=w.expedition;
        if(frame>3300)throw std::runtime_error("Ruins traversal timed out "+std::to_string(scene));
        if(frame<29)return p;
        defeated=std::max(defeated,(scene==3?3:0)+f.kills);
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
        if(!goal)goal=enemy;
        if(!goal)for(auto& o:w.space.objects)if(o.role==Role3D::Exit){goal=&o;break;}
        if(!goal)throw std::runtime_error("Missing portal");
        if(target!=goal->id||frame%15==0){
            target=goal->id;corners=map.path(pos,goal->pos,.53f);corner=0;
        }
        while(corner<int(corners.size())&&distance(pos,corners[corner])<.32f)++corner;
        auto dir=(corner<int(corners.size())?corners[corner]:goal->pos)-pos;
        float limit=std::max(.06f,.33f*std::max(std::abs(dir.x),std::abs(dir.z)));
        p.left=dir.x<-limit;p.right=dir.x>limit;p.up=dir.z>limit;p.down=dir.z<-limit;
        if(enemy&&best<2.82f)p.attack=true;
        return p;
    }
};
}
