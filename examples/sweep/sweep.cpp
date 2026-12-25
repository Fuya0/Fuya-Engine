#include "sweep.hpp"
#include "paint.hpp"
#include <algorithm>
#include <format>

namespace sweep {
using namespace lab::paint;
namespace {
constexpr float start=120,finish=990,radius=24,interval=.1f;
constexpr float speeds[]={36,96,144};
constexpr Box restart{1113,799,280,50};
constexpr Box lanes{24,180,1044,615};
constexpr Box choice(int i) {return {1113.f+i*95,279,89,48};}
constexpr Box track{1113,412,280,36};

void lane(Canvas& c,float y,float target,float pitch,float head,float contact,bool sweep) {
    const bool hit=contact>=0 && head>=contact;
    const bool missed=!hit && head>target+radius;
    const Color ink=sweep ? mint : rgb(0x86baff);
    const Color mark=hit ? mint : (missed ? rgb(0xff8c71):gold);
    c.rect(24,y-146,1044,286,panel,14);
    c.outline(24,y-146,1044,286,border,1,14);
    c.rect(48,y-123,37,32,rgb(sweep ? 0x16423f : 0x1d3857),7);
    label(c,sweep ? L"B":L"A",48,y-124,37,32,17,ink,Center,true);
    label(c,sweep ? L"连续检测" : L"离散检测",101,y-129,143,43,21,white,Left,true);
    label(c,sweep ? L"检查两次采样之间的整条线段" : L"只检查每一步结束时的位置",230,y-129,480,43,16,muted);
    label(c,hit ? L"已命中" : (missed ? L"已穿过" : L"飞行中"),890,y-129,146,43,18,mark,Right,true);
    c.rect(48,y-72,996,151,rgb(0x0b1422),9);
    for(int i=0;i<24;++i) {
        const float x=84+40.f*i;
        c.line(x,y-66,x,y+73,rgb(0x172538));
    }
    for(int i=-2;i<=2;++i) c.line(51,y+24*i,1041,y+24*i,rgb(0x172538));
    c.line(start,y,finish,y,rgb(0x344961),2);
    c.rect(target-radius,y-66,2*radius,139,rgb(0xf7ab52,.10f),3);
    c.line(target,y-67,target,y+73,rgb(0xefb564,.47f));
    c.glow(target,y,55,rgb(hit ? 0x39ffd0:0xff952f,.35f));
    c.ring(target,y,18,hit ? mint : gold,2.5f);
    c.ring(target,y,11,hit ? mint : gold,1);
    c.circle(target,y,3.5f,hit ? mint : gold);
    const float x=std::min(finish,hit ? contact : head);
    if (sweep) {
        c.line(start,y,x,y,rgb(0x60fbd6,.15f),12);
        c.line(start,y,x,y,mint,2.3f);
    }
    for(float p=start;p<=finish;p+=pitch) {
        c.ring(p,y,5,p<=x ? ink : rgb(0x57718e),1.5f);
        if(p<=x) c.circle(p,y,3,ink);
    }
    c.glow(x,y,32,ink);
    c.line(x-21,y,x,y,ink,4);
    c.circle(x,y,6,white);
    if (hit) c.ring(target,y,31,mint,1.5f);
    label(c,L"起点",98,y+87,52,34,15,muted);
    label(c,L"终点",958,y+87,53,34,15,muted,Right);
    label(c,std::format(L"靶心  {:.0f}",target),target-80,y+87,160,34,15,gold,Center);
}
} // namespace

void SweepScene::reset() {
    distance_=96;
    target_=648;
    replay();
}

void SweepScene::replay() {
    sampled_=swept_=-1;
    previous_=time_=0;
    step_=0;
}

void SweepScene::update(float dt,Input& input) {
    for(const auto& e:input.consume()) {
        if (e.down && e.key==Key::Primary && lanes.contains(e.pos)) {
            target_=std::clamp(std::round(e.pos.x),240.f,870.f);
            replay();
        }
    }
    previous_=time_;
    time_+=dt;
    // Predict contact for the segment being animated. Results are revealed as
    // the probe reaches each position, independently of render cadence.
    while(step_*interval<=time_ && start+step_*distance_<finish) {
        const float from=start+step_*distance_;
        const float to=std::min(finish,from+distance_);
        if (!sampledHit() && std::abs(to-target_)<=radius) sampled_=to;
        if (!sweptHit()) {
            auto t=sweepCircle({from,0},{to,0},{target_,0},radius);
            if (t) swept_=std::lerp(from,to,*t);
        }
        ++step_;
    }
    if (time_>(finish-start)*interval/distance_+1.55f) replay();
}

bool SweepScene::ui(Pointer e,Vec2 p,Controls& ctrl) {
    if (lanes.contains(p) && e==Pointer::Down) return false;
    if (e==Pointer::Down) {
        for(int i=0;i<3;++i) if(choice(i).contains(p)) {
            distance_=speeds[i];
            replay();
        }
        if (restart.contains(p)) {replay();ctrl.paused=false;}
    }
    if (e==Pointer::Down) dragging_=track.contains(p);
    if (e==Pointer::Up) dragging_=false;
    if (dragging_) {
        target_=std::round(240+630*std::clamp((p.x-track.x)/track.w,0.f,1.f));
        replay();
    }
    return true;
}

void SweepScene::draw(Canvas& c,float alpha,const Controls& ctrl,const Display& d) {
    c.rect(0,0,1440,900,rgb(0x0b111b));
    label(c,L"高速穿透实验",29,95,231,66,29,white,Left,true);
    label(c,L"相同的初始位置、速度和目标，比较两种检测方法。",247,99,730,60,17,muted);
    const float head=start+std::lerp(previous_,time_,alpha)*distance_/interval;
    lane(c,331,target_,distance_,head,sampled_,false);
    lane(c,640,target_,distance_,head,swept_,true);
    label(c,L"单击轨道移动目标     /     空格暂停     /     句号键单步",32,803,771,65,17,muted);
    label(c,ctrl.paused ? L"已暂停" : L"1/12 速回放",822,803,233,65,17,mint,Right,true);
    c.rect(1090,94,326,782,panel,14);
    c.outline(1090,94,326,782,border,1,14);
    label(c,L"实验参数",1113,111,241,42,20,white,Left,true);
    c.line(1113,165,1393,165,border);
    label(c,L"每步移动距离",1113,181,244,34,16,muted);
    label(c,std::format(L"{:.0f} px",distance_),1113,213,275,50,31,mint,Left,true);
    for(int i=0;i<3;++i) {
        const auto b=choice(i);
        const bool on=distance_==speeds[i];
        c.rect(b.x,b.y,b.w,b.h,rgb(on ? 0x1a4445 : b.contains(d.pointer) ? 0x28394e : 0x0b131f),7);
        label(c,std::format(L"{:.0f}",speeds[i]),b.x,b.y,b.w,b.h,18,on ? mint : muted,Center,true);
    }
    label(c,L"靶心位置",1113,361,160,39,16);
    label(c,std::format(L"{:.0f} px",target_),1273,361,120,39,16,gold,Right,true);
    const float tx=track.w*(target_-240)/630;
    c.rect(track.x,428,track.w,5,rgb(0x304359),2);
    c.rect(track.x,428,tx,5,gold,2);
    c.circle(track.x+tx,430,8,gold);
    c.line(1113,472,1393,472,border);
    const float offset=std::abs(std::remainder(target_-start,distance_));
    label(c,L"最近采样点与靶心的距离",1113,496,284,35,16,muted);
    label(c,std::format(L"{:.0f} px",offset),1113,532,275,50,31,white,Left,true);
    label(c,L"探针半径 6 px  +  靶半径 18 px",1113,597,288,38,16,muted);
    label(c,L"命中距离上限为 24 px",1113,632,288,38,16,white);
    const bool pass=offset<=radius;
    label(c,pass ? L"采样点在命中范围内" : L"采样点跨过了命中范围",1113,708,282,43,18,pass ? mint : gold,Left,true);
    c.rect(restart.x,restart.y,restart.w,restart.h,restart.contains(d.pointer) ? rgb(0x93ffe1) : mint,8);
    label(c,L"重新发射",restart.x,restart.y,restart.w,restart.h,17,rgb(0x062b25),Center,true);
}
} // namespace sweep
