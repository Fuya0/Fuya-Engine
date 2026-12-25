#include "scene.hpp"
#include <algorithm>
#include <array>
#include <format>

namespace temple {
namespace {
constexpr Color sun=tint(0xffdf85), cream=tint(0xffefbd);
Vec2 rotate(Vec2 p,float angle) {
    const auto d=direction(angle);
    return {p.x*d.x-p.y*d.y,p.y*d.x+p.x*d.y};
}
void segment(Canvas& c,Vec2 a,Vec2 b,Color color,float thickness=1) {
    c.line(a.x,a.y,b.x,b.y,color,thickness);
}
void centered(Canvas& c,std::wstring_view img,Vec2 p,float w,float h,float angle=0,float alpha=1) {
    c.sprite(img,p.x-w*.5f,p.y-h*.5f,w,h,angle*degrees,alpha);
}
void score(Canvas& c,std::wstring_view text,Vec2 p,float size,float opacity,unsigned hue) {
    c.text(text,p.x-150,p.y-17,300,40,size,tint(0x281405,opacity),Align::Center,true);
    c.text(text,p.x-150,p.y-20,300,40,size,tint(hue,opacity),Align::Center,true);
}

void stoneChannel(Canvas& c,const Game& g,float t,float danger) {
    const bool jade=g.levelIndex==1;
    c.path(g.path,tint(0x2e1808,.58f),46);
    c.path(g.path,tint(jade?0x747662:0x986636),43);
    c.path(g.path,tint(jade?0xc9c49c:0xecc286),39.6f);
    c.path(g.path,tint(0x463321),36);
    c.path(g.path,tint(jade?0x2f362a:0x372719),32);
    c.path(g.path,tint(0x191710,.40f),26);
    // Chip the ridges and leave joints along both sides of the path.
    for (double s=9;s<g.length;s+=13) {
        const auto p=g.pointAt(s),q=g.pointAt(s+2);
        const Vec2 d=(q-p)/std::max(.1f,length(q-p)),n{-d.y,d.x};
        const int i=static_cast<int>(s);
        for (float side:{1.f,-1.f}) {
            const float radius=18.9f*side;
            const auto a=p+n*radius;
            segment(c,a-d*5,a+d*5,tint(n.y*side>.18f ? 0xffe2ae:0x523718,.46f),2);
            if ((i%3)!=0) continue;
            segment(c,a-n*side*2,a+n*side*3+d*1.3f,tint(0x261906,.77f),1.6f);
            segment(c,a-n*side*2+d,a+n*side*3+d*2.3f,tint(0xffdb85,.58f),1);
        }
        if (i%7==0) {
            const auto ink=tint(0xb69a6b,.38f);
            segment(c,p-d*4-n*6,p+d*2,ink,2);
            segment(c,p-d*4+n*6,p+d*2,ink,2);
        }
        if (danger>0 && g.length-s<230) {
            c.circle(p.x,p.y,16,tint(0xf1430f,danger*(.19f+.065f*std::sin(t*10))));
            if (i%2) c.circle(p.x,p.y,3,tint(0xffbf34,danger*.81f));
        }
    }
    const auto start=g.path.front();
    c.circle(start.x,start.y,18,tint(0x1b130c));
    c.ring(start.x,start.y,18,tint(0x856639),3);
}

void aimArrow(Canvas& c,Vec2 p,Vec2 u,Color col) {
    const Vec2 n{-u.y,u.x};
    std::array<Vec2,3> tri{p+u*82,p+u*66+n*7,p+u*66-n*7};
    c.fillPath(tri,tint(0x472e0c));
    tri={p+u*79,p+u*68+n*5,p+u*68-n*5};
    c.fillPath(tri,sun);
    tri={p+u*76,p+u*70+n*3,p+u*70-n*3};
    c.fillPath(tri,col);
}
} // namespace

void Temple::jewel(Canvas& c,Vec2 p,int color,float r,Power power,float roll) const {
    const float a=r*56/47;
    const float row=power==Power::None ? 0.f : (power==Power::Freeze ? 1.f:2.f);
    c.sprite(asset(L"stones.png"),p.x-a,p.y-a,a*2,a*2,roll,1,{112.f*color,112*row,112,112});
}

void Temple::drawBoard(Canvas& c,const Game& g,Vec2 pointer,float alpha) {
    const bool editing=preview_.has_value();
    const auto frame=static_cast<float>(time_);
    const wchar_t* floors[]={L"temple-court.png", L"temple-river.png", L"temple-sun.png"};
    c.clip(0,0,1000,660);
    c.sprite(asset(floors[g.levelIndex]),0,-3.33f,1000,666.67f);
    const auto danger=g.balls.empty()?0.f:std::clamp(float((285-g.length+g.balls.back().s)/231),0.f,1.f);
    stoneChannel(c,g,frame,danger);
    const auto end=g.pointAt(g.length),prior=g.pointAt(g.length-12);
    const float skullAngle=std::clamp((end.x-prior.x)/13*.66f,-.61f,.61f);
    const auto skull=end+rotate({0,-29.58f},skullAngle);
    c.glow(skull.x+4,skull.y+6,62,tint(0x130b04,.86f));
    centered(c,asset(L"skull.png"),skull,83,98.6f,skullAngle);
    if(danger>0) {
        for(float x:{-21.f,21.f}) {
            Vec2 eye=end+rotate({x,-38},skullAngle);
            c.glow(eye.x,eye.y,16,tint(0xff3a02,danger));
            c.circle(eye.x,eye.y,3.6f,tint(0xffd45e,danger));
        }
    }

    for(size_t i=0;i<g.balls.size();++i) {
        const auto& ball=g.balls[i];
        Vec2 p=g.positionOf(ball);
        if (!editing && dialog_==Dialog::None) {
            // IDs remain stable when a shot inserts a bead before this one.
            const auto old=std::find_if(previousBalls_.begin(),previousBalls_.end(),
                                        [&](const auto& v){return v.first==ball.id;});
            if (old!=previousBalls_.end()) p=lerp(old->second,p,alpha);
        }
        const auto phase=static_cast<float>(ball.s)*.046f;
        const float r=std::min(16.5f,9.f+float(std::max(ball.s,0.0))*.7f);
        if (ball.pulling && i>0 && g.balls[i-1].color==ball.color) {
            const Vec2 q=g.positionOf(g.balls[i-1]);
            segment(c,p,q,tint(colors[ball.color],.29f),6);
            segment(c,p,q,tint(0xffebac,.7f),1.4f);
            centered(c,asset(L"pull.png"),p,53,53,frame*3.6f);
        }
        jewel(c,p,ball.color,r,ball.power,7.5f*std::sin(phase));
        if(g.freezeTime>0) centered(c,asset(L"ice.png"),p,50,50);
        if(std::cos(phase)>.55f) {
            const Vec2 q=p+Vec2{-9,-8};
            const float glint=4*(std::cos(phase)-.55f)*2;
            c.line(q.x-glint,q.y,q.x+glint,q.y,cream,1.2f);
            c.line(q.x,q.y-glint,q.x,q.y+glint,cream,1.2f);
        }
    }

    const auto launcher=g.launcher;
    const auto dir=direction(aim_);
    const bool aiming=!editing && dialog_==Dialog::None && field.hit(pointer)
                 && length(pointer-offset-launcher)>52;
    if (aiming) {
        const auto hit=g.predictShot(aim_);
        const float dist=hit ? length(Vec2{hit->x,hit->y}-launcher) : 960;
        for (float s=93;s<dist-6;s+=14) {
            const Vec2 a=launcher+dir*s,b=a+dir*4;
            segment(c,a,b,tint(0x422600,.66f),4.6f);
            segment(c,a,b,tint(0xfff1a8,.94f),2.15f);
        }
        if (hit) {
            const auto p=g.positionOf(hit->ball);
            c.ring(p.x,p.y,19.5f,tint(0x200f09,.84f),4);
            c.ring(p.x,p.y,19.5f,sun,2.2f);
            c.glow(hit->x,hit->y,17,tint(colors[g.current],.72f));
        }
    }

    centered(c,asset(L"base"+std::to_wstring(g.levelIndex)+L".png"),launcher,160,160);
    const float recoil=editing?0:kick_;
    const auto body=launcher-recoilDir_*(recoil*recoil*9-2.5f*std::sin(pi*(1-recoil)));
    c.circle(body.x+2,body.y+6,52,tint(0x140e06,.40f));
    centered(c,asset(L"frog.png"),body-dir*9.1f,122,114.14f,aim_+pi*.5f);
    const Vec2 socket=body-dir*31;
    c.circle(socket.x,socket.y,11.3f,tint(0x634218));
    c.ring(socket.x,socket.y,10.7f,sun,1.5f);
    jewel(c,socket,g.next,9.9f);
    jewel(c,body+dir*(47-4*recoil),g.current,15.4f*(1-.34f*recoil));
    if (!editing) aimArrow(c,launcher,dir,tint(colors[g.current]));
    if (flare_>0 && !editing) c.glow(lastMuzzle_.x,lastMuzzle_.y,45*flare_,tint(0xffe598,flare_));

    for(const auto& s:g.shots) {
        const Vec2 p{s.x,s.y},u{s.ux,s.uy};
        const float reach=std::min(82.f,float(s.distance));
        for(int i=0;i<9;++i) {
            const float k=i/9.f;
            segment(c,p-u*reach*k,p-u*reach*(k+.12f),tint(colors[s.color],.7f*(1-k)),17*(1-k));
        }
        c.glow(p.x,p.y,25,tint(colors[s.color],.83f));
        jewel(c,p,s.color,16.5f);
    }
    if (editing) handles(c);
    else {
        sparks_.draw(c,alpha);
        for(const auto& pop:pops_) {
            const float opacity=std::min(1.f,3*(1-pop.age));
            const Vec2 p{std::clamp(pop.p.x,94.f,906.f),std::max(26.f,pop.p.y-36-pop.age*65)};
            const auto text=pop.combo>1?std::format(L"{} 连锁   +{}",pop.combo,pop.points):
                            std::format(L"+{}",pop.points);
            const float w=pop.combo>1?180.f:98.f;
            c.rect(p.x-w/2,p.y-20,w,40,tint(0x281804,.87f*opacity),10);
            c.outline(p.x-w/2,p.y-20,w,40,tint(0xffce65,.83f*opacity),1.3f,10);
            score(c,text,p,22,opacity,0xffe169);
            if(pop.bonus) score(c,L"穿隙奖励",p+Vec2{0,32},17,opacity,0x99ffde);
        }
    }
    c.unclip();
}

void Temple::handles(Canvas& c) {
    const auto& v=editor_.value();
    c.rect(0,0,1000,660,tint(0x081c1b,.35f));
    Vec2 a=v.start;
    auto handle=[&](Vec2 p,bool anchor){
        const float r=anchor?8.5f:6.f;
        c.circle(p.x,p.y,r+2,tint(0x15241b));
        c.circle(p.x,p.y,r,anchor?sun:tint(0x72ffe2));
        c.circle(p.x,p.y,r*.43f,tint(0x153126));
    };
    for (const auto& piece:v.turns) {
        segment(c,a,piece[0],tint(0x071511),3.6f);
        segment(c,piece[1],piece[2],tint(0x071511),3.6f);
        segment(c,a,piece[0],tint(0x66f7cc),1.7f);
        segment(c,piece[1],piece[2],tint(0x66f7cc),1.7f);
        handle(piece[0],false);handle(piece[1],false);handle(a,true);
        a=piece[2];
    }
    handle(a,true);
    c.ring(v.marker.x,v.marker.y,62,tint(0x7dffda),2.5f);
    handle(v.marker,true);
}

void Temple::draw(Canvas& c,float alpha,const Controls&,const Display& d) {
    const auto& v=d.view;
    if (!preview_ && field.hit(d.pointer) && dialog_==Dialog::None &&
        length(lastPointer_-d.pointer)>.01f) {
        const Vec2 u=d.pointer-offset-game_.launcher;
        if (length(u)>2) aim_=std::atan2(u.y,u.x);
    }
    lastPointer_=d.pointer;
    c.sprite(asset(L"shrine.png"),-69,0,1458,820);
    c.rect(0,0,width,height,tint(0x01160e,.34f));
    c.rect(152,46,1016,770,tint(0x170d05,.95f),12);
    c.outline(155,48,1010,765,tint(0x966031),2,10);
    c.outline(157,50,1006,761,sun,1.6f,8);
    const Vec2 top=v.toPixel(offset);
    c.transform(v.scale,top.x,top.y);
    drawBoard(c,preview_ ? *preview_ : game_,d.pointer,alpha);
    c.transform(v.scale,v.dx,v.dy);
    frame(c,d);
    if(dialog_!=Dialog::None) modal(c,d.pointer);
}
} // namespace temple
