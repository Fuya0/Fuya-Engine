#include "session.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <numbers>
#include <stdexcept>

namespace studio {
std::wstring wide(std::string_view s) {
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    std::wstring t(n,0);
    if(n) MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),t.data(),n);
    return t;
}
std::string utf8(std::wstring_view s) {
    int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    std::string t(n,0);
    if(n) WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),t.data(),n,nullptr,nullptr);
    return t;
}
std::wstring kindName(Shape s) {
    static constexpr const wchar_t* names[]={L"方块",L"圆球",L"星星",L"飞船",L"文字",L"图片",L"宝石",L"刺球"};
    return names[int(s)];
}
std::string readScript(const fs::path& path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    const auto size=in.tellg();
    if(size<0 || size>1048576) throw std::runtime_error("Cannot read Lua file (limit 1 MiB)");
    std::string data(static_cast<size_t>(size),0);
    in.seekg(0);
    if(!in.read(data.data(),size)) throw std::runtime_error("Incomplete script file");
    return data;
}
namespace {
bool writeText(const fs::path& path,std::string_view source) {
    auto tmp=path;
    tmp+=L".tmp-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    HANDLE f=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (f==INVALID_HANDLE_VALUE) return false;
    DWORD n=0;
    bool ok=WriteFile(f,source.data(),DWORD(source.size()),&n,nullptr) && n==source.size() && FlushFileBuffers(f);
    CloseHandle(f);
    if(ok && MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(tmp.c_str());
    return false;
}
auto stamp(const fs::path& path) {
    std::error_code ec;
    auto t=fs::last_write_time(path,ec);
    return std::pair{t,fs::file_size(path,ec)};
}

// A very short, non-musical pickup effect. Store it as a normal PCM asset.
std::string blip() {
    std::string wav="RIFF";
    const auto put=[&](unsigned x,int n) {
        for(int i=0;i<n;++i) wav.push_back(char((x>>(i*8))&255));
    };
    constexpr int count=3800;
    put(36+count*2,4); wav+="WAVEfmt ";put(16,4);put(1,2);put(1,2);
    put(24000,4);put(48000,4);put(2,2);put(16,2);wav+="data";put(count*2,4);
    for(int i=0;i<count;++i) {
        const double t=i/24000.;
        const double envelope=std::min(t*800.,1.)*std::exp(-t*38);
        const int v=int(10800*envelope*std::sin(2*std::numbers::pi*t*(590+2850*t)));
        put(unsigned(v),2);
    }
    return wav;
}
}

bool Session::say(std::wstring s,bool error) {message=std::move(s);failed=error;return !error;}
Snapshot Session::snapshot() const {
    const auto& p=project;
    return {p.title,p.background,p.goal,p.lives,selection,p.stars,p.hud,p.entities};
}
void Session::mark() {
    past_.push_back(snapshot());
    if(past_.size()>64) past_.pop_front();
    future_.clear();
    dirty=true;
}

void Session::undo(bool redo) {
    if(running) return;
    auto& from=redo?future_:past_;
    if(from.empty()) return;
    (redo?past_:future_).push_back(snapshot());
    auto& state=from.back();
    project.entities=std::move(state.entities);
    project.title=state.title;project.background=state.color;project.goal=state.goal;
    project.lives=state.lives;project.stars=state.stars;project.hud=state.hud;
    selection=state.selection;
    from.pop_back();
    dirty=true;
    say(redo?L"已重做":L"已撤销");
}
int Session::nextId() const {
    int id=1;
    while(std::any_of(project.entities.begin(),project.entities.end(),
                      [&](const Entity& e){return id==e.id;})) ++id;
    return id;
}
void Session::create(Shape shape) {
    if(running) return;
    mark();
    Entity e;
    e.shape=shape;e.id=nextId();e.name=utf8(kindName(shape)+L" "+std::to_wstring(e.id));
    e.x=project.width*.5f;e.y=project.height*.5f;
    if(shape==Shape::Ship){e.control=e.collider=true;e.w=66;e.h=72;}
    if(shape==Shape::Star || shape==Shape::Gem){e.collider=e.pickup=true;e.color=0xffc454;e.w=e.h=41;}
    if(shape==Shape::Spikes){e.collider=e.hazard=true;e.color=0xff5868;e.w=e.h=52;}
    if(shape==Shape::Label){e.text="Hello Fuya";e.color=0xf5f8ff;e.w=245;e.h=38;}
    if(shape==Shape::Sprite){e.color=0xffffff;e.w=e.h=96;}
    selection=e.id;
    project.entities.push_back(std::move(e));
    say(L"已添加"+kindName(shape)+L"  ·  拖动位置，拖右下角调整尺寸");
}
void Session::duplicate() {
    auto* e=selected(); if(running||!e) return;
    mark();
    Entity copy=*e;
    copy.id=nextId();copy.name+=" "+std::to_string(copy.id);
    selection=copy.id; project.entities.push_back(std::move(copy));
    move({24,24});
}
void Session::move(Vec2 delta) {
    if(auto e=selected();e && !running) {
        e->x=std::clamp(e->x+delta.x,0.f,float(project.width));
        e->y=std::clamp(e->y+delta.y,0.f,float(project.height));
    }
}
void Session::order(int d) {
    auto& list=project.entities;
    if(running||!selected()) return;
    int i=int(selected()-list.data());
    if(i+d>=0&&i+d<int(list.size())) {mark();std::swap(list[i],list[i+d]);}
}
void Session::remove() {
    if(running||!selected()) return;
    mark();
    std::erase_if(project.entities,[this](auto& e){return e.id==selection;});
    selection=project.entities.empty()?0:project.entities.back().id;
}
void Session::bind(std::string_view name) {
    if(running) return;
    const auto a=project.asset(name);
    if(!a) return;
    if(!selected()&&a->kind==Kind::Image) create(Shape::Sprite);
    auto e=selected();
    if(!e){say(L"先选择一个场景对象，再绑定资源",true);return;}
    mark();
    if(a->kind==Kind::Image){e->image=a->name;e->shape=Shape::Sprite;e->color=0xffffff;}
    if(a->kind==Kind::Audio) e->sound=a->name;
    if(a->kind==Kind::Lua) e->script=a->name;
    say(L"已绑定  "+wide(a->name)+L"  →  "+wide(e->name));
}
bool Session::removeResource(std::size_t i) {
    if(running || i>=project.assets.size()) return false;
    const auto name=project.assets[i].name;
    for(auto& e:project.entities)
        if(e.script==name||e.image==name||e.sound==name)
            return say(L"资源已绑定到 "+wide(e.name)+L"，请先解除绑定",true);
    project.assets.erase(project.assets.begin()+i);
    // Restoring old objects must never resurrect a dangling asset reference.
    past_.clear();future_.clear();++assetRevision;dirty=true;
    readStamps();
    return say(L"已从项目移除，磁盘文件保留");
}
bool Session::addResource(const fs::path& src) {
    if(running) return say(L"停止试玩后再导入资源",true);
    std::string err;
    if(!importAsset(project,src,err)) return say(wide(err),true);
    dirty=true; ++assetRevision;
    return say(L"已导入 "+src.filename().wstring()+L"，选择对象后点击资源即可绑定");
}
void Session::initDocument(const fs::path& file) {
    document=file;past_.clear();future_.clear();
    dirty=running=paused=false;
    selection=project.entities.empty()?0:project.entities[0].id;
    reloads=0; exported.clear();++assetRevision;
    readStamps();
}
void Session::readStamps() {
    stamps_.clear();
    for(const auto& a:project.assets) if(a.kind==Kind::Lua)
        stamps_[a.name]=stamp(document.parent_path()/L"assets"/wide(a.name));
}
bool Session::save() {
    std::string err;
    if(!saveProject(project,document,err)) return say(L"保存失败  "+wide(err),true);
    readStamps();
    dirty=false;return say(L"已保存  "+document.wstring());
}
bool Session::open(const fs::path& file) {
    std::string err;Project p;
    if(!loadProject(p,file,err)) return say(wide(err),true);
    project=std::move(p);initDocument(file);
    return say(L"已打开  "+file.filename().wstring());
}
bool Session::fresh(const fs::path& file,bool makeSample) {
    if(fs::exists(file)) return say(L"项目已存在，请选择其他名称",true);
    std::error_code ec;
    fs::create_directories(file.parent_path(),ec);
    if(ec) return say(L"无法创建项目目录",true);
    Session fresh;
    fresh.project.title=utf8(file.stem().wstring());
    if(makeSample) fresh.sample();
    std::string err;
    if(!saveProject(fresh.project,file,err)) return say(wide(err),true);
    project=std::move(fresh.project);
    initDocument(file);
    return say(makeSample?L"按 F5 试玩，用方向键收集星核，避开红色刺球":L"点击左上方「添加对象」或工具栏图形开始创作");
}

bool Session::newScript() {
    if(running || !selected()) return say(L"请先停止预览，并选择要挂载脚本的对象",true);
    std::string key="motion.lua";
    for(int i=2;project.asset(key)||fs::exists(document.parent_path()/"assets"/key);++i)
        key="motion"+std::to_string(i)+".lua";
    project.assets.push_back({key,Kind::Lua,
        "-- 修改转速后按 Ctrl+S，预览中的对象会立即变化\n"
        "function update(self, dt)\n"
        "    self.angle = (self.angle + 50 * dt) % 360\n"
        "end\n"});
    auto previous=selected()->script;
    selected()->script=key;
    if(!save()){
        selected()->script=previous;project.assets.pop_back();return false;
    }
    ++assetRevision;return true;
}

bool Session::editScript(std::string name,std::string code,bool external) {
    auto a=std::find_if(project.assets.begin(),project.assets.end(),[&](auto& x){
        return x.kind==Kind::Lua && x.name==name;
    });
    if(a==project.assets.end()) return say(L"找不到对应的脚本",true);
    if(code.empty()||code.size()>1048576 || wide(code).empty() || code.find('\0')!=code.npos)
        return say(L"脚本必须为非空 UTF-8 文本，大小不超过 1 MiB",true);
    const auto path=document.parent_path()/L"assets"/wide(name);
    if(!external && !fs::exists(path) && !save()) return false;
    std::string err;
    Game probe;
    std::swap(a->data,code);
    if(!(running?game.reload(project,err):probe.start(project,err))) {
        std::swap(a->data,code);
        return say(L"未应用  "+wide(err),true);
    }
    if(!external && !writeText(path,a->data)) {
        std::swap(a->data,code);
        if(running) game.reload(project,err);
        return say(L"写入失败，已恢复上一版",true);
    }
    stamps_[name]=stamp(path);
    ++reloads;
    return say((running?L"已热更新  ":L"已保存  ")+wide(name)+L"  ·  "+std::to_wstring(reloads));
}
void Session::watch() {
    for(const auto& a:project.assets) if(a.kind==Kind::Lua) {
        const auto path=document.parent_path()/L"assets"/wide(a.name);
        auto it=stamps_.find(a.name);
        if(it==stamps_.end()) continue;
        const auto current=stamp(path);
        if(it->second==current) continue;
        it->second=current;
        try {
            auto code=readScript(path);
            if(code!=a.data) editScript(a.name,std::move(code),true);
        } catch(const std::exception& e) {say(wide(e.what()),true);}
    }
}
bool Session::build(const fs::path& player) {
    watch();
    std::string err;
    if(project.entities.empty()) return say(L"请先添加一个对象",true);
    Game probe;
    if(!probe.start(project,err)) return say(wide(err),true);
    if(!save()) return false;
    const auto target=document.parent_path()/L"Build"/(document.stem().wstring()+L".exe");
    if(!exportGame(project,player,target,err)) return say(wide(err),true);
    exported=target;
    return say(L"已导出单文件游戏  "+target.wstring());
}
bool Session::play() {
    watch();
    std::string error;
    if(!game.start(project,error)) return say(wide(error),true);
    running=true;paused=false;
    return say(L"试玩中  ·  方向键 / WASD 移动    R 重来    Esc 停止    脚本可热更新");
}
void Session::stop() {
    running=paused=false;
    say(L"已停止试玩，回到编辑状态");
}
bool Session::step(const Pad& input) {
    if(!running || paused) return false;
    game.tick(1.f/120,input);
    if(!game.error().empty()&&!failed) say(wide(game.error()),true);
    return true;
}

void Session::sample() {
    project.stars=project.hud=true; project.background=0x081735;
    project.goal=5;project.lives=3;
    project.assets.push_back({"pickup.wav",Kind::Audio,blip()});
    project.assets.push_back({"orbit.lua",Kind::Lua,
        "-- 每个刺球沿自己的轨道移动。修改 95 后保存即可热更新。\n"
        "function update(self, dt)\n"
        "    local speed = 95\n"
        "    self.angle = (self.angle + speed * dt) % 360\n"
        "    self.x = self.x + 52 * math.cos(time * 1.8 + self.id) * dt\n"
        "end\n"});
    create(Shape::Ship);
    selected()->name="巡航飞船"; selected()->y=431;selected()->speed=325;
    int i=0;
    for(Vec2 p:{Vec2{121,206},{310,126},{510,242},{740,124},{845,350}}) {
        create(Shape::Gem);
        auto& e=*selected();
        e.x=p.x;e.y=p.y;e.name="星核 0"+std::to_string(++i);e.sound="pickup.wav";
    }
    i=0;
    for(Vec2 p:{Vec2{265,333},{481,110},{724,286}}) {
        create(Shape::Spikes);
        auto& e=*selected();
        e.x=p.x;e.y=p.y;e.name="巡逻刺球 0"+std::to_string(++i);e.script="orbit.lua";
    }
    selection=1;
}
} // namespace studio
