#include "editor.hpp"
#include <algorithm>
#include <format>
#include <cmath>

namespace studio {
namespace {
using enum Align;
constexpr Color rgb(unsigned x,float alpha=1) {
    return {float((x>>16)&255)/255,float((x>>8)&255)/255,float(x&255)/255,alpha};
}
constexpr Color bg=rgb(0x0a111b),panel=rgb(0x131d29),border=rgb(0x283749),ink=rgb(0xe5eef9),
                muted=rgb(0x99adc3),mint=rgb(0x5eebc5),dark=rgb(0x082820),blue=rgb(0x78b7ff);
std::wstring cut(std::wstring s,size_t len) {
    if(s.size()>len) {s.resize(len-1);s+=L"…";}return s;
}
std::wstring real(float n) {
    return std::abs(n-std::round(n))<.01f?std::format(L"{:.0f}",n):std::format(L"{:.1f}",n);
}
void icon(Canvas& c,Shape shape,float x,float y,Color k) {
    const auto fill=[&](std::initializer_list<Vec2> points){c.fillPath(std::span(points.begin(),points.size()),k);};
    switch(shape){
    case Shape::Ship:fill({{x,y-9},{x+8,y+8},{x,y+4},{x-8,y+8}});break;
    case Shape::Gem:fill({{x-5,y-7},{x+5,y-7},{x+9,y-2},{x,y+8},{x-9,y-2}});break;
    case Shape::Spikes:case Shape::Star:{
        std::array<Vec2,16> star{};
        int n=shape==Shape::Star?10:16;
        for(int i=0;i<n;++i) {
            const float t=i*6.2831853f/n;
            const float r=i%2?4.5f:9.5f;
            star[i]={x+r*std::sin(t),y-r*std::cos(t)};
        }
        c.fillPath(std::span(star.data(),size_t(n)),k);break;
    }
    case Shape::Label:c.text(L"T",x-9,y-11,18,22,17,k,Center,true);break;
    case Shape::Ball:c.circle(x,y,7,k);break;
    case Shape::Sprite:c.outline(x-8,y-7,16,14,k,1.6f,2);fill({{x-6,y+4},{x,y-2},{x+6,y+4}});break;
    default:c.rect(x-7,y-7,14,14,k,2);break;
    }
}
}
void App::text(std::wstring_view name,Box b,float font,Color col,Align a,bool bold) {
    if(name.empty())return;
    c.clip(b.x,b.y,b.w,b.h);
    c.text(name,b.x,b.y,b.w,b.h,font,col,a,bold);
    c.unclip();
}
void App::button(Box b,std::wstring_view label,Op action,int n,bool strong,bool active,float size) {
    const bool hover=b.hit(mouse);
    auto fill=strong?(hover?rgb(0x92ffe2):mint):active?rgb(0x164339):hover?rgb(0x31455d):rgb(0x1d2b3c);
    c.rect(b.x,b.y,b.w,b.h,fill,6);
    if(!strong)c.outline(b.x,b.y,b.w,b.h,active?rgb(0x286456):hover?rgb(0x51708c):rgb(0x304054),1,6);
    text(label,b,size,strong?dark:active?mint:ink,Center,strong||active);
    zone(b,action,n);
}
void App::header() {
    c.rect(0,0,W,66,rgb(0x101a26));
    c.line(0,66,W,66,border);
    c.line(21,49,32,16,mint,7);
    c.line(29,19,55,19,mint,7);c.line(33,32,49,32,blue,6);
    text(L"Fuya Engine",{66,0,166,64},23,ink,Left,true);
    c.line(229,13,229,51,border);
    text(cut(wide(s.project.title),13)+(s.dirty?L" *":L""),{250,0,209,64},18,ink,Left,true);
    zone({246,9,209,46},Op::Edit,Title);
    button({466,15,64,35},L"新建",Op::New);
    button({539,15,64,35},L"打开",Op::Open);
    button({612,15,64,35},L"保存",Op::Save);
    button({716,13,120,39},s.running?L"   停止  F5":L"   试玩  F5",Op::Play,0,false,true,16);
    if(s.running)c.rect(732,27,11,11,mint,2);
    else {std::array<Vec2,3> t{{{733,25},{733,40},{746,32.5f}}};c.fillPath(t,mint);}
    if(s.running) button({845,15,68,35},s.paused?L"继续":L"暂停",Op::Pause);
    else {
        button({845,15,60,35},L"撤销",Op::Undo);
        button({913,15,60,35},L"重做",Op::Redo);
    }
    button({1028,15,79,35},L"新示例",Op::Example);
    button({1116,15,99,35},L"项目目录",Op::Folder);
    button({1224,15,87,35},L"帮助  F1",Op::Help);
    button({1330,12,172,41},L"导出 EXE    Ctrl+B",Op::Export,0,true,false,16);
}
void App::hierarchy() {
    c.rect(0,67,239,838,panel);
    c.line(239,66,239,905,border);
    auto& p=s.project;
    text(L"场景对象",{18,79,110,35},18,ink,Left,true);
    text(std::to_wstring(p.entities.size()),{120,80,41,35},15,muted);
    button({163,81,28,30},L"↑",Op::Prev,1);
    button({196,81,28,30},L"↓",Op::Next,1);
    layerScroll=std::clamp(layerScroll,0,std::max(0,int(p.entities.size())-11));
    for(int i=layerScroll;i<int(p.entities.size()) && i<layerScroll+11;++i) {
        const Entity& e=p.entities[i];
        float y=123+34.f*(i-layerScroll);
        Box row{10,y,219,32};
        bool selected=e.id==s.selection;
        if(selected||row.hit(mouse)) c.rect(10,y,219,32,selected?rgb(0x1a413f):border,5);
        if(selected)c.rect(10,y+4,3,24,mint,1.5f);
        icon(c,e.shape,30,y+16,rgb(e.color,e.visible?1.f:.38f));
        text(wide(e.name),{50,y,134,32},15,!e.visible?muted:(selected?mint:ink),Left,selected);
        zone(row,Op::Select,e.id);
        Box eye{189,y,37,32};
        c.ellipse(207,y+16,8,5,eye.hit(mouse)?mint:muted,1.3f);
        if(e.visible)c.circle(207,y+16,2.6f,muted);
        else c.line(198,y+23,216,y+9,muted,2);
        zone(eye,Op::Visible,e.id);
    }
    if(p.entities.empty()) {
        text(L"空场景",{12,196,213,43},18,ink,Center,true);
        text(L"点击上方图形添加对象",{8,240,219,28},14,muted,Center);
    }
    button({14,510,47,32},L"上移",Op::Up,0,false,false,14);
    button({67,510,47,32},L"下移",Op::Down,0,false,false,14);
    button({120,510,48,32},L"复制",Op::Duplicate,0,false,false,14);
    button({174,510,50,32},L"删除",Op::Delete,0,false,false,14);
    c.line(0,561,239,561,border);
    text(L"游戏设置",{18,578,177,36},18,ink,Left,true);
    text(std::format(L"{} × {}",p.width,p.height),{113,578,108,36},13,muted,Right);
    const auto row=[&](float y,std::wstring_view t,std::wstring value,int field) {
        text(t,{18,y,97,34},15,muted);
        button({117,y,106,34},value,Op::Edit,field);
    };
    row(629,L"目标分数",std::to_wstring(p.goal),Goal);
    row(676,L"初始生命",std::to_wstring(p.lives),Lives);
    row(723,L"背景颜色",std::format(L"#{:06X}",p.background),Back);
    const auto opt=[&](float y,std::wstring_view t,bool on,int field) {
        text(t,{18,y,148,36},15,ink);
        c.rect(180,y+7,41,22,on?mint:rgb(0x405064),11);
        c.circle(on?210.f:191.f,y+18,7.5f,on?dark:ink);
        zone({14,y,208,36},Op::Toggle,field);
    };
    opt(778,L"动态星空",p.stars,Stars);
    opt(823,L"分数与生命显示",p.hud,Hud);
    text(L"分数或生命设为 0 可关闭限制",{17,865,211,30},13,muted);
}

void App::viewport() {
    c.rect(240,67,960,55,rgb(0x111b28));
    text(s.running?L"运行预览":L"添加对象",{256,74,93,39},16,ink,Left,true);
    if(s.running) {
        text(s.paused?L"已暂停  ·  P 继续":L"方向键移动   /   P 暂停   /   R 重新开始   /   Esc 退出",
             {354,76,603,37},15,muted);
        button({995,77,187,34},L"停止并返回编辑  Esc",Op::Stop);
    } else {
        int k=0;
        for(Shape t:{Shape::Ship,Shape::Gem,Shape::Spikes,Shape::Box,Shape::Ball,Shape::Star,Shape::Label,Shape::Sprite}){
            Box b{346+k++*90.f,76,83,35};
            c.rect(b.x,b.y,b.w,b.h,b.hit(mouse)?rgb(0x2e455d):rgb(0x1c2a3b),6);
            icon(c,t,b.x+18,93.5f,t==Shape::Ship?mint:t==Shape::Gem?rgb(0xffc458):t==Shape::Spikes?rgb(0xff7188):blue);
            text(kindName(t),{b.x+34,b.y,48,b.h},15,ink);
            zone(b,Op::Create,int(t));
        }
        button({1074,76,110,35},grid?L"吸附 16 px":L"网格吸附",Op::Grid,0,false,grid,14);
    }
    const Box b=surface();
    Vec2 origin=view.toPixel({b.x,b.y});
    const float k=b.w/s.project.width;
    c.transform(view.scale*k,origin.x,origin.y);
    c.clip(0,0,float(s.project.width),float(s.project.height));
    stage.draw(c,s.project,s.running?&s.game.world():nullptr,s.running?s.game.world().time:0.f);
    c.unclip();
    c.transform(view.scale,view.dx,view.dy);
    if(grid&&!s.running) {
        const float d=k*16;
        for(float x=b.x;x<b.x+b.w;x+=d)c.line(x,b.y,x,b.y+b.h,rgb(0x86bbde,.13f));
        for(float y=b.y;y<b.y+b.h;y+=d)c.line(b.x,y,b.x+b.w,y,rgb(0x86bbde,.13f));
    }
    if(!s.running) {
        c.clip(b.x,b.y,b.w,b.h);
        if(auto e=s.selected();e&&e->visible) {
            float x=b.x+(e->x-e->w*.5f)*k,y=b.y+(e->y-e->h*.5f)*k;
            c.outline(x,y,e->w*k,e->h*k,mint,1.5f);
            for(float a:{x,x+e->w*k})for(float d:{y,y+e->h*k}) {
                c.rect(a-4,d-4,8,8,mint,1);
                c.outline(a-4,d-4,8,8,dark,1);
            }
            c.rect(x+e->w*k-5,y+e->h*k-5,10,10,ink,1);
        }
        c.unclip();
        if(s.project.entities.empty()){
            text(L"从一个对象开始",{b.x,b.y+b.h/2-37,b.w,40},25,ink,Center,true);
            text(L"点击飞船即可移动，放几颗宝石，按 F5 试玩",{b.x,b.y+b.h/2+10,b.w,34},16,muted,Center);
        }
    }
    c.outline(b.x,b.y,b.w,b.h,s.running?mint:border,1.5f);
}

void App::inspector() {
    c.rect(1201,67,319,838,panel);
    c.line(1200,66,1200,905,border);
    text(L"属性检查器",{1220,77,170,38},18,ink,Left,true);
    auto e=s.selected();
    if(!e) {
        text(L"选中对象后设置组件",{1210,256,300,50},17,muted,Center);
        return;
    }
    text(std::format(L"ID  {:03}",e->id),{1399,79,100,33},14,muted,Right);
    button({1220,123,280,37},cut(wide(e->name),23),Op::Edit,Name);
    auto section=[&](float y,std::wstring_view title) {
        c.line(1220,y,1500,y,border);
        text(title,{1220,y+6,273,36},16,ink,Left,true);
    };
    auto number=[&](float x,float y,std::wstring_view t,int field,float n) {
        Box r{x,y,135,32};
        c.rect(x,y,135,32,r.hit(mouse)?border:bg,5);
        text(t,{x+9,y,57,32},14,muted);
        text(real(n),{x+62,y,64,32},15,ink,Right);
        zone(r,Op::Edit,field);
    };
    section(175,L"变换");
    number(1220,219,L"X",X,e->x);number(1365,219,L"Y",Y,e->y);
    number(1220,258,L"宽度",Width,e->w);number(1365,258,L"高度",Height,e->h);
    number(1220,297,L"旋转 °",Angle,e->angle);
    button({1365,297,135,32},kindName(e->shape)+L"   ›",Op::Choose);
    section(344,L"外观");
    button({1220,387,119,32},std::format(L"#{:06X}",e->color),Op::Edit,Tint);
    int j=0;
    for(unsigned col:{0x55f2cau,0xffc454u,0xff5c70u,0x65aaffu,0xa381ffu,0xffffffu}){
        float x=1354+25.7f*j++;
        c.circle(x,403,9,rgb(col));
        if(e->color==col)c.ring(x,403,11.5f,ink,1.2f);
        zone({x-12,389,24,28},Op::Color,int(col));
    }
    if(e->shape==Shape::Label) button({1220,430,280,31},L"文本   "+cut(wide(e->text),16),Op::Edit,Text);
    else if(!e->image.empty()) button({1220,430,280,31},L"图片  "+cut(wide(e->image),16)+L"  ×",Op::Unbind,0);
    else text(L"点击色值自定义，点击资源绑定图片",{1221,426,280,35},13,muted);
    section(474,L"行为组件");
    auto check=[&](float x,float y,std::wstring_view name,bool yes,int field) {
        Box r{x,y,136,32};
        if(r.hit(mouse))c.rect(x-4,y,137,32,border,5);
        c.rect(x,y+7,18,18,yes?mint:bg,4);
        if(yes){
            c.line(x+4,y+16,x+8,y+20,dark,2);
            c.line(x+8,y+20,x+15,y+11,dark,2);
        }else c.outline(x,y+7,18,18,rgb(0x465971),1.4f,4);
        text(name,{x+28,y,103,32},15,yes?ink:muted);
        zone(r,Op::Toggle,field);
    };
    check(1221,516,L"玩家控制",e->control,Control);check(1366,516,L"碰撞体",e->collider,Collider);
    check(1221,552,L"运动体",e->body,Body);check(1366,552,L"边界反弹",e->bounce,Bounce);
    check(1221,588,L"拾取物",e->pickup,Pickup);check(1366,588,L"危险物",e->hazard,Hazard);
    number(1220,631,L"移速",Speed,e->speed);number(1365,631,L"重力",Gravity,e->gravity);
    number(1220,670,L"速度 X",VX,e->vx);number(1365,670,L"速度 Y",VY,e->vy);
    section(717,L"声音与脚本");
    if(e->sound.empty())text(L"声音    未绑定",{1220,760,269,33},15,muted);
    else {
        button({1220,760,239,33},L"试听  "+cut(wide(e->sound),16),Op::Music);
        button({1467,760,33,33},L"×",Op::Unbind,1);
    }
    if(e->script.empty())button({1220,804,280,36},L"＋  新建 Lua 脚本",Op::NewScript);
    else {
        button({1220,804,239,36},L"编辑  "+cut(wide(e->script),15),Op::EditScript,-1,false,true);
        button({1467,804,33,36},L"×",Op::Unbind,2);
    }
    c.circle(1227,871,4,mint);
    text(L"Lua 热更新   ·   保存后自动应用",{1242,853,262,36},14,muted);
}

void App::resources() {
    auto& list=s.project.assets;
    c.rect(240,680,960,225,rgb(0x111b28));
    c.line(240,680,1200,680,border);
    text(L"项目资源",{257,694,109,30},18,ink,Left,true);
    text(L"PNG   /   WAV   /   LUA",{365,694,219,31},13,muted);
    button({639,693,92,32},L"导入资源",Op::Import,0,false,true,14);
    button({739,693,96,32},L"新建脚本",Op::NewScript,0,false,false,14);
    button({843,693,96,32},L"编辑脚本",Op::EditScript,-2,false,false,14);
    button({947,693,96,32},L"移除资源",Op::RemoveAsset,0,false,false,14);
    button({1099,693,37,32},L"‹",Op::Prev,0,false,false,20);
    button({1144,693,37,32},L"›",Op::Next,0,false,false,20);
    assetScroll=std::clamp(assetScroll,0,std::max(0,int(list.size())-6));
    for(int i=assetScroll;i<int(list.size())&&i<assetScroll+6;++i) {
        const auto& a=list[i];
        const float x=258+(i-assetScroll)*155.f;
        Box card{x,741,144,113};
        const bool lua=a.kind==Kind::Lua,sound=a.kind==Kind::Audio;
        c.rect(x,741,144,113,card.hit(mouse)?border:rgb(0x1b293b),8);
        c.outline(x,741,144,113,i==assetIndex?mint:border,1.25f,8);
        if(lua) {
            text(L"</>",{x,746,144,49},28,blue,Center,true);
            text(L"LUA",{x,791,144,19},11,blue,Center,true);
        } else if(sound) {
            for(int j=0;j<23;++j){
                const float r=3+std::abs(std::sin(j*.74f))*17*std::sin((j+1)*3.14f/24);
                c.rect(x+26+4.f*j,773-r,2.6f,r*2,mint,1);
            }
            text(L"WAV",{x,791,144,19},11,mint,Center,true);
        } else {
            const auto key=(1ull<<63) | (std::uint64_t(s.assetRevision)<<16) | std::uint64_t(i);
            c.sprite(fuya::ImageView{key,a.data},x+43,748,58,58);
        }
        c.line(x+10,815,x+134,815,border);
        text(cut(wide(a.name),16),{x+6,817,132,34},14,ink,Center);
        zone(card,Op::PickAsset,i);
        if(!s.running && (card.hit(mouse)||assetIndex==i))
            button({x+91,747,46,25},L"绑定",Op::Bind,i,false,true,13);
    }
    if(list.empty()) {
        text(L"导入图片和音效，或选中对象创建第一份 Lua 脚本",{262,752,913,76},17,muted,Center);
    }
    text(L"选中资源后点击「绑定」     ·     双击 Lua 编辑代码     ·     Ctrl + S 保存",
        {260,862,790,34},14,muted);
    text(std::to_wstring(list.size())+L" 项资源",{1045,862,134,34},14,muted,Right);
}
void App::status() {
    c.rect(0,905,W,35,rgb(0x0c1521));
    c.line(0,905,W,905,border);
    const Color color=s.failed?rgb(0xff8c81):mint;
    c.circle(18,922,4,color);
    text(s.message,{34,906,1007,32},14,s.failed?color:ink);
    if(!s.exported.empty())button({1046,909,111,26},L"打开产物",Op::BuildFolder,0,false,true,14);
    text(s.running?std::format(L"{} FPS   ·   120 Hz   /   {}",fps,c.software()?L"WARP":L"D3D11"):
        L"Fuya Engine  0.3.0      /      Windows x64",{1160,906,337,32},14,muted,Right);
}

void App::paint(const fs::path& shot) {
    RECT rect{};GetClientRect(window,&rect);
    if(!rect.right||!rect.bottom) return;
    view=Viewport::fit(rect.right,rect.bottom,W,H);
    c.resize(rect.right,rect.bottom);
    if(!c.begin(bg))return;
    hot.clear();
    c.transform(view.scale,view.dx,view.dy);
    header();hierarchy();viewport();inspector();resources();status();
    if(!shot.empty())c.savePng(shot.wstring());
    c.end(!automated);
    stale=false;++frames;
}
} // namespace studio
