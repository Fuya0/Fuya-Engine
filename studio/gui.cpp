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
constexpr Color bg=rgb(0x10141b),panel=rgb(0x1a1f29),border=rgb(0x323946),ink=rgb(0xe5eef9),
                muted=rgb(0x99adc3),mint=rgb(0x83b7ff),dark=rgb(0x0c1d34),blue=rgb(0x78b7ff);
std::wstring cut(std::wstring s,size_t len) {
    if(s.size()>len) {s.resize(len-1);s+=L"…";}return s;
}
std::wstring real(float n) {
    return std::abs(n-std::round(n))<.01f?std::format(L"{:.0f}",n):std::abs(n*10-std::round(n*10))<.01f?std::format(L"{:.1f}",n):std::format(L"{:.2f}",n);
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
    case Shape::Panel:c.outline(x-9,y-7,18,14,k,1.4f,3);c.line(x-8,y-3,x+8,y-3,k,1.2f);break;
    case Shape::Button:c.rect(x-10,y-6,20,12,k,5);c.circle(x+4,y,3,dark);break;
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
    auto fill=strong?(hover?rgb(0x98c7ff):mint):active?rgb(0x263e5e):hover?rgb(0x31455d):rgb(0x252d3a);
    c.rect(b.x,b.y,b.w,b.h,fill,3);
    if(!strong)c.outline(b.x,b.y,b.w,b.h,active?rgb(0x3c587f):hover?rgb(0x51708c):rgb(0x333d4d),1,3);
    text(label,b,size,strong?dark:active?mint:ink,Center,strong||active);
    zone(b,action,n);
}
void App::header() {
    c.rect(0,0,W,66,rgb(0x141820));c.line(0,65,W,65,border);
    static constexpr Vec2 first[]{{17,48},{28,16},{57,16},{54,24},{34,24},{25,48}};
    static constexpr Vec2 second[]{{34,30},{50,30},{47,38},{31,38}};
    c.fillPath(first,rgb(0x87d5ff));c.fillPath(second,rgb(0x6495f9));
    text(L"FUYA",{66,2,85,60},21,ink,Left,true);
    c.line(145,20,145,45,border);
    auto nav=[&](float x,std::wstring label,Op op,int arg=0) {
        Box b{x,15,55,35};if(b.hit(mouse))c.rect(x,15,55,35,border,3);
        text(label,b,15,b.hit(mouse)?ink:muted,Center);zone(b,op,arg);
    };
    nav(156,L"文件",Op::Menu);nav(212,L"编辑",Op::Menu,1);
    nav(268,L"新建",Op::New);nav(324,L"打开",Op::Open);nav(380,L"保存",Op::Save);
    c.line(451,20,451,45,border);
    nav(461,L"撤销",Op::Undo);nav(517,L"重做",Op::Redo);
    button({604,14,117,37},s.running?L"    停止  F5":L"    运行  F5",Op::Play,0,true,false,15);
    if(s.running)c.rect(621,27,11,11,dark,1);
    else {constexpr Vec2 tri[]{{621,25},{621,40},{633,32.5f}};c.fillPath(tri,dark);}
    if(s.running)button({726,14,94,37},s.paused?L"继续  P":L"暂停  P",Op::Pause,0,false,s.paused,14);
    else button({726,14,94,37},L"本关  F6",Op::PlayHere,0,false,false,14);
    button({825,14,101,37},L"单步 F10",Op::OneFrame,0,false,false,14);
    c.line(954,20,954,45,border);
    text(cut(wide(s.project.title),10)+(s.dirty?L" *":L""),{971,10,162,43},16,ink,Left,true);
    zone({971,10,162,43},Op::Edit,Title);
    nav(1136,L"目录",Op::Folder);nav(1200,L"帮助",Op::Help);
    text(L"0.5.0",{1260,15,76,35},14,muted,Center);
    button({1341,14,160,37},L"导出 EXE   Ctrl+B",Op::Export,0,false,true,15);
}
void App::hierarchy() {
    c.rect(0,67,239,838,panel);
    c.line(239,66,239,905,border);
    auto& p=s.project;
    auto* active=p.scene(s.running?s.game.world().sceneId:p.sceneId);
    text(cut(wide(active?active->sceneName:p.sceneName),7),{15,79,120,35},17,ink,Left,true);
    text(std::to_wstring(s.running?s.game.world().entities.size():p.entities.size()),{126,80,29,35},14,muted,Right);
    button({163,81,28,30},L"↑",Op::Prev,1);
    button({196,81,28,30},L"↓",Op::Next,1);
    const auto& layers=s.running?s.game.world().entities:p.entities;
    layerScroll=std::clamp(layerScroll,0,std::max(0,int(layers.size())-11));
    for(int i=layerScroll;i<int(layers.size()) && i<layerScroll+11;++i) {
        const Entity& e=layers[i];
        float y=123+34.f*(i-layerScroll);
        Box row{10,y,219,32};
        bool selected=!s.running&&e.id==s.selection;
        if(selected||row.hit(mouse)) c.rect(10,y,219,32,selected?rgb(0x263e5f):border,5);
        if(selected)c.rect(10,y+4,3,24,mint,1.5f);
        if(e.rigid!=Rigid::Off) {
            const Color shade=rgb(e.explosive?0xffab59:e.launcher?0x64ecfe:e.rigid==Rigid::Static?0x9eacbf:0x80b6ff,e.visible?1.f:.38f);
            if(e.launcher||e.explosive){
                c.ring(30,y+16,7,shade,1.5f);c.circle(30,y+16,3.3f,shade);
                if(e.explosive)c.line(35,y+11,38,y+7,shade,1.5f);
            } else {
                Vec2 path[]{{30,y+7},{38,y+11},{38,y+20},{30,y+25},{22,y+20},{22,y+11},{30,y+7}};
                c.path(path,shade,1.4f);c.line(22,y+11,30,y+16,shade);c.line(38,y+11,30,y+16,shade);
                c.line(30,y+16,30,y+25,shade);
            }
        } else icon(c,e.shape,30,y+16,rgb(e.shape==Shape::Panel?0x83a5ce:e.color,e.visible?1.f:.38f));
        text(wide(e.name),{50,y,134,32},15,!e.visible?muted:(selected?mint:ink),Left,selected);
        if(e.prefab)c.outline(173,y+12,8,8,blue,1.5f,2);
        if(!s.running)zone(row,Op::Select,e.id);
        Box eye{189,y,37,32};
        c.ellipse(207,y+16,8,5,eye.hit(mouse)?mint:muted,1.3f);
        if(e.visible)c.circle(207,y+16,2.6f,muted);
        else c.line(198,y+23,216,y+9,muted,2);
        if(!s.running)zone(eye,Op::Visible,e.id);
    }
    if(layers.empty()) {
        text(L"空场景",{12,196,213,43},18,ink,Center,true);
        text(L"右键画布可添加对象",{8,240,219,28},14,muted,Center);
    }
    button({14,510,47,32},L"上移",Op::Up,0,false,false,14);
    button({67,510,47,32},L"下移",Op::Down,0,false,false,14);
    button({120,510,48,32},L"复制",Op::Duplicate,0,false,false,14);
    button({174,510,50,32},L"删除",Op::Delete,0,false,false,14);
    c.line(0,561,239,561,border);
    button({13,573,102,34},L"场景设置",Op::Camera,0,false,!cameraTab,14);
    button({123,573,102,34},L"摄像机",Op::Camera,1,false,cameraTab,14);
    const auto row=[&](float y,std::wstring_view t,std::wstring value,int field) {
        text(t,{16,y,78,31},14,muted);
        button({98,y,126,31},value,Op::Edit,field,false,false,14);
    };
    const auto route=[&](float y,std::wstring_view t,int dest,int field) {
        text(t,{16,y,80,31},14,muted);
        auto target=p.scene(dest);
        button({98,y,126,31},target?cut(wide(target->sceneName),8):L"无跳转",Op::Destination,field,false,target!=nullptr,14);
    };
    if(cameraTab) {
        row(623,L"缩放倍数",real(p.zoom),Zoom);
        row(666,L"中心 X",real(p.camX),CenterX);row(709,L"中心 Y",real(p.camY),CenterY);
        button({15,756,208,37},p.follow?L"跟随玩家   ✓":L"固定镜头",Op::Toggle,Follow,false,p.follow);
        text(L"蓝框表示镜头可见范围",{15,805,220,30},14,blue);
        text(L"放大至 1–4 倍，F6 预览",{15,835,220,27},14,muted);
        text(L"屏幕 UI 不随镜头移动",{15,861,220,27},14,muted);
    } else {
        row(618,L"目标分数",std::to_wstring(p.goal),Goal);row(657,L"初始生命",std::to_wstring(p.lives),Lives);
        route(696,L"胜利跳转",p.onWin,0);route(735,L"失败跳转",p.onLose,1);
        row(774,L"背景色",std::format(L"#{:06X}",p.background),Back);
        button({15,815,65,32},L"星空",Op::Toggle,Stars,false,p.stars,14);
        button({87,815,65,32},L"星环",Op::Toggle,Cinematic,false,p.stars&&p.cinematic,14);
        button({159,815,65,32},L"HUD",Op::Toggle,Hud,false,p.hud,14);
        button({15,854,209,32},L"工业废墟背景",Op::SetupWorld,0,false,p.industrial,14);
    }
}

void App::viewport() {
    sceneTools();
    c.clip(241,122,958,556);
    const Box b=surface();
    Vec2 origin=view.toPixel({b.x,b.y});
    const float k=b.w/s.project.width;
    c.transform(view.scale*k,origin.x,origin.y);
    c.clip(0,0,float(s.project.width),float(s.project.height));
    stage.draw(c,s.project,s.running?&s.game.world():nullptr,s.running?s.game.world().time:previewAt,debugPhysics);
    c.unclip();
    c.transform(view.scale,view.dx,view.dy);
    if(grid&&!s.running) {
        const float d=k*16;
        for(float x=b.x;x<b.x+b.w;x+=d)c.line(x,b.y,x,b.y+b.h,rgb(0x86bbde,.13f));
        for(float y=b.y;y<b.y+b.h;y+=d)c.line(b.x,y,b.x+b.w,y,rgb(0x86bbde,.13f));
    }
    if(!s.running) {
        c.clip(b.x,b.y,b.w,b.h);
        if(cameraTab) {
            const auto& p=s.project;
            auto center=cameraCenter(p,p.width,p.height,p.entities);
            const float w=b.w/p.zoom,h=b.h/p.zoom;
            c.outline(b.x+center.x*k-w/2+1,b.y+center.y*k-h/2+1,w-2,h-2,blue,2.f);
        }
        if(auto baseItem=s.selected();baseItem&&baseItem->visible) {
            if(tab==Timeline&&baseItem->motion==Motion::Keys) {
                Vec2 prev{};int first=1;
                for(auto& key:baseItem->keys) {
                    Vec2 pt{b.x+(baseItem->x+key.dx)*k,b.y+(baseItem->y+key.dy)*k};
                    if(!first)c.line(prev.x,prev.y,pt.x,pt.y,mint,1.5f);
                    c.circle(pt.x,pt.y,4,mint);
                    prev=pt;first=0;
                }
            }
            auto item=pose(*baseItem,previewAt);
            auto* e=&item;
            float x=b.x+(e->x-e->w*.5f)*k,y=b.y+(e->y-e->h*.5f)*k;
            c.outline(x,y,e->w*k,e->h*k,mint,1.5f);
            for(float a:{x,x+e->w*k})for(float d:{y,y+e->h*k}) {
                c.rect(a-4,d-4,8,8,mint,1);
                c.outline(a-4,d-4,8,8,dark,1);
            }
            c.rect(x+e->w*k-5,y+e->h*k-5,10,10,ink,1);
            gizmo(*e,b,k);
        }
        c.unclip();
        if(s.project.entities.empty()){
            text(L"从一个对象开始",{b.x,b.y+b.h/2-37,b.w,40},25,ink,Center,true);
            text(L"右键添加静态地台、弹射器和反应堆，按 F5 试玩",{b.x,b.y+b.h/2+10,b.w,34},16,muted,Center);
        }
    }
    c.outline(b.x,b.y,b.w,b.h,s.running?mint:border,1.5f);
    c.unclip();
}

void App::inspector() {
    c.rect(1201,67,319,838,panel);
    c.line(1200,66,1200,905,border);
    if(s.running||!s.selected())text(s.running?L"运行监视器":L"属性检查器",{1220,77,180,38},18,ink,Left,true);
    else panelTabs();
    auto& p=s.project;
    if(s.running) {
        auto& world=s.game.world();
        auto sc=p.scene(world.sceneId);
        text(L"实时状态",{1220,119,275,36},16,mint,Left,true);
        const auto metric=[&](float y,std::wstring_view t,std::wstring val) {
            c.rect(1220,y,280,39,bg,5);
            text(t,{1232,y,94,39},15,muted);
            text(val,{1325,y,161,39},16,ink,Right);
        };
        if(sc)metric(166,L"场景",wide(sc->sceneName));
        metric(215,L"累计分数",std::to_wstring(world.totalScore));
        metric(264,L"本关分数",std::to_wstring(world.score));
        if(sc&&sc->industrial)metric(313,L"发射次数",std::to_wstring(world.shots));
        else metric(313,L"剩余生命",std::to_wstring(world.lives));
        metric(362,L"累计耗时",std::format(L"{:.1f} s",world.totalTime));
        if(sc)metric(411,L"摄像机",(sc->follow?L"跟随  ":L"固定  ")+real(sc->zoom)+L" ×");
        metric(478,L"刚体",std::to_wstring(std::count_if(world.entities.begin(),world.entities.end(),
            [](const auto& item){return item.visible&&item.rigid!=Rigid::Off;})));
        metric(527,L"接触点",std::to_wstring(world.contacts.size()));
        metric(576,L"活跃粒子",std::to_wstring(world.particles.size()));
        metric(625,L"引爆次数",std::to_wstring(world.detonations));
        button({1220,697,280,36},L"查看监视曲线",Op::Tab,Monitor, false,tab==Monitor);
        button({1220,745,280,36},L"碰撞轮廓与法线    F8",Op::OverlayPhysics,0,false,debugPhysics);
        text(L"F10 单步   /   P 暂停或继续",{1221,815,277,32},14,muted);
        return;
    }
    auto e=s.selected();
    if(!e) {
        text(L"场景信息",{1221,127,279,32},15,muted);
        button({1220,167,280,39},cut(wide(p.sceneName),17),Op::SceneRename);
        text(std::format(L"ID  {:02}     /     {} × {}     /     {} 个对象",p.sceneId,p.width,p.height,p.entities.size()),
             {1221,212,278,35},14,muted);
        button({1220,259,280,36},p.entry==p.sceneId?L"✓   游戏入口":L"设为游戏入口",Op::Entry,0,false,p.entry==p.sceneId);
        c.line(1220,325,1499,325,border);
        text(L"场景跳转",{1221,339,275,40},16,ink,Left,true);
        float y=383;
        auto link=[&](std::wstring title,int id){
            if(auto* target=p.scene(id);target&&y<618){
                text(cut(title,8)+L"   →",{1221,y,135,34},14,muted);
                button({1358,y,141,34},cut(wide(target->sceneName),8),Op::SceneSelect,id,false,false,14);
                y+=43;
            }
        };
        link(L"胜利",p.onWin);link(L"失败",p.onLose);
        for(auto& item:p.entities)if(item.shape==Shape::Button)link(wide(item.text),item.target);
        if(y==383)text(L"可设置胜负跳转或添加按钮",{1221,y,275,32},14,muted);
        text(L"点选画布对象可编辑组件",{1220,656,280,31},15,muted);
        button({1220,709,280,38},L"创建多场景示例",Op::Example);
        button({1220,757,280,38},L"创建单场景示例",Op::Classic);
        button({1220,805,280,38},L"创建弹射示例",Op::Reactor);
        return;
    }
    if(inspectorPage){mixer();return;}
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
    if(e->shape==Shape::Label||e->shape==Shape::Panel||e->shape==Shape::Button) button({1220,430,280,31},L"文本   "+cut(wide(e->text),16),Op::Edit,Text);
    else if(!e->image.empty()) button({1220,430,280,31},L"图片  "+cut(wide(e->image),16)+L"  ×",Op::Unbind,0);
    else text(L"点击色值自定义，点击资源绑定图片",{1221,426,280,35},13,muted);
    section(474,screenSpace(*e)?L"屏幕界面":L"行为组件");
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
    if(e->shape==Shape::Button) {
        const auto* dest=p.scene(e->target);
        button({1220,522,280,36},dest?L"点击跳转    →   "+cut(wide(dest->sceneName),9):L"选择点击跳转的场景",Op::Destination,2,false,!!dest);
        check(1221,572,L"重置分数",e->resetRun,ResetScore);
        text(L"同时清零累计计时",{1365,572,148,32},13,muted);
        text(L"回车触发第一个可见按钮",{1221,615,277,33},14,muted);
    } else if(screenSpace(*e)) {
        text(L"跟随屏幕，不参与世界碰撞",{1220,516,280,36},15,muted);
        text(L"可在文本中插入运行数据",{1220,562,280,36},15,ink);
        text(L"{score}  {time}  {scene}  {lives}",{1220,603,280,36},15,mint);
    } else {
        check(1221,516,L"玩家控制",e->control,Control);check(1366,516,L"碰撞体",e->collider,Collider);
        check(1221,552,L"运动体",e->body,Body);check(1366,552,L"边界反弹",e->bounce,Bounce);
        check(1221,588,L"拾取物",e->pickup,Pickup);check(1366,588,L"危险物",e->hazard,Hazard);
        number(1220,631,L"移速",Speed,e->speed);number(1365,631,L"重力",Gravity,e->gravity);
        number(1220,670,L"速度 X",VX,e->vx);number(1365,670,L"速度 Y",VY,e->vy);
    }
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
    if(e->shape!=Shape::Button&&e->shape!=Shape::Panel)
        check(1221,852,L"屏幕 UI",e->ui,Overlay);
    else text(L"屏幕 UI",{1220,852,114,35},14,mint);
    button({1365,852,135,33},e->motion==Motion::None?L"添加动画":L"编辑动画",Op::Tab,Timeline,false,e->motion!=Motion::None,14);
}

void App::resources() {
    auto& list=s.project.assets;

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

// The lower deck works on the same scene data as the inspector. Render
// inexpensive, live miniatures here, without creating extra Lua runtimes.
void App::dock() {
    auto& p=s.project;
    c.rect(240,680,960,225,rgb(0x181e27));
    c.line(240,680,1200,680,border);c.line(240,735,1200,735,border);
    constexpr const wchar_t* tabs[]{L"场景",L"预制体",L"资源",L"动画",L"材质",L"监视"};
    for(int i=0;i<6;++i) {
        Box b{248+i*62.f,687,61,45};
        if(b.hit(mouse)) c.rect(b.x,b.y,b.w,b.h,border,6);
        text(tabs[i],b,14,i==tab?mint:muted,Center,i==tab);
        if(i==tab)c.rect(b.x+9,732,b.w-18,3,mint,1);
        zone(b,Op::Tab,i);
    }
    if(tab==Resources){resources();return;}
    if(tab==Materials){palette();return;}
    if(tab==Monitor){metrics();return;}
    if(s.running&&tab!=Scenes) {
        text(L"停止试玩后可编辑动画和预制体",{250,761,935,78},16,muted,Center);
        return;
    }
    auto small=[&](float x,float w,std::wstring_view title,Op op,bool active=false){
        button({x,693,w,32},title,op,0,false,active,14);
    };
    auto arrows=[&](int i){
        button({1099,693,37,32},L"‹",Op::Prev,i,false,false,20);
        button({1144,693,37,32},L"›",Op::Next,i,false,false,20);
    };
    auto e=s.selected();
    if(tab==Scenes) {
        const auto list=s.orderedScenes();
        int active=s.running?s.game.world().sceneId:p.sceneId;
        if(!s.running) {
            small(630,90,L"＋ 场景",Op::AddScene,true);
            small(728,69,L"复制",Op::SceneCopy);
            small(805,84,L"重命名",Op::SceneRename);
            small(897,103,p.entry==p.sceneId?L"✓ 入口":L"设为入口",Op::Entry,p.entry==p.sceneId);
            small(1008,73,L"移除",Op::SceneRemove);
        } else {
            text(L"实时场景  /  "+std::to_wstring(active),{635,691,438,35},14,mint,Right);
            for(int i=0;i<int(list.size());++i) if(list[i]->sceneId==active)
                sceneScroll=std::clamp(sceneScroll,std::max(0,i-4),i);
        }
        arrows(2);
        sceneScroll=std::clamp(sceneScroll,0,std::max(0,int(list.size())-5));
        for(int i=sceneScroll;i<int(list.size())&&i<sceneScroll+5;++i) {
            const auto& sc=*list[i];
            const float x=257+(i-sceneScroll)*187.f;
            const Box card{x,748,176,141};
            bool on=sc.sceneId==active;
            c.rect(x,748,176,141,on?rgb(0x203754):card.hit(mouse)?border:rgb(0x1c293a),8);
            c.rect(x+3,751,170,98,rgb(sc.background),6);
            c.clip(x+3,751,170,98);
            if(sc.stars) {
                for(int j=0;j<44;++j)c.circle(x+6+float((j*47)%164),753+float((j*j*13+j)%96),.72f,rgb(0xc4dfff,.65f));
                c.circle(x+133,782,24,rgb(sc.cinematic?0xe3896a:0x817adc,.38f));
                c.ellipse(x+133,782,36,6,rgb(0xffddac,.42f),1.4f);
                c.circle(x+17,905,78,rgb(0x4384fd,.38f));
            }
            float k=170.f/p.width;
            for(auto& obj:sc.entities)if(obj.visible) {
                auto col=rgb(obj.color);
                float a=x+3+obj.x*k,b=751+obj.y*98/p.height;
                if(obj.shape==Shape::Label||obj.shape==Shape::Panel||obj.shape==Shape::Button) {
                    float h=std::max(1.5f,obj.h*k*(obj.shape==Shape::Label?.46f:1.f));
                    c.rect(a-obj.w*k/2,b-h/2,obj.w*k,h,col,1.5f);
                } else if(obj.shape==Shape::Ship)icon(c,obj.shape,a,b,col);
                else c.circle(a,b,std::clamp(k*obj.w*.53f,1.f,25.f),col);
            }
            c.unclip();
            c.outline(x,748,176,141,on?mint:border,on?2.f:1.f,8);
            text(std::format(L"{:02}",sc.sceneId),{x+10,851,30,36},14,on?mint:muted,Left,true);
            text(cut(wide(sc.sceneName),7),{x+39,851,117,36},15,on?mint:ink,Left,true);
            if(sc.sceneId==p.entry)icon(c,Shape::Star,x+157,869,mint);
            if(!s.running)zone(card,Op::SceneSelect,sc.sceneId);
        }
        if(list.size()==1&&!s.running){
            text(L"把菜单、关卡和结算分别做成场景",{464,752,646,44},17,ink,Left,true);
            text(L"用按钮或胜负条件连接场景，星标表示游戏入口。",{464,796,686,34},15,muted);
            button({464,843,158,34},L"新建多场景示例",Op::Example,0,false,true,14);
            button({634,843,160,34},L"新建单场景示例",Op::Classic,0,false,false,14);
        }
    } else if(tab==Prefabs) {
        small(638,125,L"＋ 保存预制体",Op::MakePrefab,true);
        small(771,107,L"同步到全部",Op::SyncPrefab);
        small(886,91,L"还原实例",Op::RevertPrefab);
        small(985,91,L"解除关联",Op::Detach);
        arrows(3);
        prefabScroll=std::clamp(prefabScroll,0,std::max(0,int(p.prefabs.size())-5));
        if(p.prefabs.empty())text(L"选中一个对象并保存为预制体，就能在其他场景反复使用。",{260,760,908,88},16,muted,Center);
        for(int i=prefabScroll;i<int(p.prefabs.size())&&i<prefabScroll+5;++i) {
            auto& v=p.prefabs[i];float x=257+187.f*(i-prefabScroll);
            Box b{x,750,175,100};bool linked=e&&e->prefab==v.id;
            c.rect(x,750,175,100,b.hit(mouse)?border:rgb(0x1c293a),7);
            c.outline(x,750,175,100,linked?mint:border,1.4f,7);
            icon(c,v.shape,x+24,777,rgb(v.color));
            text(cut(wide(v.name),7),{x+43,759,104,35},15,linked?mint:ink,Left,true);
            zone(b,Op::PlacePrefab,v.id);
            button({x+146,756,23,23},L"×",Op::RemovePrefab,v.id);
            button({x+11,805,152,33},L"＋  放置实例",Op::PlacePrefab,v.id,false,true,14);
        }
        text(L"同步会更新所有场景的实例组件，保留位置、朝向、可见性和名称。Ctrl+Z 撤销。",{260,857,913,37},14,muted);
    } else if(tab==Timeline) {
        if(!e){text(L"请在画布上选择一个对象来制作动画",{270,763,905,83},17,muted,Center);return;}
        constexpr const wchar_t* choices[]{L"无动画",L"浮动",L"旋转",L"脉冲",L"横移",L"关键帧"};
        for(int j=0;j<6;++j)
            button({638+j*92.f,693,84,32},choices[j],Op::MotionType,j,false,int(e->motion)==j,14);
        text(cut(wide(e->name),13),{260,747,204,34},15,ink,Left,true);
        button({260,791,202,34},L"周期   "+real(e->period)+L" 秒",Op::Edit,Period);
        std::wstring unit=e->motion==Motion::Pulse?L" %":e->motion==Motion::Spin?L" °":L" px";
        const bool custom=e->motion==Motion::Keys;
        if(custom)text(L"拖动所选对象录制轨迹",{261,836,208,34},14,muted);
        else button({260,836,202,34},L"幅度   "+real(e->amount)+unit,Op::Edit,Amount);
        text(std::format(L"{:.2f} s    /    {:.2f} s",previewAt,e->period),{492,746,301,37},15,mint);
        button({938,746,104,32},preview?L"暂停":L"循环预览",Op::Preview,0,false,preview,14);
        button({1053,746,106,32},L"复位",Op::Rewind,0,false,false,14);
        if(custom) {
            const float t=std::clamp(previewAt/e->period,0.f,1.f);
            const auto sample=sampleKeys(e->keys,t);
            button({680,746,119,32},L"＋ 添加帧",Op::KeyValue,4,false,true,14);
            button({808,746,119,32},L"删除帧",Op::KeyValue,5,false,false,14);
            c.rect(486,788,680,46,bg,5);
            for(int i=0;i<=20;++i){
                float x=493+666.f*i/20;
                c.line(x,i%5==0?790.f:799.f,x,828,border);
            }
            c.line(493,811,1159,811,blue);
            for(auto& key:e->keys)
                icon(c,Shape::Gem,493+key.t*666,811,std::abs(key.t-t)<.0001f?mint:rgb(0xffc455));
            c.line(493+t*666,788,493+t*666,834,mint,2);
            zone({483,785,684,51},Op::Seek);
            std::wstring names[]={L"X  "+real(sample.dx),L"Y  "+real(sample.dy),
                                  L"旋转  "+real(sample.angle)+L"°",L"缩放  "+real(sample.scale)};
            for(int j=0;j<4;++j)
                button({486+j*172.f,844,164,34},names[j],Op::KeyValue,j,false,false,14);
            return;
        }
        c.rect(486,788,680,90,bg,5);
        Vec2 prev{};
        for(int i=0;i<=160;++i) {
            const float t=i/160.f,x=493+t*666;
            if(i%10==0)c.line(x,791,x,873,border);
            const float y=833-28*(e->motion==Motion::None?0.f:e->motion==Motion::Spin?t*2-1:std::sin(6.2831853f*t));
            if(i)c.line(prev.x,prev.y,x,y,blue,2);
            prev={x,y};
        }
        const float x=493+666*std::clamp(previewAt/e->period,0.f,1.f);
        c.line(x,789,x,876,mint,2);c.circle(x,791,4,mint);
        zone({483,786,684,94},Op::Seek);
    }
}

void App::status() {
    c.rect(0,905,W,35,rgb(0x11151d));
    c.line(0,905,W,905,border);
    const Color color=s.failed?rgb(0xff8c81):mint;
    c.circle(18,922,4,color);
    text(s.message,{34,906,1007,32},14,s.failed?color:ink);
    if(!s.exported.empty())button({1046,909,111,26},L"打开产物",Op::BuildFolder,0,false,true,14);
    text(s.running?(fps?std::to_wstring(fps)+L" FPS   ·   ":std::wstring{})+std::format(L"120 Hz   /   {}",c.software()?L"WARP":L"D3D11"):
        std::format(L"{}     /     2D     /     Windows x64",c.software()?L"WARP":L"D3D11"),{1160,906,337,32},14,muted,Right);
}

void App::paint(const fs::path& shot) {
    RECT rect{};GetClientRect(window,&rect);
    if(!rect.right||!rect.bottom) return;
    view=Viewport::fit(rect.right,rect.bottom,W,H);
    c.resize(rect.right,rect.bottom);
    if(!c.begin(bg))return;
    hot.clear();
    c.transform(view.scale,view.dx,view.dy);
    header();hierarchy();viewport();inspector();dock();status();
    if(!shot.empty())c.savePng(shot.wstring());
    c.end(!automated);
    stale=false;++frames;
}
} // namespace studio
