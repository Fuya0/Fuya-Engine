#include "space_game.hpp"
#include <DirectXMath.h>

namespace fuya::studio {
namespace {
float dot3(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
float length3(V3 a){return std::sqrt(dot3(a,a));}
V3 rotate(V3 v,const DirectX::XMMATRIX& m){
    using namespace DirectX;
    XMFLOAT3 out;
    XMStoreFloat3(&out,XMVector3TransformNormal(XMVectorSet(v.x,v.y,v.z,0),m));
    return {out.x,out.y,out.z};
}
void burst(Space& m,V3 p,unsigned color,int count){
    for(int i=0;i<count&&m.sparks.size()<320;++i){
        float angle=i*2.39996f, speed=1.3f+(i%7)*.46f;
        m.sparks.push_back({p,{std::cos(angle)*speed,1.5f+(i%9)*.6f,std::sin(angle)*speed},
            .28f+.025f*(i%11),.043f+.012f*(i%5),color});
    }
}
void finish(World& w,bool success){
    if(w.finishClock>0)return;
    w.success=success;w.finishClock=.54f;
}
void score(World& w,int n){
    w.totalScore=int(std::clamp(static_cast<long long>(w.totalScore)+n-w.score,0LL,2147483647LL));
    w.score=n;
}
// Resolve a sphere against an oriented box in its local frame. Returns the
// contact normal in world space. Also copes with spawn points inside the box.
V3 resolve(Object3D& ball,const Object3D& tile,float r,V3& v){
    using namespace DirectX;
    V3 d=ball.pos-tile.pos,h=tile.size*.5f;
    if(dot3(d,d)>std::pow(length3(h)+r+.001f,2.f))return {};
    constexpr float rad=.01745329252f;
    auto m=XMMatrixRotationRollPitchYaw(tile.rotation.x*rad,tile.rotation.y*rad,tile.rotation.z*rad);
    auto q=rotate(d,XMMatrixTranspose(m));
    auto nearest=V3{std::clamp(q.x,-h.x,h.x),std::clamp(q.y,-h.y,h.y),std::clamp(q.z,-h.z,h.z)};
    V3 n=q-nearest;
    float len=length3(n);
    if(len>r+.0003f)return {};
    if(len<.00001f){
        auto x=h.x-std::abs(q.x),y=h.y-std::abs(q.y),z=h.z-std::abs(q.z);
        len=-std::min({x,y,z});
        n=(-len==y)?V3{0,std::copysign(1.f,q.y),0}:(-len==x)?V3{std::copysign(1.f,q.x),0,0}:V3{0,0,std::copysign(1.f,q.z)};
    }else n=n*(1.f/len);
    n=rotate(n,m);
    if(tile.role!=Role3D::Hazard){
        ball.pos=ball.pos+n*(r-len);
        v=v-n*std::min(0.f,dot3(v,n));
    }
    return n;
}
}
bool fireGraph(World& w,const Scene& scene,GraphEvent event){
    if(scene.graph.nodes.empty())return false;
    auto result=runGraph(scene.graph,w.graph,event,w.score,scene.goal);
    if(!result.handled)return false;
    score(w,result.score);
    if(result.jump>0){
        w.velocity.y=result.jump;
        if(!scene.space.enabled)for(auto& e:w.entities)if(e.control&&e.visible)e.vy=-result.jump*30;
    }
    for(auto& sound:result.sounds)if(w.sounds.size()<64)w.sounds.push_back(sound);
    for(auto& message:result.messages){
        if(w.console.size()<32)w.console.push_back({false,"[Graph] "+message});
        w.hint=message;w.messageClock=2.1f;
    }
    if(result.win||result.lose){
        if(scene.space.enabled)finish(w,result.win);
        else w.phase=result.win?Phase::Won:Phase::Lost;
    }
    return true;
}

void advanceSpace(World& w,const Scene& scene,const Pad& pad,float dt){
    auto& m=w.space;
    for(auto& p:m.sparks){p.velocity.y-=12*dt;p.pos=p.pos+p.velocity*dt;p.life-=dt;}
    std::erase_if(m.sparks,[](auto& p){return p.life<=0;});
    w.messageClock=std::max(0.f,w.messageClock-dt);
    if(w.finishClock>0){
        w.finishClock-=dt;
        if(w.finishClock<=0)w.phase=w.success?Phase::Won:Phase::Lost;
        return;
    }
    Object3D* avatar=nullptr;
    V3 carry{};
    for(size_t i=0;i<m.objects.size();++i){
        auto& o=m.objects[i];if(!o.visible)continue;
        if(o.role==Role3D::Player)avatar=&o;
        if(o.role==Role3D::Mover){
            V3 before=o.pos;
            o.pos=scene.space.objects[i].pos+o.travel*std::sin(w.time*6.2831853f/o.period);
            if(w.ground==o.id)carry=o.pos-before;
        }
    }
    if(!avatar)return;
    auto& ball=*avatar;auto& v=w.velocity;
    auto r=ball.size.x*.5f;
    ball.pos=ball.pos+carry;
    float x=float(pad.right)-float(pad.left),z=float(pad.up)-float(pad.down);
    float yaw=m.camera.yaw*.01745329252f;
    V3 dir{x*std::cos(yaw)+z*std::sin(yaw),0,z*std::cos(yaw)-x*std::sin(yaw)};
    bool moving=x!=0||z!=0;
    if(moving)dir=dir*(m.speed/length3(dir));
    const float response=1-std::exp(-dt*(w.ground?(moving?19.f:24.f):9.f));
    v.x+=response*(dir.x-v.x);v.z+=response*(dir.z-v.z);
    w.jumpQueue=(pad.action&&!w.jumpHeld)?.14f:std::max(0.f,w.jumpQueue-dt);
    w.jumpHeld=pad.action;
    w.coyote=w.ground?.11f:std::max(0.f,w.coyote-dt);
    if(w.coyote>0&&w.jumpQueue>0){
        if(!fireGraph(w,scene,GraphEvent::Jump))v.y=m.jump;
        w.jumpQueue=w.coyote=0;
        burst(m,ball.pos-V3{0,r,0},0xb3fffb,9);
    }
    v.y=std::max(-35.f,v.y-m.gravity*dt);
    ball.pos=ball.pos+v*dt;
    w.ground=0;
    bool danger=ball.pos.y<m.fall;
    int gate=0;
    for(auto& o:m.objects){
        if(!o.visible)continue;
        switch(o.role){
        case Role3D::Mover:case Role3D::Platform:case Role3D::Hazard:case Role3D::Spring:{
            auto normal=resolve(ball,o,r,v);
            if(o.role==Role3D::Hazard){danger|=dot3(normal,normal)>.5f;break;}
            if(normal.y>.55f&&v.y<.3f){
                if(o.role==Role3D::Spring){
                    burst(m,ball.pos,0xd7a3ff,18);
                    fireGraph(w,scene,GraphEvent::Jump);
                    v.y=m.jump*1.34f;w.coyote=0;
                }else w.ground=o.id;
            }
            break;
        }
        case Role3D::Pickup:
            if(length3(o.pos-ball.pos)<r+.6f*std::max(o.size.x,o.size.y)){
                o.visible=false;++w.gems;
                burst(m,o.pos,o.color,23);
                if(!fireGraph(w,scene,GraphEvent::Pickup))score(w,std::min(1000000000,w.score)+1);
            }break;
        case Role3D::Exit:
            if(length3(o.pos-ball.pos)<r+.44f*std::max(o.size.x,o.size.y))gate=o.id;
            break;
        default:break;
        }
    }
    m.unlocked=w.score>=scene.goal;
    if(danger){
        if(!fireGraph(w,scene,GraphEvent::Danger))finish(w,false);
        burst(m,ball.pos,0xff596a,42);
    }else if(gate&&gate!=w.lastGate){
        if(!fireGraph(w,scene,GraphEvent::Portal)){
            if(m.unlocked)finish(w,true);
            else{w.hint="收集剩下的晶体，再进入星门";w.messageClock=1.6f;}
        }
    }
    w.lastGate=gate;
    if(w.finishClock>0){
        if(w.success)burst(m,ball.pos,0x5cffff,60);
        ball.visible=false;
        if(!w.success)score(w,0); // failed attempts do not inflate run totals
    }
    if(m.camera.follow){
        V3 target=scene.space.camera.target+ball.pos;
        target.y=std::max(m.fall+3.f,target.y);
        auto offset=target-m.camera.target;
        offset.y*=.38f;
        m.camera.target=m.camera.target+offset*(1-std::exp(-12*dt));
    }
}
}
