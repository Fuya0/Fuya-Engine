#include "orbit.hpp"
#include "paint.hpp"
#include <algorithm>
#include <format>

namespace orbit {
using namespace lab::paint;
namespace {
constexpr Box slider{1107,505,292,33};
constexpr Box toggle{1113,736,280,45},stall{1113,805,280,46};
constexpr Box segment(int index,int row) {
    return {1116+92.f*index,590+96.f*row,90,35};
}
constexpr int caps[]={0,30,60};
constexpr float speeds[]={.5f,1.f,2.f};

void readout(Canvas& c,const Display& d) {
    c.rect(1090,94,326,306,panel,14);
    c.outline(1090,94,326,306,border,1,14);
    for(int i=0;i<3;++i) c.rect(1114.f+i*6,129.f-5*i,3.5f,7.f+5*i,mint,1);
    label(c,L"运行监测",1143,105,128,42,19,white,Left,true);
    label(c,L"120 Hz 逻辑",1270,107,123,40,15,muted,Right);
    c.line(1113,157,1393,157,border);
    label(c,L"渲染帧率",1113,172,132,26,15,muted);
    label(c,L"平均帧时",1264,172,130,26,15,muted);
    label(c,d.fps ? std::to_wstring(d.fps) : L"–",1112,195,99,46,34,mint,Left,true);
    label(c,L"FPS",1201,208,48,32,15,mint);
    label(c,d.frameMs>0 ? std::format(L"{:.1f}",d.frameMs) : L"–",1263,195,122,46,34,white,Left,true);
    label(c,L"ms",1358,208,35,32,15,muted,Right);
    c.rect(1113,251,280,74,rgb(0x0d1521),6);
    for(int i=1;i<4;++i) c.line(1113,251+18.5f*i,1393,251+18.5f*i,rgb(0x1e3043));
    Vec2 last{};
    for(int i=0;i<int(d.history.size());++i) {
        const Vec2 p{1117+272.f*i/99,321-std::min(65.f,d.history[i]*1.87f)};
        if (i>0) {
            stroke(c,Vec2{p.x,321},p,rgb(0x38e8c6,.12f),2.95f);
            stroke(c,last,p,mint,1.7f);
        }
        last=p;
    }
    dot(c,last,3,mint);
    label(c,L"累计跳过的模拟时间",1113,341,180,38,15,muted);
    label(c,std::format(L"{:.0f} ms",d.lostSeconds*1000),1291,341,102,38,17,
          d.lostSeconds>.0001 ? gold : white,Right,true);
}

void hints(Canvas& c,const Display& d) {
    struct Hint {float x,w;const wchar_t* key;const wchar_t* name;};
    for(auto h:{Hint{48,76,L"WASD",L"移动"},Hint{215,51,L"左键",L"发射探针"},
                Hint{392,55,L"空格",L"暂停 / 继续"},Hint{586,35,L"R",L"重置"},Hint{709,51,L"F11",L"全屏"}}) {
        c.rect(h.x,819,h.w,30,rgb(0x202e3f),6);
        c.outline(h.x,819,h.w,30,rgb(0x354659),1,6);
        label(c,h.key,h.x,818,h.w,30,14,white,Center,true);
        label(c,h.name,h.x+h.w+10,815,115,37,16,muted);
    }
    label(c,d.software ? L"D3D11  ·  WARP" : L"D3D11  ·  GPU",849,813,193,40,15,muted,Right,true);
}
} // namespace

void OrbitScene::drawPanel(Canvas& c,const Controls& ctrl,const Display& d) const {
    readout(c,d);
    hints(c,d);
    c.rect(1090,418,326,458,panel,14);
    c.outline(1090,418,326,458,border,1,14);
    for (int i=0;i<2;++i) {
        c.line(1113,445+9.f*i,1132,445+9.f*i,mint,1.5f);
        c.circle(1118+9.f*i,445+9.f*i,3,mint);
    }
    label(c,L"实验参数",1143,428,230,42,19,white,Left,true);
    c.line(1113,477,1393,477,border);
    label(c,L"引力强度",1113,483,180,34,16);
    label(c,std::format(L"{:.2f} ×",gravity_),1284,483,109,34,16,mint,Right,true);
    const float progress=gravity_/3.f;
    const float x=1115+276*progress;
    c.rect(1115,520,276,5,rgb(0x304359),2);
    c.rect(1115,520,276*progress,5,mint,2);
    if (dragging_ || slider.contains(d.pointer)) c.circle(x,522.5f,14,rgb(0x62eed0,.2f));
    c.circle(x,522.5f,8,mint);
    c.circle(x,522.5f,4,white);
    const wchar_t* names[2][3]={{L"同步",L"30 FPS",L"60 FPS"},{L"0.5 ×",L"1 ×",L"2 ×"}};
    for(int row=0;row<2;++row) {
        label(c,row ? L"模拟速度" : L"渲染帧率上限",1113,546+96.f*row,235,33,16);
        c.rect(1113,587+row*96.f,280,41,rgb(0x0b131f),8);
        for(int i=0;i<3;++i) {
            const Box b=segment(i,row);
            const bool selected=row==0 ? ctrl.frameLimit==caps[i] : ctrl.speed==speeds[i];
            if (selected || b.contains(d.pointer)) {
                c.rect(b.x,b.y,b.w,b.h,rgb(selected ? 0x1a4445 : 0x213449),6);
                if (selected) c.outline(b.x,b.y,b.w,b.h,rgb(0x307065),1,6);
            }
            label(c,names[row][i],b.x,b.y-1,b.w,b.h,16,selected ? mint : muted,Center,true);
        }
    }
    label(c,L"运动插值",1113,737,196,42,16);
    c.rect(1349,746,44,24,ctrl.interpolate ? mint : rgb(0x38495d),12);
    c.circle(ctrl.interpolate ? 1381.f : 1361.f,758,toggle.contains(d.pointer) ? 10.f : 8.5f,
             ctrl.interpolate ? rgb(0x103837) : white);
    c.line(1113,788,1393,788,border);
    c.rect(stall.x,stall.y,stall.w,stall.h,stall.contains(d.pointer) ? rgb(0x3a332d) : rgb(0x24272b),8);
    c.outline(stall.x,stall.y,stall.w,stall.h,rgb(0x5c4b36),1,8);
    label(c,L"模拟卡顿   +500 ms",stall.x,stall.y-1,stall.w,stall.h,16,gold,Center,true);
}

bool OrbitScene::ui(Pointer event,Vec2 p,Controls& ctrl) {
    if (event==Pointer::Up) { dragging_=false; return false; }
    if (event==Pointer::Down) dragging_=slider.contains(p);
    if (dragging_) {
        gravity_=std::round(std::clamp((p.x-1115)/276,0.f,1.f)*60.f)/20.f;
        return true;
    }
    if (event!=Pointer::Down || field.contains(p)) return false;
    if (toggle.contains(p)) ctrl.interpolate=!ctrl.interpolate;
    if (stall.contains(p)) {ctrl.paused=false; ctrl.hitch=true;}
    for(int i=0;i<3;++i) {
        if (segment(i,0).contains(p)) ctrl.frameLimit=caps[i];
        if (segment(i,1).contains(p)) ctrl.speed=speeds[i];
    }
    return true;
}

void OrbitScene::draw(Canvas& c,float alpha,const Controls& ctrl,const Display& d) {
    c.rect(0,0,1440,900,rgb(0x0b111b));
    c.rect(24,94,1044,782,panel,12);
    drawWorld(c,alpha,d);
    if (ctrl.paused) {
        c.rect(446,161,216,44,rgb(0x182738,.96f),8);
        label(c,L"暂停中   ·   空格继续",446,160,216,44,16,gold,Center,true);
    }
    c.line(24,792,1068,792,border);
    c.outline(24,94,1044,782,border,1,12);
    drawPanel(c,ctrl,d);
}
} // namespace orbit
