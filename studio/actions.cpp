#include "editor.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <cwctype>
#include <utility>

namespace studio {
namespace {
bool validName(std::wstring_view s) {
    return !s.empty() && s.size()<=60 && s.find_first_of(L"<>:\"/\\|?*")==s.npos &&
           s.back()!=L'.' && s.back()!=L' ' && s.front()!=L'.' &&
           std::none_of(s.begin(),s.end(),[](wchar_t ch){return ch<32;});
}
}

void App::refresh() {
    if(loaded!=s.assetRevision) {
        stage.stop();stage.load(s.project);editStage.load(s.project);loaded=s.assetRevision;
    }
}
bool App::canLeave() {
    if(!closeScript()) return false;
    if(!s.dirty || automated) return true;
    int reply=MessageBoxW(window,L"是否先保存当前项目？",L"Fuya Engine",MB_YESNOCANCEL|MB_ICONQUESTION);
    return reply==IDNO || (reply==IDYES && s.save());
}

Box App::surface() const {
    const float k=sceneFit*viewZoom;
    const float w=k*s.project.width,h=k*s.project.height;
    return {sceneArea.x+(sceneArea.w-w)*.5f+pan.x,sceneArea.y+(sceneArea.h-h)*.5f+pan.y,w,h};
}
Vec2 App::logical(Vec2 p) const {
    Box r=surface();
    return (p-Vec2{r.x,r.y})*(float(s.project.width)/r.w);
}
void App::changeSwitch(int i) {
    if(s.running) return;
    auto e=s.selected();
    if(i<Stars&&!e) return;
    s.mark();
    if(i==Overlay) {if(!e->parent&&!std::any_of(s.project.entities.begin(),s.project.entities.end(),[e](auto& t){return t.parent==e->id;}))e->ui=!e->ui;return;}
    if(i==ResetScore) {e->resetRun=!e->resetRun;return;}
    if(i==Cinematic){s.project.industrial=false;s.project.cinematic=!s.project.cinematic;if(s.project.cinematic)s.project.stars=true;return;}
    if(i==Follow){s.project.follow=!s.project.follow;return;}
    if(i==Hud) {s.project.hud=!s.project.hud;return;}
    if(i==Stars){s.project.industrial=false;s.project.stars=!s.project.stars;return;}
    if(i==Control) {
        e->control=!e->control;
        if(e->control){e->collider=true;e->pickup=e->hazard=false;}
    }
    if(i==Body) e->body=!e->body;
    if(i==Bounce) {e->bounce=!e->bounce;if(e->bounce)e->body=true;}
    if(i==Show) e->visible=!e->visible;
    if(i==Collider) e->collider=!e->collider;
    if(i==Pickup) {
        e->pickup=!e->pickup;
        if(e->pickup) {e->collider=true;e->hazard=e->control=false;}
    }
    if(i==Hazard) {
        e->hazard=!e->hazard;
        if(e->hazard) {e->collider=true;e->pickup=e->control=false;}
    }
}
void App::edit(int i) {
    if(s.running) return;
    auto e=s.selected();auto& p=s.project;
    if(i<Title&&!e) return;
    const wchar_t* names[]={L"对象名称",L"中心 X",L"中心 Y",L"宽度",L"高度",L"旋转角度",L"移动速度",
        L"重力加速度",L"速度 X",L"速度 Y",L"文本内容",L"颜色 #RRGGBB",L"动画幅度（像素、度或百分比）",L"周期（0.1 至 120 秒）",L"游戏标题",L"目标分数（0 为不限）",
        L"初始生命（0 为不限）",L"背景 #RRGGBB",L"镜头放大倍数（1 至 4）",L"镜头中心 X",L"镜头中心 Y"};
    float* number=nullptr;
    if(i>=X && i<=VY) {
        float* options[]={&e->x,&e->y,&e->w,&e->h,&e->angle,&e->speed,&e->gravity,&e->vx,&e->vy};
        number=options[i-X];
    }
    if(i==Amount)number=&e->amount;
    if(i==Period)number=&e->period;
    if(i==Zoom)number=&p.zoom;
    if(i==CenterX)number=&p.camX;
    if(i==CenterY)number=&p.camY;
    std::wstring value;
    if(number) value=std::format(L"{:.2f}",*number);
    if(i==Goal||i==Lives)value=std::to_wstring(i==Goal?p.goal:p.lives);
    if(i==Name||i==Title||i==Text)value=wide(i==Title?p.title:(i==Name?e->name:e->text));
    if(i==Tint||i==Back)value=std::format(L"#{:06X}",i==Tint?e->color:p.background);
    auto entered=prompt(window,names[i],value);
    if(!entered||*entered==value) return;
    value=*entered;
    if(i==Name||i==Title||i==Text) {
        if((value.empty()&&i!=Text)||value.size()>(i==Text?320:60)) {s.say(L"名称限 1–60 字，文本限 320 字",true);return;}
        s.mark();(i==Title?p.title:(i==Name?e->name:e->text))=utf8(value);return;
    }
    if(i==Tint||i==Back) {
        if(value.starts_with(L'#')) value.erase(value.begin());
        if(value.size()!=6||!std::all_of(value.begin(),value.end(),[](auto ch){return iswxdigit(ch)!=0;})){
            s.say(L"请使用六位十六进制颜色，例如 #24D3BB",true);return;
        }
        s.mark(); (i==Tint?e->color:p.background)=unsigned(std::stoul(value,nullptr,16));return;
    }
    wchar_t* end{};
    const auto f=std::wcstof(value.c_str(),&end);
    if(!end||end==value.c_str()||*end||!std::isfinite(f)||std::abs(f)>65535||
       ((i==Width||i==Height)&&f<1)||((i==Goal||i==Lives||i==Speed)&&f<0)||
       ((i==Goal||i==Lives)&&std::trunc(f)!=f)) {
        s.say(L"请输入有效数值。宽高至少为 1，分数和生命使用非负整数",true);return;
    }
    if((i==Zoom&&(f<1||f>4))||(i==Amount&&std::abs(f)>3600)||(i==Period&&(f<.1f||f>120))) {
        s.say(L"镜头范围 1–4 倍，动画幅度不超过 3600，周期 0.1–120 秒",true);return;
    }
    s.mark();
    if(number&&i>=X&&i<=Angle){
        Entity copy=*e;
        float* fields[]{&copy.x,&copy.y,&copy.w,&copy.h,&copy.angle};
        *fields[i-X]=f;s.transform(e->id,copy.x,copy.y,copy.w,copy.h,copy.angle);
    } else if(number)*number=f;else (i==Goal?p.goal:p.lives)=int(f);
    if(i==Goal||i==Lives)p.hud=true;
    if(i==Period)stopPreview();
}

void App::stopPreview() {record=preview=scrub=false;previewAt=0;}
void App::seek(float x) {
    auto* e=s.selected();
    if(!e||s.running)return;
    preview=false;
    previewAt=e->period*std::clamp((x-493.f)/666.f,0.f,1.f);
    if(e->motion==Motion::Keys) {
        float best=8.f;
        for(auto& key:e->keys) {
            float distance=std::abs(493+key.t*666-x);
            if(distance<best){best=distance;previewAt=e->period*key.t;}
        }
    }
    stale=true;
}
void App::sceneChanged() {
    openPrefab3D=false;prefabFocus=0;
    group3D.clear();routeNodes.clear();pathMode=ringMode=openSet=marquee=false;editPages.reset();cachedFoliage.reset();
    if(lastScene3D!=s.project.sceneId||!s.project.space.find(object3D)||s.selection)object3D=0;
    drag3D=0;
    if(s.project.space.enabled&&lastScene3D!=s.project.sceneId)resetOrbit();
    layerScroll=0;stopPreview();drag=false;extras.clear();collapsed.clear();treeQuery.clear();record=false;
    pan={};viewZoom=1;tool=axis=0;feedback.clear();
    auto scenes=s.orderedScenes();
    int index=0;
    for(auto* sc:scenes){if(sc->sceneId==s.project.sceneId)break;++index;}
    sceneScroll=std::clamp(sceneScroll,std::max(0,index-4),index);
}
void App::jumpList(int field) {
    auto& p=s.project;
    auto* e=s.selected();
    if(field==2&&(!e||e->shape!=Shape::Button))return;
    int& dest=field==0?p.onWin:field==1?p.onLose:e->target;
    auto scenes=s.orderedScenes();
    int next=dest;
    if(automated) next=scenes.back()->sceneId;
    else {
        HMENU menu=CreatePopupMenu();
        if(!menu) return;
        AppendMenuW(menu,MF_STRING|(!dest?MF_CHECKED:0),1,L"无跳转");
        int item=2;
        for(auto* scene:scenes){
            auto label=std::format(L"{:02}    {}",scene->sceneId,wide(scene->sceneName));
            AppendMenuW(menu,MF_STRING|(scene->sceneId==dest?MF_CHECKED:0),item++,label.c_str());
        }
        POINT pt{};GetCursorPos(&pt);
        const int picked=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,pt.x,pt.y,0,window,nullptr);
        DestroyMenu(menu);
        if(!picked)return;
        next=picked==1?0:scenes.at(picked-2)->sceneId;
    }
    if(next!=dest){s.mark();dest=next;}
}
void App::play(bool restart) {
    stopPreview();pad={};clickPending=actionPending=gameHeld=false;extras.clear();
    stage.stop();
    if(s.running&&!restart){s.stop();revealPanel(SceneView);gameInput=false;}
    else if(validatePrograms()) {
        particleLog={};contactLog={};sampleIndex=0;
        s.play(playHere);
        if(s.running){revealPanel(GameView);gameInput=true;}else revealPanel(Console);
        if(s.running&&s.project.space.adventure)s.say(L"WASD 移动    右键 / QE 镜头    J / 左键 连击    K 闪避    F 交互    Shift 疾跑");
        else if(s.running&&s.project.space.enabled)s.say(L"WASD 移动  ·  空格跳跃    P 暂停    Esc 停止");
        if(s.running&&s.project.industrial)s.say(L"拖住蓝色能量球向左下方拉，松手发射    ·    空格回收    ·    P 暂停    ·    F8 物理调试");
    }
}
void App::go(Op op,int n) {
    stale=true;
    if(op==Op::Tab)revealPanel(n);
    if(op==Op::OverlayPhysics||op==Op::OneFrame||op==Op::Slow||op==Op::Replay||op==Op::Menu) {
        instrument(op,n);return;
    }
    if(s.running && op!=Op::Pause && op!=Op::Stop && op!=Op::Play && op!=Op::Export &&
       op!=Op::Folder && op!=Op::BuildFolder && op!=Op::Save && op!=Op::EditScript &&
       op!=Op::Help && op!=Op::Prev && op!=Op::Next && op!=Op::Music && op!=Op::Tab && op!=Op::PickAsset && op!=Op::Bind) {
        s.say(L"停止试玩后可修改场景。双击 Lua 脚本可在试玩中热更新。",true);return;
    }
    auto& p=s.project;auto e=s.selected();
    if(!s.running&&p.space.enabled&&object3D&&(op==Op::Duplicate||op==Op::Delete||op==Op::Up||
        op==Op::Down||op==Op::Center||(op==Op::Edit&&n==Name))){spaceOp(op);return;}
    if(op==Op::Select||op==Op::Create||op==Op::PlacePrefab)object3D=0;
    switch(op) {
    case Op::SummitGame:case Op::FrostGame:case Op::WildsGame:case Op::TidesGame:case Op::HorizonGame:case Op::FrontierGame:case Op::Dawn:case Op::Highlands:case Op::Ruins:case Op::EmptyQuest:case Op::NewSpace:case Op::Island:case Op::New:case Op::Example:case Op::Classic:case Op::Reactor:{
        if(!canLeave()) break;
        const std::wstring prefix=op==Op::SummitGame?L"岩冠之境":op==Op::FrostGame?L"霜岭遗境":op==Op::WildsGame?L"曙光边境":op==Op::TidesGame?L"潮汐之境":op==Op::HorizonGame?L"苍岚远境":op==Op::FrontierGame?L"雾海行纪":op==Op::Dawn?L"逐光之誓":op==Op::Highlands?L"长风谷":op==Op::Ruins?L"风塔遗迹":op==Op::EmptyQuest?L"我的冒险":op==Op::NewSpace?L"我的3D游戏":op==Op::Island?L"云端回路":op==Op::New?L"我的游戏":op==Op::Classic?L"星海拾光":op==Op::Reactor?L"裂核行动":L"星潮信使";
        int seq=1;
        while(fs::exists(projects/(prefix+std::to_wstring(seq)))) ++seq;
        auto name=automated ? std::optional<std::wstring>{L"拾星"} : prompt(window,L"新建项目  ·  游戏名称",prefix+std::to_wstring(seq));
        if(!name) break;
        if(!validName(*name)) {s.say(L"请输入可用的 Windows 文件夹名，最多 60 个字符",true);break;}
        const auto dir=projects/ *name;
        auto file=dir/(*name+L".fuya");
        if((op==Op::SummitGame||op==Op::FrostGame||op==Op::WildsGame||op==Op::TidesGame||op==Op::HorizonGame||op==Op::FrontierGame||op==Op::Dawn||op==Op::Highlands||op==Op::Ruins||op==Op::EmptyQuest)?s.ruins(file,op==Op::EmptyQuest,op==Op::Highlands,op==Op::Dawn,op==Op::FrontierGame,op==Op::HorizonGame,op==Op::TidesGame,op==Op::WildsGame,op==Op::FrostGame,op==Op::SummitGame):(op==Op::Island||op==Op::NewSpace)?s.skyway(file,op==Op::NewSpace):op==Op::Reactor?s.demolition(file):op==Op::Example?s.adventure(file):s.fresh(file,op==Op::Classic)) {
            defaults();
        }
        break;
    }
    case Op::Open: {
        auto file=choose(window,true,projects);
        if(!file.empty()&&canLeave()&&s.open(file)){
            defaults();
        }
        break;
    }
    case Op::Save:s.save();break;
    case Op::Export:
        if(closeScript()&&validatePrograms()&&!s.build(home/L"FuyaPlayer.exe"))revealPanel(Console);
        break;
    case Op::BuildFolder:if(!s.exported.empty())reveal(window,s.exported.parent_path());break;
    case Op::Folder:reveal(window,s.document.parent_path());break;
    case Op::Help:help(window);break;
    case Op::Play:playHere=false;play(false);break;
    case Op::PlayHere:playHere=true;play(false);break;
    case Op::Tab:
        if(tab!=n)stopPreview();tab=n;break;
    case Op::Camera:cameraTab=n!=0;break;
    case Op::SceneSelect:if(s.selectScene(n))sceneChanged();break;
    case Op::AddScene:case Op::SceneCopy:case Op::SceneRename:{
        auto label=op==Op::SceneCopy?wide(p.sceneName)+L" 副本":op==Op::SceneRename?wide(p.sceneName):
            L"场景 "+std::to_wstring(p.scenes.size()+2);
        auto reply=automated?std::optional<std::wstring>{label}:prompt(window,
            op==Op::SceneRename?L"重命名场景":op==Op::SceneCopy?L"复制场景":L"新建场景",label);
        if(!reply)break;
        if(reply->empty()||reply->size()>60){s.say(L"场景名称限 1–60 个字符",true);break;}
        auto value=utf8(*reply);
        if(op==Op::SceneRename){
            if(std::any_of(p.scenes.begin(),p.scenes.end(),[&](auto& a){return a.sceneName==value;}))
                s.say(L"场景名称重复",true);
            else if(p.sceneName!=value){s.mark();p.sceneName=value;}
        } else if(s.addScene(value,op==Op::SceneCopy))sceneChanged();
        break;
    }
    case Op::Entry:
        if(p.entry!=p.sceneId){s.mark();p.entry=p.sceneId;}
        s.say(L"游戏将从「"+wide(p.sceneName)+L"」启动");break;
    case Op::SceneRemove:
        if(s.removeScene())sceneChanged();
        break;
    case Op::Destination:jumpList(n);break;
    case Op::MakePrefab:{
        if(!e){s.say(L"先选一个场景对象",true);break;}
        auto reply=automated?std::optional<std::wstring>{wide(e->name)}:prompt(window,L"保存为预制体",wide(e->name));
        if(reply&&s.makePrefab(utf8(*reply)))prefabScroll=std::max(0,int(p.prefabs.size())-5);
        break;
    }
    case Op::PlacePrefab:stopPreview();s.placePrefab(n);break;
    case Op::Detach:if(e&&e->prefab){s.mark();e->prefab=0;s.say(L"已解除实例关联");}break;
    case Op::SyncPrefab:s.syncPrefab();break;
    case Op::RevertPrefab:stopPreview();s.syncPrefab(true);break;
    case Op::RemovePrefab:s.removePrefab(n);break;
    case Op::MotionType:if(e&&int(e->motion)!=n){
        s.mark();stopPreview();e->motion=Motion(n);
        constexpr float values[]{0,14,360,13,60,0};
        e->amount=values[n];e->period=2;e->keys.clear();
        if(e->motion==Motion::Keys) {
            e->keys={{0},{1}};
            s.say(L"在时间轴上点选时间后，拖动画布上的对象即可记录关键帧。Ctrl+Z 可撤销。");
        }
    }break;
    case Op::KeyValue:if(e&&e->motion==Motion::Keys) {
        preview=false;
        Keyframe frame=sampleKeys(e->keys,std::clamp(previewAt/e->period,0.f,1.f));
        if(n>=0&&n<4) {
            float* slots[]={&frame.dx,&frame.dy,&frame.angle,&frame.scale};
            const wchar_t* names[]={L"相对 X",L"相对 Y",L"相对旋转角度",L"相对缩放（0.05–10）"};
            auto value=prompt(window,names[n],std::format(L"{:.2f}",*slots[n]));
            if(!value)break;
            wchar_t* end{};
            float v=std::wcstof(value->c_str(),&end);
            if(!end||end==value->c_str()||*end||!std::isfinite(v)){s.say(L"请输入有效数字",true);break;}
            *slots[n]=v;
        }
        s.keyframe(frame,n==5);
    }break;
    case Op::Preview:preview=!preview;break;
    case Op::Rewind:stopPreview();break;
    case Op::Seek:scrub=true;seek(mouse.x);break;
    case Op::Pause:if(s.running){s.paused=!s.paused;stage.stop();clearPointer();
        s.say(s.paused?L"模拟暂停，按 F10 单步前进":L"模拟中    ·    P 暂停    ·    F8 调试    ·    F10 单步");}break;
    case Op::Stop:if(s.running)play(false);break;
    case Op::Undo:s.undo();sceneChanged();break;
    case Op::Redo:s.undo(true);sceneChanged();break;
    case Op::Select:extras.clear();stopPreview();s.selection=n;feedback.clear();break;
    case Op::Delete:stopPreview();s.remove();break;
    case Op::Up:s.order(-1);break;
    case Op::Down:s.order(1);break;
    case Op::Duplicate:stopPreview();s.duplicate();break;
    case Op::Create:stopPreview();inspectorPage=0;s.create(Shape(n));break;
    case Op::Visible:if(auto obj=p.find(n)){s.mark();obj->visible=!obj->visible;}break;
    case Op::Choose:if(e) {
        if(e->launcher){s.say(L"需先取消弹射器角色",true);break;}
        s.mark();e->shape=Shape((int(e->shape)+1)%(e->rigid==Rigid::Off?10:8));
        e->target=0;e->resetRun=false;
        if(e->shape==Shape::Button&&e->text.empty())e->text="开始游戏";
        if(e->shape==Shape::Label&&e->text.empty())e->text="Fuya";
    } break;
    case Op::Edit:edit(n);break;
    case Op::Toggle:changeSwitch(n);break;
    case Op::Color:if(e){s.mark();e->color=unsigned(n);}break;
    case Op::Grid:grid=!grid;break;
    case Op::Import:{
        auto file=choose(window,false,s.document.parent_path());
        if(!file.empty() && s.addResource(file)) {
            assetIndex=int(p.assets.size())-1;
            assetScroll=std::max(0,assetIndex-5);
        }
        break;
    }
    case Op::PickAsset:case Op::Bind:if(n>=0&&n<int(p.assets.size())) {
        assetIndex=n;
        if(!s.running&&op==Op::Bind){
            if(p.space.enabled&&p.assets[n].kind==Kind::Mesh){asset3D=p.assets[n].name;spaceAdd(8);}
            else s.bind(p.assets[n].name);
        }
        if(p.assets[n].kind==Kind::Audio) stage.play(p.assets[n].name);
    }break;
    case Op::Unbind:if(e){s.mark();(n==0?e->image:n==1?e->sound:e->script).clear();}break;
    case Op::Music:if(e&&!e->sound.empty())stage.play(e->sound);break;
    case Op::NewScript:
        if(closeScript()&&s.newScript()) {
            assetIndex=int(p.assets.size())-1;assetScroll=std::max(0,assetIndex-5);openScript(assetIndex);
        }break;
    case Op::EditScript:{
        if(n==-2 && assetIndex>=0) n=assetIndex;
        if(n<0&&e) for(int i=0;i<int(p.assets.size());++i) if(p.assets[i].name==e->script) n=i;
        if(n<0&&assetIndex>=0) n=assetIndex;
        if(n>=0 && n<int(p.assets.size()) && p.assets[n].kind==Kind::Lua) openScript(n);
        else s.say(L"先点击脚本卡片，或为当前对象新建脚本",true);
        break;
    }
    case Op::RemoveAsset:
        if(assetIndex>=0 && closeScript() && s.removeResource(assetIndex)) assetIndex=-1;
        else if(assetIndex<0)s.say(L"先选择一个资源",true);
        break;
    case Op::Prev:case Op::Next:
        if(n==1) layerScroll+=op==Op::Next?1:-1;
        else if(n==2) sceneScroll+=op==Op::Next?1:-1;
        else if(n==3) prefabScroll+=op==Op::Next?1:-1;
        else assetScroll+=op==Op::Next?1:-1;
        break;
    default:instrument(op,n);break;
    }
    if(op==Op::Create||op==Op::Duplicate||op==Op::PlacePrefab) layerScroll=std::max(0,int(p.entities.size())-11);
    refresh();
}

void App::tick() {
    auto before=Clock::now();
    Pad event=pad;pad.lookX=pad.lookY=0;
    if(clickPending){event.mx=clickAt.x;event.my=clickAt.y;}
    event.click|=clickPending;event.action|=actionPending;
    clickPending=actionPending=false;
    const auto& w=s.game.world();
    int oldScene=w.sceneId,shots=w.shots,blasts=w.detonations;
    if(s.step(event)) {
        auto profile=s.game.profile();current.script+=profile.scriptMs;current.physics+=profile.physicsMs;current.calls+=int(profile.luaCalls);
        const auto& next=s.game.world();
        if(oldScene!=next.sceneId){if(auto sc=s.project.scene(next.sceneId))log("进入场景    "+sc->sceneName);clearPointer();}
        else if(next.detonations>blasts)log(std::format("物理    引爆 {} 个目标，当前 {} 个粒子",next.detonations-blasts,next.particles.size()));
        else if(next.shots>shots)log(std::format("弹射    第 {} 发已发射",next.shots));
        plot();
        if(!automated)for(const auto& name:s.game.world().sounds)stage.play(name);
        stale=true;
    }
    current.logic+=ms(before);++current.steps;
}
} // namespace studio
