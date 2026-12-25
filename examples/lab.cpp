#include "lab.hpp"
#include "paint.hpp"

namespace lab {
using namespace paint;
namespace {
constexpr Box pauseButton{1000,20,100,40},stepButton{1110,20,100,40},resetButton{1220,20,100,40};
constexpr Box fullscreen{1360,20,56,40};
constexpr Box tabs[2]={{374,20,115,40},{499,20,115,40}};
void button(Canvas& c,Box b,const Display& d,std::wstring_view name,bool primary=false) {
    const bool hover=b.contains(d.pointer);
    const auto ink=primary ? rgb(0x062b25) : white;
    c.rect(b.x,b.y,b.w,b.h,primary ? (hover ? rgb(0x93ffe1) : mint)
                                  : (hover ? rgb(0x2b4051) : rgb(0x1c2939)),8);
    if (!primary) c.outline(b.x,b.y,b.w,b.h,rgb(hover ? 0x517587 : 0x314052),1,8);
    label(c,name,b.x+22,b.y-1,b.w-22,b.h,16,ink,Center,true);
}

void toolbar(Canvas& c,const Controls& ctrl,const Display& d,bool second) {
    c.rect(0,0,1440,80,rgb(0x101924));
    c.line(0,80,1440,80,border);
    // Fuya mark
    c.line(32,58,44,24,mint,8);
    c.line(40,27,70,27,mint,8);
    c.line(45,41,62,41,rgb(0x4fa9ff),7);
    label(c,L"Fuya Engine",83,12,187,54,28,white,Left,true);
    c.rect(260,26,66,28,rgb(0x1c3040),6);
    label(c,L"v0.2.0",260,25,66,28,14,rgb(0x9ad3ee),Center,true);
    c.line(350,23,350,57,border);
    for (int i=0;i<2;++i) {
        const Box b=tabs[i];
        const bool active=second==(i!=0);
        if (active || b.contains(d.pointer))
            c.rect(b.x,b.y,b.w,b.h,active ? rgb(0x193736) : rgb(0x1b293a),8);
        label(c,i==0 ? L"引力靶场" : L"高速碰撞",b.x,b.y-1,b.w,b.h,17,active ? mint : muted,Center,true);
    }
    const auto status=ctrl.paused ? gold : mint;
    c.circle(891,40,4.5f,status);
    label(c,ctrl.paused ? L"已暂停" : L"运行中",906,19,85,40,16,status,Left,true);
    button(c,pauseButton,d,ctrl.paused ? L"继续" : L"暂停",true);
    button(c,stepButton,d,L"单步");
    button(c,resetButton,d,L"重置");
    button(c,fullscreen,d,L"");
    const auto dark=rgb(0x062b25);
    for(int j=0;j<2;++j) {
        const float x=1024+j*110.f;
        if (j==0 && !ctrl.paused) {
            c.rect(x-5,33,4,14,dark,1); c.rect(x+2,33,4,14,dark,1);
        } else {
            for(int k=-6;k<=6;++k)
                c.line(x-5,40.f+k,x+6.f-std::abs(k)*1.6f,40.f+k,j==0 ? dark : white,1.4f);
            if (j==1) c.rect(x+7,33,2,14,white);
        }
    }
    c.ring(1245,40,7,white,1.8f);
    c.rect(1236,37,4,6,resetButton.contains(d.pointer) ? rgb(0x2b4051) : rgb(0x1c2939));
    c.line(1237,37,1243,37,white,2);
    c.line(1238,37,1238,31,white,2);
    c.line(1340,23,1340,57,border);
    for(float i:{-1.f,1.f}) for (float j:{-1.f,1.f}) {
        const float x=1388+(d.fullscreen ? 3 : 9)*i;
        const float y=40+(d.fullscreen ? 3 : 9)*j;
        const float v=d.fullscreen ? 6.f : -6.f;
        c.line(x,y,x+v*i,y,white,2);
        c.line(x,y,x,y+v*j,white,2);
    }
}

} // namespace

bool Laboratory::ui(Pointer e,Vec2 pos,Controls& ctrl) {
    if (e==Pointer::Down && pos.y<80) {
        const auto p=pos;
        if (pauseButton.contains(p)) ctrl.togglePause();
        if (stepButton.contains(p)) {ctrl.paused=true; ctrl.singleStep=true;}
        if (resetButton.contains(p)) ctrl.restart=true;
        if (fullscreen.contains(p)) ctrl.toggleFullscreen=true;
        for(int i=0;i<2;++i) {
            if (tabs[i].contains(p) && i!=current_) {
                current_=i;
                ctrl.restart=true;
                ctrl.speed=1;
                ctrl.interpolate=true;
                ctrl.paused=false;
            }
        }
        return true;
    }
    return active().ui(e,pos,ctrl);
}

void Laboratory::draw(Canvas& c,float alpha,const Controls& ctrl,const Display& d) {
    active().draw(c,alpha,ctrl,d);
    toolbar(c,ctrl,d,current_!=0);
}
} // namespace lab
