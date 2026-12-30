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
    sculpt=sculptStroke=false;previewPose8=-1;navDebug=false;object3D=0;lastScene3D=-1;asset3D.clear();refreshTools();
    auto& p=s.project;
    tab=Resources;library={};extras.clear();
    inspectorPage=p.industrial?1:0;cameraTab=false;
    sceneScroll=prefabScroll=assetScroll=0;assetIndex=-1;
    openPrefab3D=false;prefabFocus=0;
    debugPhysics=slow=false;
    if(p.industrial)for(auto& item:p.entities)if(item.explosive){s.selection=item.id;break;}
    sceneChanged();
    if(p.space.enabled&&!s.selection)for(auto& o:p.space.objects)
        if(o.visible&&o.role==Role3D::Player){select3D(o.id);break;}
}

void App::setView(float z,Vec2 at) {
    const Vec2 mid{sceneArea.x+sceneArea.w*.5f,sceneArea.y+sceneArea.h*.5f};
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
        item(L"新建空白 2D 项目\tCtrl+N",Op::New);item(L"打开项目\tCtrl+O",Op::Open);
        item(L"保存\tCtrl+S",Op::Save);item(L"打开项目目录",Op::Folder);sep();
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
        if(s.game.logicPaused()){
            s.game.resumeLogic(true);s.paused=false;tick();return;
        }
        s.paused=false;tick();s.paused=true;
        s.say(L"已前进 1 步（1/120 秒）");return;
    }
    if(s.running)return;
    if(op==Op::Inspector){inspectorPage=n;return;}
    if(op==Op::Tool){sculpt=false;tool=n;stopPreview();return;}
    if(op==Op::Center){
        viewZoom=1;pan={};
        if(n&&e){viewZoom=1.65f;const auto b=surface();pan={(p.width/2.f-e->x)*b.w/p.width,(p.height/2.f-e->y)*b.h/p.height};}
        return;
    }
    if(op==Op::SetupWorld){s.mark();p.industrial=!p.industrial;if(p.industrial){p.stars=false;p.hud=true;}return;}
    if(op==Op::Device) {
        if(s.device(n)){
            inspectorPage=n==5?2:1;stopPreview();feedback.clear();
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
            if(e->launcher){e->shape=Shape::Ball;const auto d=std::min(e->w,e->h);s.transform(e->id,e->x,e->y,d,d,e->angle);e->rigid=Rigid::Dynamic;}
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

void App::clearPointer() {
    pad={};gameHeld=clickPending=actionPending=false;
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
} // namespace studio
