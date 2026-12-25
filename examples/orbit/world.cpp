#include "orbit.hpp"
#include <algorithm>
#include <cstdint>

namespace orbit {
using namespace lab::paint;
namespace {
// Seeded procedural sky. Rendering never advances the simulation RNG.
struct Noise {
    std::uint32_t state=4317;
    float next() {
        state=state*1664525u+1013904223u;
        return float(state>>8)/16777216.f;
    }
};

void sky(Canvas& c, float time) {
    Noise noise;
    c.rect(field.x,field.y,field.w,field.h,rgb(0x060c19));
    c.glow(225,656,409,rgb(0x123c62,.59f));
    c.glow(830,210,378,rgb(0x303363,.65f));
    c.glow(895,640,306,rgb(0x122958,.50f));
    for (int i=0;i<78;++i) {
        const float x=field.x+noise.next()*field.w;
        const float y=660-.47f*x+noise.next()*142;
        c.glow(x,y,30+noise.next()*120,rgb(i%2 ? 0x4167af : 0x244392,.086f));
    }
    for (int i=0;i<1220;++i) {
        const float x=field.x+noise.next()*field.w;
        const float y=field.y+noise.next()*field.h;
        const float intensity=noise.next();
        const float a=.15f+.65f*intensity;
        const float r=.38f+intensity*.56f;
        c.rect(x,y,1.4f*r,1.4f*r,rgb(i%4 ? 0xbcdcff : 0xffdfac,a));
        if (i%68==0) {
            const float t=.64f+.3f*std::sin(time*1.9f+i);
            c.glow(x,y,11,rgb(0x8aafff,t));
            c.line(x-4,y,x+4,y,rgb(0xccefff,t),.8f);
            c.line(x,y-4,x,y+4,rgb(0xf3ffff,t),.8f);
        }
    }
}

// Rotate a projected orbital ellipse by -19 degrees.
Vec2 disk(float x,float y) {
    return center+Vec2{.945519f*x+.325568f*y,-.325568f*x+.945519f*y};
}

void dust(Canvas& c, float time) {
    Noise noise;
    for (const float r:{209.f,306.f,410.f,521.f}) {
        c.ellipse(center.x,center.y,r,r*.56f,rgb(0x64bffe,.20f),.85f,-19);
        for (int j=0;j<48;++j) {
            const Vec2 v=unit(j*tau/48);
            stroke(c,disk(r*v.x,r*.56f*v.y),disk((r+4)*v.x,(r*.56f+3)*v.y),rgb(0x73cfff,.38f),1);
        }
    }
    for (int i=0;i<390;++i) {
        const float r=123+noise.next()*414;
        const float a=noise.next()*tau+time*1500.f/(r*std::sqrt(r));
        const float slope=.31f+noise.next()*.36f;
        const Vec2 u=unit(a);
        const Vec2 p=disk(u.x*r,u.y*r*slope);
        const Vec2 d=disk(-u.y,u.x*slope)-center;
        const float power=noise.next();
        const unsigned color=i%5==0 ? 0xffb452 : (i%2 ? 0x50ebfa : 0x639bff);
        const float size=power*power;
        stroke(c,p-d*(2+size*17),p,rgb(color,.13f+.62f*size),.65f+size);
        if (power>.70f) {
            halo(c,p,8,rgb(color,.53f));
            dot(c,p,size*1.7f,rgb(color));
        }
    }
}

void singularity(Canvas& c,float time) {
    Noise noise;
    constexpr float x=center.x,y=center.y;
    c.glow(x,y,266,rgb(0xff6328,.31f));
    c.glow(x,y,150,rgb(0xff9d44,.85f));
    for (int i=0;i<56;++i) {
        const float r=95+196*noise.next();
        const float b=1-(r-95)/205;
        c.ellipse(x,y,r,r*(.145f+.078f*noise.next()),rgb(i%2 ? 0xff722d:0xffb24e,.09f+.36f*b),1+3*b,-19);
    }
    c.ring(x,y,73,rgb(0xf46119,.18f),43);
    c.ring(x,y,74,rgb(0xff8835,.43f),20);
    c.ring(x,y,72,rgb(0xffbd57),8);
    c.ring(x,y,70,rgb(0xfff3c3),4.5f);
    c.circle(x,y,horizon+2,rgb(0x060916));
    c.ring(x,y,horizon,rgb(0xff9d56,.70f),1.4f);
    c.ring(x,y,61,rgb(0xb34d2d,.42f),1.25f);
    // Only the near side of the disk passes in front of the event horizon.
    for (int j=0;j<14;++j) {
        const float r=102+float(j)*7;
        const float h=r*.17f+noise.next()*6;
        Vec2 last=disk(r,0);
        for (int k=1;k<=46;++k) {
            const Vec2 u=unit(tau*k/92);
            const Vec2 p=disk(r*u.x,h*u.y);
            stroke(c,last,p,rgb(j<6 ? 0xffbc5a : 0xff8c36,.37f),5);
            if (j==4 || j==8) stroke(c,last,p,rgb(0xfff2ba,.94f),1.8f);
            last=p;
        }
    }
    for (int i=0;i<580;++i) {
        const float k=noise.next();
        const float r=98+k*k*206;
        const float angle=noise.next()*tau+time*2400.f/(r*std::sqrt(r));
        const Vec2 v=unit(angle);
        const Vec2 p=disk(r*v.x,r*(.14f+.095f*noise.next())*v.y);
        if (v.y<0 && length(p-center)<horizon) continue;
        const Vec2 tangent=disk(-v.y,v.x*.19f)-center;
        stroke(c,p,p+tangent*(1+noise.next()*16),
               rgb(i%3 ? 0xffbd62 : 0xfff5c5,1-.65f*k),.6f+noise.next()*1.6f);
    }
    for (float sign:{-1.f,1.f}) {
        const Vec2 p=disk(111*sign,0);
        halo(c,p,62,rgb(0xff902a,.72f));
        halo(c,p,25,rgb(0xffefb7,.67f));
    }
}

void drawGate(Canvas& c,Vec2 p,float phase,float cooldown) {
    if (cooldown>0) {
        c.ring(p.x,p.y,gate,rgb(0xffc16a,.24f),1);
        return;
    }
    halo(c,p,54,rgb(0xff992a,.28f));
    dot(c,p,19,rgb(0x251c1e,.92f));
    c.ring(p.x,p.y,18,rgb(0xff9c38,.32f),6);
    c.ring(p.x,p.y,18,gold,1.8f);
    c.ring(p.x,p.y,12,rgb(0xffce79,.51f));
    dot(c,p,3.5f,rgb(0xffdf97));
    for (int i=0;i<4;++i) {
        const Vec2 dir=unit(phase+i*tau/4);
        const Vec2 side{-dir.y,dir.x};
        stroke(c,p+dir*24-side*5,p+dir*24+side*5,gold,2.25f);
    }
}

void drawShip(Canvas& c,Vec2 p,Vec2 dir,float time,float flash) {
    const Vec2 side{-dir.y,dir.x};
    const auto point=[&](float x,float y) { return p+dir*x+side*y; };
    halo(c,p,46,rgb(0x07edff,.32f));
    const Vec2 engine=point(-17,0);
    halo(c,engine,20,rgb(0x2cffe7,.87f));
    for(int i=0;i<12;++i) {
        const float len=28+7*std::sin(time*24+i);
        stroke(c,engine,point(-len-1.9f*i,4*std::sin(float(i))),rgb(0x35eaf7,.22f),2);
    }
    stroke(c,engine,point(-28,0),white,2);
    for(float s:{-1.f,1.f}) {
        for(int j=0;j<16;++j){
            const float f=j/16.f;
            stroke(c,point(-9-10*f,s*16*f),point(23-42*f,s*16*f),
                   j<6 ? rgb(0xb8fdf7):rgb(0x29c9cd),1.8f);
        }
        stroke(c,point(-19,s*16),point(23,0),white,1.8f);
        stroke(c,point(-19,s*16),point(-7,s*3),mint,2);
        stroke(c,point(-8,s*4),point(10,0),rgb(0x0a2739),3.5f);
    }
    stroke(c,point(-11,0),point(10,0),white,2.25f);
    if (flash>0) halo(c,point(23,0),flash*372,rgb(0x8cfff9,.92f));
}
} // namespace

void OrbitScene::drawWorld(Canvas& c,float alpha,const Display& d) const {
    c.clip(field.x,field.y,field.w,field.h);
    const float time=static_cast<float>(seconds_)-(1-alpha)*lastDt_;
    sky(c,time);
    dust(c,time);
    singularity(c,time);
    const Vec2 pos=lerp(lastShip_,ship_,alpha);
    Vec2 aim=forward_;
    const bool visible=field.contains(d.pointer) && length(d.pointer-pos)>1;
    if (visible) {
        aim=(d.pointer-pos)/length(d.pointer-pos);
        const Vec2 muzzle=pos+aim*22;
        Particle predictor{muzzle,muzzle,aim*900};
        for(int i=0;i<148;++i) {
            predictor.move(timeStep,gravity_);
            const Vec2 p=predictor.pos;
            if (length(p-center)<=horizon || !field.contains(p)) break;
            if ((i%2)==1) dot(c,p,1.7f,rgb(0x70ffdb,.85f-.004f*i));
            bool scored=false;
            for (int j=0;j<3;++j)
                if (cooldown_[j]<=0 && length(p-targets[j])<=gate) scored=true;
            if (scored) break;
        }
        c.ring(d.pointer.x,d.pointer.y,10,rgb(0x70ffdb,.75f),1);
    }
    for(int i=0;i<3;++i) drawGate(c,targets[i],time*.52f+i,cooldown_[i]);
    for(const auto& probe:probes_) {
        const Vec2 p=lerp(probe.prev,probe.pos,alpha);
        stroke(c,p-probe.velocity*.038f,p,rgb(0x52fff0,.49f),2.5f);
        stroke(c,p-probe.velocity*.016f,p,white,2.5f);
        halo(c,p,22,mint);
        dot(c,p,4,white);
    }
    for (const auto& b:bursts_) {
        const float k=b.age/.56f;
        const auto tint=b.scored ? 0xffc971u : 0x64f6ffu;
        c.ring(b.pos.x,b.pos.y,16+56*k,rgb(tint,1-k),2-1.5f*k);
        halo(c,b.pos,45,rgb(tint,.6f*(1-k)));
        for (int i=0;i<18;++i) {
            const Vec2 v=unit(i*tau/18);
            const Vec2 p=b.pos+v*((36+(i%5)*13)*(1-(1-k)*(1-k)));
            stroke(c,p,p+v*(11-10*k),rgb(tint,1-k),2);
        }
        if (b.scored) label(c,L"+1",b.pos.x-33,b.pos.y-48-k*33,66,35,24,rgb(tint,1-k*k),Center,true);
    }
    drawShip(c,pos,aim,time,flash_);
    c.rect(42,111,157,36,rgb(0x111e30,.93f),8);
    c.ring(62,129,7,mint,1.5f);
    c.ellipse(62,129,12,3,mint,1.2f,-26);
    label(c,L"轨道靶场  /  01",81,110,117,36,15,white,Left,true);
    c.rect(804,111,246,36,rgb(0x111e30,.93f),8);
    c.ring(824,129,7,gold,1.6f);
    c.circle(824,129,2.5f,gold);
    label(c,L"命中  "+std::to_wstring(hits_),842,110,90,36,16,gold,Left,true);
    c.line(926,121,926,137,border);
    label(c,L"发射  "+std::to_wstring(fired_),945,110,101,36,16,white,Left,true);
    label(c,L"瞄准金色靶环，虚线预览弹道",48,739,400,38,16,rgb(0xb1c4d7));
    c.unclip();
}
} // namespace orbit
