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
        stage.stop();stage.load(s.project);loaded=s.assetRevision;
    }
}
bool App::canLeave() {
    if(!closeScript()) return false;
    if(!s.dirty || automated) return true;
    int reply=MessageBoxW(window,L"是否先保存当前项目？",L"Fuya Engine",MB_YESNOCANCEL|MB_ICONQUESTION);
    return reply==IDNO || (reply==IDYES && s.save());
}

Box App::surface() const {
    const float k=std::min(930.f/s.project.width,544.f/s.project.height);
    const float w=k*s.project.width,h=k*s.project.height;
    return {720-w*.5f,401-h*.5f,w,h};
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
    if(i==Hud) {s.project.hud=!s.project.hud;return;}
    if(i==Stars){s.project.stars=!s.project.stars;return;}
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
        L"重力加速度",L"速度 X",L"速度 Y",L"文本内容",L"颜色 #RRGGBB",L"游戏标题",L"目标分数（0 为不限）",
        L"初始生命（0 为不限）",L"背景 #RRGGBB"};
    float* number=nullptr;
    if(i>=X && i<=VY) {
        float* options[]={&e->x,&e->y,&e->w,&e->h,&e->angle,&e->speed,&e->gravity,&e->vx,&e->vy};
        number=options[i-X];
    }
    std::wstring value;
    if(number) value=std::format(L"{:.2f}",*number);
    if(i==Goal||i==Lives)value=std::to_wstring(i==Goal?p.goal:p.lives);
    if(i==Name||i==Title||i==Text)value=wide(i==Title?p.title:(i==Name?e->name:e->text));
    if(i==Tint||i==Back)value=std::format(L"#{:06X}",i==Tint?e->color:p.background);
    auto entered=prompt(window,names[i],value);
    if(!entered||*entered==value) return;
    value=*entered;
    if(i==Name||i==Title||i==Text) {
        if(value.empty()||value.size()>(i==Text?320:60)) {s.say(L"名称限 1–60 字，文本限 320 字",true);return;}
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
    s.mark();
    if(number) *number=f; else (i==Goal?p.goal:p.lives)=int(f);
    if(i==Goal||i==Lives)p.hud=true;
}

void App::play(bool restart) {
    pad={};
    stage.stop();
    if(s.running&&!restart)s.stop();
    else s.play();
}
void App::go(Op op,int n) {
    stale=true;
    if(s.running && op!=Op::Pause && op!=Op::Stop && op!=Op::Play && op!=Op::Export &&
       op!=Op::Folder && op!=Op::BuildFolder && op!=Op::Save && op!=Op::EditScript &&
       op!=Op::Help && op!=Op::Prev && op!=Op::Next && op!=Op::Music && op!=Op::PickAsset && op!=Op::Bind) {
        s.say(L"停止试玩后可修改场景。双击 Lua 脚本可在试玩中热更新。",true);return;
    }
    auto& p=s.project;auto e=s.selected();
    switch(op) {
    case Op::New:case Op::Example:{
        if(!canLeave()) break;
        const std::wstring prefix=op==Op::New?L"我的游戏":L"星海拾光";
        int seq=1;
        while(fs::exists(projects/(prefix+std::to_wstring(seq)))) ++seq;
        auto name=automated ? std::optional<std::wstring>{L"拾星"} : prompt(window,L"新建项目  ·  游戏名称",prefix+std::to_wstring(seq));
        if(!name) break;
        if(!validName(*name)) {s.say(L"请输入可用的 Windows 文件夹名，最多 60 个字符",true);break;}
        const auto dir=projects/ *name;
        if(s.fresh(dir/(*name+L".fuya"),op==Op::Example)) layerScroll=assetScroll=0,assetIndex=-1;
        break;
    }
    case Op::Open: {
        auto file=choose(window,true,projects);
        if(!file.empty()&&canLeave()&&s.open(file)) layerScroll=assetScroll=0,assetIndex=-1;
        break;
    }
    case Op::Save:s.save();break;
    case Op::Export:if(closeScript())s.build(home/L"FuyaPlayer.exe");break;
    case Op::BuildFolder:if(!s.exported.empty())reveal(window,s.exported.parent_path());break;
    case Op::Folder:reveal(window,s.document.parent_path());break;
    case Op::Help:help(window);break;
    case Op::Play:play(false);break;
    case Op::Pause:if(s.running){s.paused=!s.paused;stage.stop();pad={};}break;
    case Op::Stop:if(s.running)play(false);break;
    case Op::Undo:s.undo();break;
    case Op::Redo:s.undo(true);break;
    case Op::Select:s.selection=n;break;
    case Op::Delete:s.remove();break;
    case Op::Up:s.order(-1);break;
    case Op::Down:s.order(1);break;
    case Op::Duplicate:s.duplicate();break;
    case Op::Create:s.create(Shape(n));break;
    case Op::Visible:if(auto obj=p.find(n)){s.mark();obj->visible=!obj->visible;}break;
    case Op::Choose:if(e) {
        s.mark();e->shape=Shape((int(e->shape)+1)%8);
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
        if(!s.running&&op==Op::Bind) s.bind(p.assets[n].name);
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
        else assetScroll+=op==Op::Next?1:-1;
        break;
    default:break;
    }
    if(op==Op::Create||op==Op::Duplicate) layerScroll=std::max(0,int(p.entities.size())-11);
    refresh();
}

void App::click(Vec2 p,bool twice) {
    mouse=p;
    for(auto it=hot.rbegin();it!=hot.rend();++it) if(it->box.hit(p)) {
        const auto h=*it;
        if(twice && h.op==Op::PickAsset && h.arg>=0&&h.arg<int(s.project.assets.size()) &&
           s.project.assets[h.arg].kind==Kind::Lua) go(Op::EditScript,h.arg);
        else if(twice && h.op==Op::Select) go(Op::Edit,Name);
        else go(h.op,h.arg);
        return;
    }
    if(!surface().hit(p)) return;
    const Vec2 v=logical(p);
    if(s.running) {
        pad.mx=v.x;pad.my=v.y;pad.click=true;
        if(s.game.world().phase!=Phase::Playing) play(true);
        return;
    }
    resize=false;drag=false;moved=false;
    if(auto e=s.selected();e&&e->visible&&length(v-Vec2{e->x+e->w/2,e->y+e->h/2})<12)
        resize=true;
    if(!resize) {
        s.selection=0;
        auto& list=s.project.entities;
        for(auto it=list.rbegin();it!=list.rend();++it) {
            if(!it->visible)continue;
            Vec2 r=v-Vec2{it->x,it->y};
            const float rad=it->angle*.01745329252f;
            const float cs=std::cos(rad),sn=std::sin(rad);
            if(std::abs(cs*r.x+sn*r.y)<=it->w*.5f+3&&std::abs(cs*r.y-sn*r.x)<=it->h*.5f+3) {
                s.selection=it->id;
                int i=int(&*it-list.data());
                layerScroll=std::clamp(layerScroll,std::max(0,i-10),i);
                break;
            }
        }
    }
    if(auto e=s.selected()) {
        start=v;base=resize?Vec2{e->w,e->h}:Vec2{e->x,e->y};
        drag=true;
    }
}
void App::move(Vec2 p) {
    mouse=p;stale=true;
    const Vec2 v=logical(p);
    pad.mx=v.x;pad.my=v.y;
    if(s.running||!drag||!s.selected())return;
    const auto delta=v-start;
    if(!moved&&length(delta)<1) return;
    if(!moved){s.mark();moved=true;}
    auto e=s.selected();
    auto snap=[&](float n){return grid?std::round(n/16)*16:std::round(n);};
    if(resize) {
        e->w=std::clamp(snap(base.x+2*delta.x),6.f,2000.f);
        e->h=std::clamp(snap(base.y+2*delta.y),6.f,2000.f);
    } else {
        e->x=std::clamp(snap(base.x+delta.x),0.f,float(s.project.width));
        e->y=std::clamp(snap(base.y+delta.y),0.f,float(s.project.height));
    }
}
void App::wheel(int delta) {
    if(mouse.x<240)layerScroll-=delta;
    else if(mouse.y>675)assetScroll-=delta;
    stale=true;
}
void App::key(unsigned v,bool down,bool repeat) {
    stale=true;
    if(s.running) {
        if(v=='W'||v==VK_UP)pad.up=down;
        if(v=='S'||v==VK_DOWN)pad.down=down;
        if(v=='A'||v==VK_LEFT)pad.left=down;
        if(v=='D'||v==VK_RIGHT)pad.right=down;
        if(v==VK_SPACE) pad.action=down;
    }
    if(!down)return;
    if(!repeat){
        if(v==VK_F5){go(Op::Play);return;}
        if(v==VK_F1){go(Op::Help);return;}
        if(v==VK_ESCAPE){go(Op::Stop);return;}
        if(GetKeyState(VK_CONTROL)<0){
            switch(v){
            case 'S':go(Op::Save);return;
            case 'B':go(Op::Export);return;
            case 'Z':go(Op::Undo);return;
            case 'Y':go(Op::Redo);return;
            case 'N':go(Op::New);return;
            case 'O':go(Op::Open);return;
            case 'D':go(Op::Duplicate);return;
            }
        }
        if(s.running) {
            if(v=='P')go(Op::Pause);
            if(v=='R')play(true);
            return;
        }
        if(v==VK_DELETE)go(Op::Delete);
        if(v==VK_F2)go(Op::Edit,Name);
    }
    if(!s.running&&s.selected()&&v>=VK_LEFT&&v<=VK_DOWN){
        if(!repeat)s.mark();
        s.move(Vec2{float(v==VK_RIGHT)-float(v==VK_LEFT),float(v==VK_DOWN)-float(v==VK_UP)}
               *(GetKeyState(VK_SHIFT)<0?10.f:1.f));
    }
}
void App::tick() {
    if(s.step(pad)) {
        for(const auto& name:s.game.world().sounds)stage.play(name);
        stale=true;
    }
}
} // namespace studio
