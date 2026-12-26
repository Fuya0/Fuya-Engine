#include "editor.hpp"
#include <algorithm>
#include <cstdio>
#include <format>
#include <cmath>

namespace studio {
namespace {
using enum Align;
constexpr Color hex(unsigned n,float a=1) {
    return {((n>>16)&255)/255.f,((n>>8)&255)/255.f,(n&255)/255.f,a};
}
constexpr Color ink=hex(0xe1e6ee),mute=hex(0x98a5b8),accent=hex(0x79afff),line=hex(0x303944),
    good=hex(0x65e5bb),orange=hex(0xffad60),dark=hex(0x12161e),soft=hex(0x222935);
constexpr const wchar_t* surfaceNames[]{L"纯色",L"拉丝合金",L"等离子",L"反应堆",L"能量玻璃"};
constexpr const wchar_t* fxNames[]{L"关闭",L"火花",L"火焰",L"烟雾"};
constexpr const wchar_t* deviceNames[]{L"静态地台",L"合金梁",L"弹射器",L"反应堆",L"玻璃支柱",L"火花源"};
struct Range { const wchar_t* label;float lo,hi; };
constexpr Range specs[]{
    {L"质量",.05f,1000},{L"摩擦",0,2},{L"回弹",0,1},{L"角速度",-3600,3600},
    {L"弹力",1,30},{L"半径",1,4096},{L"冲量",0,5000},{L"阈值",1,5000},
    {L"粗糙度",0,1},{L"发光",0,4},{L"每秒",0,1000},{L"寿命",.05f,10},{L"散射",0,5000},
    {L"重力",-5000,5000},{L"弹数",0,999},{L"爆发量",0,512}
};
float& componentFloat(Entity& e,Scene& scene,int f) {
    float* a[]{&e.mass,&e.friction,&e.restitution,&e.spin,&e.launchPower,&e.radius,
        &e.blast,&e.threshold,&e.roughness,&e.emission,&e.rate,&e.lifetime,&e.spread,&scene.acceleration};
    return *a[f];
}
float fieldValue(Entity& e,Scene& scene,int f) {
    if(f==Ammo)return float(scene.ammo);
    if(f==Burst)return float(e.burst);
    return componentFloat(e,scene,f);
}
std::wstring fmt(float value) {
    auto s=std::format(L"{:.2f}",value);
    while(s.back()==L'0')s.pop_back();
    if(s.back()==L'.')s.pop_back();
    return s;
}
}

bool App::hasLauncher() const {
    return std::any_of(s.project.entities.begin(),s.project.entities.end(),[&](auto& e){
        return e.id!=s.selection&&e.launcher;});
}

void App::defaults() {
    auto& p=s.project;
    tab=p.industrial?Materials:Scenes;
    inspectorPage=p.industrial?1:0;cameraTab=false;
    sceneScroll=prefabScroll=assetScroll=0;assetIndex=-1;
    debugPhysics=slow=false;
    if(p.industrial)for(auto& item:p.entities)if(item.explosive){s.selection=item.id;break;}
    sceneChanged();
}

void App::setView(float z,Vec2 at) {
    const Vec2 mid{720,401};
    const float next=std::clamp(z,.42f,5.f);
    pan=at-mid-(at-mid-pan)*(next/viewZoom);
    viewZoom=next;
    const auto b=surface();
    pan.x=std::clamp(pan.x,-b.w*.5f,b.w*.5f);
    pan.y=std::clamp(pan.y,-b.h*.5f,b.h*.5f);
    stale=true;
}
void App::param(int i,float value) {
    auto e=s.selected();if(!e)return;
    const auto& f=specs[i];value=std::clamp(value,f.lo,f.hi);
    if(i==Ammo)s.project.ammo=int(std::round(value));
    else if(i==Burst)e->burst=int(std::round(value));
    else componentFloat(*e,s.project,i)=value;
    stale=true;
}
void App::beginAdjust(int i) {
    auto* e=s.selected();if(!e)return;
    if(i==ParticleTint) {
        auto answer=prompt(window,L"粒子颜色  #RRGGBB",std::format(L"#{:06X}",e->particleColor));
        if(!answer)return;
        if(answer->starts_with(L'#'))answer->erase(0,1);
        if(answer->size()!=6||answer->find_first_not_of(L"0123456789ABCDEFabcdef")!=std::wstring::npos)
            {s.say(L"请输入六位颜色值",true);return;}
        s.mark();e->particleColor=unsigned(std::stoul(*answer,nullptr,16));return;
    }
    scrubOrigin=mouse;moved=false;adjust=i;
    initialValue=fieldValue(*e,s.project,i);
}
void App::finishAdjust() {
    const int i=adjust;adjust=-1;
    if(i<0||moved||automated||!s.selected())return;
    auto& f=specs[i];
    auto value=prompt(window,std::format(L"{}    {} 到 {}",f.label,fmt(f.lo),fmt(f.hi)),fmt(initialValue));
    if(!value)return;
    wchar_t* end{};const auto v=std::wcstof(value->c_str(),&end);
    if(!end||end==value->c_str()||*end||!std::isfinite(v)||v<f.lo||v>f.hi||
        ((i==Ammo||i==Burst)&&std::trunc(v)!=v)) {
        s.say(L"数值超出范围，弹数与爆发量须为整数",true);return;
    }
    if(initialValue!=v){s.mark();param(i,v);}
}
bool App::applyShader(std::string code) {
    auto* e=s.selected();
    if(s.running||!e)return false;
    std::string err;
    shaderError=!code.empty()&&!Canvas::validateShader(code,err);
    if(shaderError){feedback=L"编译失败  "+wide(err);return s.say(feedback,true);}
    if(e->shader!=code){s.mark();e->shader=std::move(code);}
    feedback=e->shader.empty()?L"已恢复内置着色器":L"着色器已编译并应用";
    return s.say(feedback);
}
bool App::validatePrograms() {
    std::string err;
    auto check=[&](auto& list) {
        for(auto& e:list)if(!e.shader.empty()&&!Canvas::validateShader(e.shader,err))
            return s.say(L"着色器无效  "+wide(e.name)+L"   "+wide(err),true);
        return true;
    };
    for(auto* sc:s.orderedScenes())if(!check(sc->entities))return false;
    return check(s.project.prefabs);
}

void App::chooseAction(int list) {
    HMENU menu=CreatePopupMenu();
    if(!menu)return;
    std::vector<std::pair<Op,int>> actions;
    auto item=[&](std::wstring name,Op op,int n=0){
        actions.emplace_back(op,n);AppendMenuW(menu,MF_STRING,actions.size(),name.c_str());
    };
    const auto sep=[&](){AppendMenuW(menu,MF_SEPARATOR,0,nullptr);};
    if(list==0) {
        item(L"新建空白项目\tCtrl+N",Op::New);item(L"打开项目\tCtrl+O",Op::Open);
        item(L"保存\tCtrl+S",Op::Save);item(L"项目目录",Op::Folder);sep();
        item(L"新建弹射示例",Op::Reactor);
        item(L"新建多场景示例",Op::Example);item(L"新建单场景示例",Op::Classic);sep();
        item(L"导出 EXE\tCtrl+B",Op::Export);
    } else if(list==1) {
        item(L"撤销\tCtrl+Z",Op::Undo);item(L"重做\tCtrl+Y",Op::Redo);sep();
        item(L"复制对象\tCtrl+D",Op::Duplicate);item(L"删除对象\tDel",Op::Delete);
        item(L"重命名\tF2",Op::Edit,Name);item(L"保存为预制体",Op::MakePrefab);
    } else {
        for(int i=0;i<6;++i)item(deviceNames[i],Op::Device,i);
        sep();
        for(int i=0;i<=int(Shape::Button);++i)item(kindName(Shape(i)),Op::Create,i);
    }
    POINT pt{};GetCursorPos(&pt);
    int id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,pt.x,pt.y,0,window,nullptr);
    DestroyMenu(menu);
    if(id>0){auto [op,n]=actions.at(id-1);go(op,n);}
}
void App::instrument(Op op,int n) {
    auto& p=s.project;auto* e=s.selected();
    if(op==Op::Menu){chooseAction(n);return;}
    if(op==Op::OverlayPhysics){debugPhysics=!debugPhysics;return;}
    if(op==Op::Slow){slow=!slow;return;}
    if(op==Op::Replay){play(true);return;}
    if(op==Op::OneFrame) {
        if(!s.running)play(false);
        if(!s.running)return;
        s.paused=false;tick();s.paused=true;
        s.say(L"已单步推进 1/120 秒    F10 继续单步，P 恢复");return;
    }
    if(s.running)return;
    if(op==Op::Inspector){inspectorPage=n;return;}
    if(op==Op::Tool){tool=n;stopPreview();return;}
    if(op==Op::Center){
        viewZoom=1;pan={};
        if(n&&e){viewZoom=1.65f;const auto b=surface();pan={(p.width/2.f-e->x)*b.w/p.width,(p.height/2.f-e->y)*b.h/p.height};}
        return;
    }
    if(op==Op::SetupWorld){s.mark();p.industrial=!p.industrial;if(p.industrial){p.stars=false;p.hud=true;}return;}
    if(op==Op::Device) {
        if(s.device(n)){
            inspectorPage=n==5?2:1;stopPreview();feedback.clear();tab=Materials;
            layerScroll=std::max(0,int(p.entities.size())-11);
        }
        return;
    }
    if(!e){s.say(L"请先选择一个对象",true);return;}
    if(op==Op::Parameter){beginAdjust(n);return;}
    if(op==Op::Paint) {
        if(screenSpace(*e)||!(e->shape==Shape::Box||e->shape==Shape::Ball)){
            s.say(L"材质用于世界中的方块和圆球",true);return;
        }
        s.mark();e->surface=Surface(n);feedback.clear();
        if(n) {
            constexpr unsigned defaultsRGB[]{0,0x829aba,0x33cafa,0xff7623,0x4eddea};
            e->color=defaultsRGB[n];
        } else e->shader.clear();
    }
    if(op==Op::PresetFx){s.mark();e->emitter=Emitter(n);if(n&&e->rate==0&&!e->explosive)e->rate=24;}
    if(op==Op::BodyMode||op==Op::Role) {
        if(screenSpace(*e)){s.say(L"请使用世界对象，屏幕 UI 不参与刚体模拟",true);return;}
        if(op==Op::Role&&n==1&&hasLauncher()){s.say(L"已存在弹射器，请先取消原对象的弹射器角色",true);return;}
        if(n&&e->rigid==Rigid::Off&&std::count_if(p.entities.begin(),p.entities.end(),
            [](auto& item){return item.rigid!=Rigid::Off;})>=256){s.say(L"刚体数量达到上限",true);return;}
        s.mark();
        if(op==Op::BodyMode) {
            e->rigid=Rigid(n);
            if(n!=2)e->launcher=false;
            if(!n)e->explosive=false;
        } else {
            e->launcher=n==1;e->explosive=n==2;
            if(e->launcher){e->shape=Shape::Ball;e->w=e->h=std::min(e->w,e->h);e->rigid=Rigid::Dynamic;}
            if(e->explosive&&e->rigid==Rigid::Off)e->rigid=Rigid::Dynamic;
        }
        if(e->rigid!=Rigid::Off)e->body=e->bounce=e->control=e->collider=e->pickup=e->hazard=false;
    }
    if(op==Op::Program) {
        if(!int(e->surface)){s.say(L"请先选择一种着色材质",true);return;}
        if(n==1)applyShader("");
        else if(n==2)applyShader("color * (0.85 + 0.15 * sin(time * 5 + uv.x * 8))");
        else if(auto code=prompt(window,L"HLSL   /   RGB 表达式  ·  最多 192 字节",e->shader.empty()?L"color":wide(e->shader)))
            applyShader(utf8(*code));
    }
}

void App::panelTabs() {
    const wchar_t* labels[]{L"属性",L"刚体",L"特效"};
    for(int i=0;i<3;++i) {
        Box box{1214.f+97*i,76,94,34};const bool on=i==inspectorPage;
        if(on||box.hit(mouse))c.rect(box.x,box.y,box.w,box.h,on?hex(0x2b3a54):soft,4);
        text(labels[i],box,15,on?accent:mute,Center,on);
        zone(box,Op::Inspector,i);
    }
}
void App::mixer() {
    auto* e=s.selected();if(!e)return;
    auto head=[&](float y,const wchar_t* name,const wchar_t* id){
        c.line(1216,y,1503,y,line);
        text(name,{1219,y+5,157,34},15,ink,Left,true);
        text(id,{1374,y+5,126,34},11,mute,Right,true);
    };
    auto num=[&](float x,float y,int i){
        Box r{x,y,136,34};const auto& f=specs[i];
        float value=fieldValue(*e,s.project,i);
        c.rect(x,y,136,34,r.hit(mouse)?line:dark,4);
        if(i==Roughness||i==Emission||i==Elasticity||i==DragFriction)
            c.rect(x+2,y+32,std::clamp(value/f.hi,0.f,1.f)*132,2,accent);
        text(f.label,{x+9,y,62,33},14,mute);
        text(fmt(value),{x+66,y,61,33},15,ink,Right);
        zone(r,Op::Parameter,i);
    };
    auto choice=[&](float y,Op op,int index,std::initializer_list<const wchar_t*> opts){
        int i=0;const float span=290.f/opts.size();
        for(auto str:opts){button({1218+i*span,y,span-6,33},str,op,i,false,index==i,14);++i;}
    };
    button({1218,123,284,35},wide(e->name),Op::Edit,Name);
    if(inspectorPage==1) {
        head(173,L"刚体模式",L"RIGID BODY 2D");
        choice(216,Op::BodyMode,int(e->rigid),{L"关闭",L"静态",L"动态"});
        text(e->shape==Shape::Ball?L"圆形碰撞体":L"有向矩形碰撞体",{1220,253,215,33},14,mute);
        text(std::format(L"#{:03}",e->id),{1410,253,89,33},13,accent,Right);
        num(1218,291,Mass);num(1366,291,Angular);
        num(1218,333,DragFriction);num(1366,333,Elasticity);
        head(386,L"交互角色",L"INTERACTION");
        choice(428,Op::Role,e->launcher?1:e->explosive?2:0,{L"普通",L"弹射器",L"爆炸物"});
        if(e->explosive) {
            num(1218,475,Radius);num(1366,475,Impulse);
            num(1218,517,Threshold);num(1366,517,Burst);
            text(L"碰撞速度超过阈值时触发范围冲量",{1219,559,288,30},13,mute);
        } else if(e->launcher) {
            num(1218,475,Power);
            text(L"最大拉距 100 px",{1366,475,141,34},14,mute,Center);
            text(L"拖住球体反向蓄力，松开后发射",{1219,522,280,34},14,mute);
        } else {
            text(L"沿用对象的初速度与附加重力",{1219,477,280,32},14,mute);
            text(L"静态刚体可用作地面与障碍",{1219,513,280,32},14,mute);
        }
        head(602,L"场景物理",L"WORLD");
        num(1218,647,WorldGravity);num(1366,647,Ammo);
        text(L"重力单位 px/s²     ·     弹数 0 为无限",{1219,689,281,30},13,mute);
        head(737,L"调试视图",L"DEBUG");
        button({1218,784,284,35},debugPhysics?L"隐藏轮廓与接触点    F8":L"显示轮廓与接触点    F8",Op::OverlayPhysics,0,false,debugPhysics);
        text(L"横拖数值快速调整，单击精确输入",{1218,839,288,38},14,mute);
    } else {
        head(174,L"材质",L"PIXEL SHADER");
        button({1218,219,284,36},surfaceNames[int(e->surface)],Op::Tab,Materials,false,true);
        num(1218,269,Roughness);num(1366,269,Emission);
        button({1218,319,284,33},std::format(L"表面色    #{:06X}",e->color),Op::Edit,Tint);
        head(373,L"粒子发射器",L"PARTICLES");
        for(int i=0;i<4;++i)button({1218+i*73.f,419,65,33},fxNames[i],Op::PresetFx,i,false,i==int(e->emitter),14);
        num(1218,470,Frequency);num(1366,470,Burst);
        num(1218,515,Life);num(1366,515,Spread);
        button({1218,565,284,33},std::format(L"粒子色    #{:06X}",e->particleColor),Op::Parameter,ParticleTint);
        c.circle(1253,581,7,hex(e->particleColor));
        text(L"每秒控制持续发射，爆发量控制瞬发",{1218,613,288,32},13,mute);
        text(L"寿命单位 s，散射单位 px/s",{1218,642,288,32},13,mute);
        head(696,L"着色器程序",L"HLSL");
        button({1218,745,284,35},L"编辑颜色表达式",Op::Program);
        button({1218,794,136,34},L"脉冲示例",Op::Program,2);
        button({1366,794,136,34},L"恢复默认",Op::Program,1);
        text(L"可用 color、tint、uv、time 等变量",{1218,842,287,35},13,mute);
    }
}

void App::palette() {
    auto* e=s.selected();
    const bool valid=e&&!screenSpace(*e)&&(e->shape==Shape::Box||e->shape==Shape::Ball);
    text(s.running?L"运行时只读":L"选择方块或圆球，再点击材质球应用",
         {653,693,522,31},14,mute,Right);
    for(int i=0;i<5;++i) {
        const float x=256.f+i*114;
        Box card{x,749,104,138};const bool on=valid&&int(e->surface)==i;
        c.rect(x,749,104,138,card.hit(mouse)?soft:dark,5);
        c.outline(x,749,104,138,on?accent:line,on?1.6f:1,5);
        if(i==0)c.circle(x+52,801,35,hex(0x7489a3));
        else {
            constexpr unsigned cols[]{0,0x91aacf,0x28ccff,0xff7029,0x33f1dc};
            if(!c.material(x+13,762,78,78,i,on?e->color:cols[i],true,artClock,
                           on?e->emission:1.f,on?e->roughness:.3f,on?e->shader:std::string_view{}))
                text(L"不可用",{x,769,104,60},14,orange,Center);
        }
        text(surfaceNames[i],{x+4,845,96,32},14,on?accent:ink,Center,on);
        if(!s.running)zone(card,Op::Paint,i);
    }
    c.line(832,753,832,886,line);
    text(L"像素着色器",{851,746,140,31},15,ink,Left,true);
    text(L"HLSL   /   D3D11",{1040,746,136,31},12,accent,Right,true);
    c.rect(850,782,330,36,dark,3);
    text(valid&&!e->shader.empty()?wide(e->shader):L"color",{858,782,314,35},14,good);
    if(!s.running) {
        zone({850,782,330,36},Op::Program);
        button({850,827,102,30},L"编辑代码",Op::Program,0,false,false,14);
        button({962,827,105,30},L"脉冲示例",Op::Program,2,false,false,14);
        button({1077,827,103,30},L"重置",Op::Program,1,false,false,14);
    }
    c.circle(855,875,3.5f,shaderError?orange:good);
    text(feedback.empty()?L"颜色表达式    ·    点击编辑后编译":feedback,
         {868,860,310,31},13,shaderError?orange:mute);
}

void App::clearPointer() {
    pad={};clickPending=actionPending=false;
    if(s.running&&s.game.world().aiming){
        const auto& state=s.game.world();const auto& p=s.project;
        if(auto sc=p.scene(state.sceneId)){
            const auto pt=toScreen(state.anchor,cameraCenter(*sc,p.width,p.height,state.entities),sc->zoom,p.width,p.height);
            pad.mx=pt.x;pad.my=pt.y;
        }
    }
}
void App::plot() {
    const World& w=s.game.world();
    particleLog[sampleIndex]=float(w.particles.size());
    contactLog[sampleIndex]=float(w.contacts.size());
    sampleIndex=(sampleIndex+1)%unsigned(particleLog.size());
}
void App::metrics() {
    const World* world=s.running?&s.game.world():nullptr;
    text(s.running?L"120 Hz    /    最近 160 个物理步":L"按 F5 运行，实时观察碰撞和粒子",
         {676,689,505,39},14,mute,Right);
    auto draw=[&](float x,const wchar_t* label,Color color,const auto& history,int value){
        c.rect(x,749,454,138,dark,5);
        c.circle(x+18,772,4,color);
        text(label,{x+31,753,200,37},15,ink);
        text(std::to_wstring(value),{x+340,752,96,39},21,color,Right,true);
        float top=std::max(1.f,*std::max_element(history.begin(),history.end()));
        for(int j=0;j<=3;++j)c.line(x+17,798+j*24.f,x+437,798+j*24.f,line);
        Vec2 prev{};
        for(int i=0;i<160;++i){
            const float y=870-70*history[(sampleIndex+i)%160]/top;
            const float px=x+17+420*i/159.f;
            if(i)c.line(prev.x,prev.y,px,y,color,1.7f);
            prev={px,y};
        }
    };
    draw(255,L"接触点",accent,contactLog,world?int(world->contacts.size()):0);
    draw(727,L"活跃粒子",orange,particleLog,world?int(world->particles.size()):0);
}
void App::gizmo(const Entity& e,Box b,float k) {
    if(tool==3||tab==Timeline)return;
    const float x=b.x+e.x*k,y=b.y+e.y*k;
    if(tool==1) {
        c.ring(x,y,56,orange,2);
        c.circle(x+56*std::cos(e.angle*.01745329f),y+56*std::sin(e.angle*.01745329f),5,orange);
    } else if(tool==0) {
        const auto red=hex(0xff6378),green=hex(0x61e6aa);
        c.line(x,y,x+60,y,red,2.5f);c.line(x,y,x,y-60,green,2.5f);
        const Vec2 arrowX[]{{x+67,y},{x+56,y-5},{x+56,y+5}};
        const Vec2 arrowY[]{{x,y-67},{x-5,y-56},{x+5,y-56}};
        c.fillPath(arrowX,red);c.fillPath(arrowY,green);c.circle(x,y,4,ink);
    }
}
void App::sceneTools() {
    c.rect(240,67,960,55,hex(0x1a202b));
    c.line(240,121,1200,121,line);
    text(s.running?L"游戏":L"场景",{256,73,53,41},16,ink,Left,true);
    c.line(308,81,308,108,line);
    if(s.running) {
        button({322,78,112,32},slow?L"0.25 ×":L"1.0 ×",Op::Slow,0,false,slow,14);
        button({443,78,117,32},L"重试   R",Op::Replay,0,false,false,14);
        text(s.paused?L"已暂停":L"运行中",{584,76,144,35},14,good);
        button({1006,78,175,32},L"停止并返回  Esc",Op::Stop,0,false,false,14);
    } else {
        constexpr const wchar_t* tools[]{L"移动",L"旋转",L"缩放",L"平移"};
        for(int i=0;i<4;++i) {
            Box r{321+77.f*i,78,71,32};
            bool on=tool==i;
            if(on||r.hit(mouse))c.rect(r.x,r.y,r.w,r.h,on?hex(0x2c405f):line,4);
            Color col=on?accent:mute;
            float x=r.x+15,y=94;
            if(i==0) {
                c.line(x-7,y,x+7,y,col,1.6f);c.line(x,y-7,x,y+7,col,1.6f);
                for(float d:{-1.f,1.f}) {
                    c.line(x+7*d,y,x+4*d,y-3,col);c.line(x+7*d,y,x+4*d,y+3,col);
                    c.line(x,y+7*d,x-3,y+4*d,col);c.line(x,y+7*d,x+3,y+4*d,col);
                }
            }
            if(i==1){c.ring(x,y,6,col,1.6f);c.circle(x+6,y,2.6f,col);}
            if(i==2){c.outline(x-5,y-5,10,10,col,1);c.rect(x-7,y-7,5,5,col);c.rect(x+3,y+3,5,5,col);}
            if(i==3){for(int j=0;j<4;++j)c.line(x-5+3.f*j,y-4-(j==1?3.f:0.f),x-5+3.f*j,y+4,col,2);c.line(x-9,y,x-4,y+6,col,2);}
            text(tools[i],{r.x+29,r.y,41,r.h},14,on?accent:ink);
            zone(r,Op::Tool,i);
        }
        button({647,78,82,32},grid?L"16 px":L"吸附",Op::Grid,0,false,grid,14);
        button({735,78,91,32},std::format(L"{:.0f} %",viewZoom*100),Op::Center,0,false,false,14);
        button({1006,78,175,32},L"＋  添加对象    ▾",Op::Menu,2,false,true,14);
    }
    button({842,78,149,32},L"碰撞调试   F8",Op::OverlayPhysics,0,false,debugPhysics,14);
}
} // namespace studio
