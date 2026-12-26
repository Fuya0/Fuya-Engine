#pragma once
#include "fuya/project.hpp"
#include <stdexcept>

// Feedback controller shared by deterministic tests and the player's opt-in
// keyboard smoke test. It can read the world and only sends ordinary inputs.
namespace sky_qa {
using namespace fuya::studio;
struct Route{
    int scene{},frame{},turn{};
    Pad next(const World& w){
        if(w.sceneId!=scene){
            if(w.sceneId!=scene+1||w.sceneId>5)throw std::runtime_error("Skyway unexpected scene "+std::to_string(w.sceneId));
            scene=w.sceneId;frame=turn=0;
        }
        ++frame;
        Pad p;
        if(scene==1||scene==5){p.action=scene==1&&frame==35;return p;}
        auto* ball=w.space.find(1);
        if(!ball||frame>500)throw std::runtime_error("Skyway stuck in "+std::to_string(scene));
        if(frame<=20||w.finishClock>0)return p;
        auto [x,y,z]=ball->pos;
        if(scene==2)p.up=true;
        if(scene==3){
            if(turn==0&&z>=4.26f)++turn;
            if(turn==1&&x>=3.73f)++turn;
            if(turn==2&&z>=10.68f)++turn;
            if(turn==3&&x<=.2f)++turn;
            p.up=turn==0||turn==2||turn==4;
            p.right=turn==1;p.left=turn==3;
            p.action=turn==2&&z>=5.27f&&z<5.8f;
        }
        if(scene==4){
            p.up=true;p.action=(z>2.6f&&z<3.2f)||(z>8.63f&&z<9.22f);
            if(z>5){p.right=x<-.23f;p.left=x>.23f;}
        }
        return p;
    }
};
}
