#include "extensions.hpp"
#include <windows.h>
#include <lua.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>

namespace studio {
namespace {
constexpr std::size_t maxSource=128*1024;
constexpr auto island=R"lua(-- 选择平台后运行。模型朝 +Z 延伸，所有改动可一次撤销。
fuya.plugin("岛链工坊", "1.0", "选中平台铺路或放置水晶，也可在空白 3D 场景生成试玩关。")
fuya.command("铺设三段晶石栈道", function()
    local base = fuya.selected() or {x=0, y=-0.5, z=-4, d=4, h=1}
    for n=1,3 do
        local x = base.x + (n == 2 and 1 or 0)
        local z = base.z + base.d / 2 + 2 + (n-1)*4
        local y = base.y + base.h/2
        fuya.spawn("platform", x, y-.5, z, 4, 1, 4, 0x63a8af, "晶石栈道")
        fuya.spawn("pickup", x, y+.8, z, .7, 1.1, .7, 0xffb430, "日光水晶")
    end
    fuya.goal(fuya.pickups())
    fuya.log("新增三座浮台和三枚水晶，目标同步为当前水晶数")
end)
fuya.command("在选中平台上添加水晶", function()
    local b = assert(fuya.selected(), "请先选择一个 3D 平台")
    assert(b.role == "platform", "请选择固定平台")
    fuya.spawn("pickup", b.x,b.y+b.h/2+.8,b.z,.7,1.1,.7,0xffc12f,"晨星水晶")
    fuya.goal(fuya.pickups())
end)
fuya.command("空场景生成试玩关卡", function()
    assert(fuya.is3d() and fuya.count()==0,"请先新建空白 3D 项目")
    fuya.spawn("player",0,.56,0,1.1,1.1,1.1,0xf8ffff,"巡航球")
    for i=0,3 do
        local z=i*4.25+1
        local x=i%2==0 and -.4 or .4
        fuya.spawn("platform",x,-.5,z,5,1,4.25,0x51c8bd+i*0x080d04,"翡翠浮岛 "..(i+1))
        if i<3 then
            fuya.spawn("pickup",0,.9,z+1,.7,1.1,.7,0xffb430,"日光水晶 "..(i+1))
        else
            fuya.spawn("exit",0,1.49,z,3,3,1.16,0xffdb88,"星门")
        end
        fuya.spawn("decor",x+2,.38,z,.38,.76,.38,0xf6fbff,"航标")
    end
    fuya.goal(fuya.pickups())
    fuya.hud(true)
    fuya.log("按 F6 试玩，按住 W 向前收集 3 枚水晶，到达星门")
end)
)lua";
constexpr auto lighting=R"lua(-- 可以修改 RGB 颜色与光照后重新加载。只影响当前关卡。
fuya.plugin("天光调色", "1.0", "切换天空、阳光方向与光照强度，或给所选对象换色。")
fuya.command("日照", function()
    fuya.theme(0)
    fuya.sun(-.55,.85,-.38,1.1)
end)
fuya.command("晚霞", function()
    fuya.theme(1)
    fuya.sun(.75,.56,-.43,1.05)
end)
fuya.command("星夜", function()
    fuya.theme(2)
    fuya.sun(-.21,.8,.63,.94)
end)
fuya.command("给所选对象着青色", function()
    local b = assert(fuya.selected(),"请先选中物体")
    fuya.tint(b.id,0x54e4ce)
end)
)lua";
constexpr auto layout=R"lua(-- Lua 5.4 编辑命令，不会在导出的游戏中执行。
fuya.plugin("整齐摆放", "1.0", "对齐所选物体的中心点，可用于 2D 或 3D 场景。")
local function snap(size)
    local b = assert(fuya.selected(), "请先选择物体")
    local function delta(v) return math.floor(v / size + .5)*size-v end
    fuya.move(b.id, delta(b.x), 0, delta(b.z))
end
fuya.command("水平吸附", function() snap(fuya.is3d() and 1 or 16) end)
fuya.command("向右平移", function()
    local b = assert(fuya.selected(), "请先选择物体")
    fuya.move(b.id,fuya.is3d() and 1 or 16,0,0)
end)
)lua";
struct Example {const wchar_t* file;const char* source;};
constexpr Example examples[]{
    {L"islands.lua",island},{L"sunlight.lua",lighting},{L"snap.lua",layout}
};

bool createExclusive(const fs::path& path,const std::string& code) {
    auto h=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    DWORD n{};
    const bool ok=WriteFile(h,code.data(),DWORD(code.size()),&n,nullptr)&&n==code.size();
    CloseHandle(h);
    if(!ok)DeleteFileW(path.c_str());
    return ok;
}

struct Run {
    std::size_t memory{};
    int remaining{200};
    std::chrono::steady_clock::time_point until;
    Extension* ext{};
    std::array<int,32> handlers{};
    int selected{},edits{},outputCount{};
    std::vector<std::string> messages;
    Scene draft;
    bool active{},faulted{};
};
Run& context(lua_State* l){
    void* p{};
    lua_getallocf(l,&p);
    return *static_cast<Run*>(p);
}
void* limited(void* ud,void* p,std::size_t oldSize,std::size_t n) {
    auto& r=*static_cast<Run*>(ud);
    const auto prior=p?oldSize:0;
    if(!n){r.memory-=prior;std::free(p);return nullptr;}
    if(n>4*1024*1024-(r.memory-prior))return nullptr;
    void* out=std::realloc(p,n);
    if(out)r.memory=r.memory-prior+n;
    return out;
}
void budget(lua_State* l,lua_Debug*){
    auto& r=context(l);
    if(--r.remaining<=0||std::chrono::steady_clock::now()>r.until){
        r.faulted=true;
        luaL_error(l,"插件超过指令或时间上限");
    }
}
std::string message(lua_State* l,int i,size_t max=180) {
    size_t n{};
    auto str=luaL_checklstring(l,i,&n);
    if(n==0||n>max||std::string_view(str,n).find('\0')!=std::string::npos||
       !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,str,int(n),nullptr,0))
        luaL_error(l,"文本为空、超过长度或不是 UTF-8");
    return {str,n};
}
float scalar(lua_State* l,int i,double low=-1000,double high=1000){
    auto n=luaL_checknumber(l,i);
    if(!std::isfinite(n)||n<low||n>high)luaL_error(l,"参数超出范围");
    return float(n);
}
int integer(lua_State* l,int i,int high){
    auto n=luaL_checkinteger(l,i);
    if(n<0||n>high)luaL_error(l,"整数参数超出范围");
    return int(n);
}
Run& editing(lua_State* l,bool only3d=false){
    auto& r=context(l);
    if(!r.active)luaL_error(l,"场景 API 仅可在命令中调用");
    if(only3d&&!r.draft.space.enabled)luaL_error(l,"该命令需要 3D 场景");
    if(++r.edits>128)luaL_error(l,"一次命令最多 128 项变更");
    return r;
}
int describe(lua_State* l){
    auto& r=context(l);
    if(r.active) return luaL_error(l,"命令执行时不能更改插件信息");
    r.ext->title=message(l,1,80);r.ext->version=message(l,2,32);r.ext->description=message(l,3,320);
    return 0;
}
int reg(lua_State* l){
    auto& r=context(l);
    auto& commands=r.ext->commands;
    if(r.active||commands.size()>=r.handlers.size())return luaL_error(l,"命令数量或注册时机错误");
    luaL_checktype(l,2,LUA_TFUNCTION);
    commands.push_back(message(l,1,96));
    auto& title=commands.back();
    if(std::count(commands.begin(),commands.end(),title)>1)return luaL_error(l,"插件命令重名");
    lua_pushvalue(l,2);
    r.handlers[commands.size()-1]=luaL_ref(l,LUA_REGISTRYINDEX);
    return 0;
}
int emit(lua_State* l){
    auto& r=context(l);
    if(r.active&&r.outputCount++<8)r.messages.push_back(message(l,1,512));
    return 0;
}
int theme(lua_State* l){editing(l,true).draft.space.theme=integer(l,1,2);return 0;}
int sun(lua_State* l){
    auto& world=editing(l,true).draft.space;
    V3 dir{scalar(l,1,-1,1),scalar(l,2,.05,1),scalar(l,3,-1,1)};
    world.sun=dir;world.light=scalar(l,4,.2,2);
    return 0;
}
int goal(lua_State* l){editing(l).draft.goal=integer(l,1,1024);return 0;}
int is3d(lua_State* l){lua_pushboolean(l,context(l).draft.space.enabled);return 1;}
int objectCount(lua_State* l){
    const auto& scene=context(l).draft;
    lua_pushinteger(l,lua_Integer(scene.space.enabled?scene.space.objects.size():scene.entities.size()));
    return 1;
}
int hud(lua_State* l){
    luaL_checktype(l,1,LUA_TBOOLEAN);
    editing(l).draft.hud=lua_toboolean(l,1)!=0;
    return 0;
}
int pickups(lua_State* l){
    const auto& list=context(l).draft.space.objects;
    lua_pushinteger(l,std::count_if(list.begin(),list.end(),[](auto& o){return o.role==Role3D::Pickup&&o.visible;}));return 1;
}
Entity* entity(Run& r,int id){
    for(auto& e:r.draft.entities)if(e.id==id)return &e;
    return nullptr;
}
constexpr const char* roles[]{"decor","platform","player","pickup","exit","hazard","mover","spring"};
int selected(lua_State* l){
    auto& r=context(l);
    const int id=lua_isnoneornil(l,1)?r.selected:integer(l,1,1000000);
    const auto* o=r.draft.space.enabled?r.draft.space.find(id):nullptr;
    const auto* e=r.draft.space.enabled?nullptr:entity(r,id);
    if(!o&&!e){lua_pushnil(l);return 1;}
    lua_createtable(l,0,10);
    const auto put=[&](const char* key,float x){lua_pushnumber(l,x);lua_setfield(l,-2,key);};
    lua_pushinteger(l,id);lua_setfield(l,-2,"id");
    lua_pushinteger(l,o?o->color:e->color);lua_setfield(l,-2,"color");
    lua_pushstring(l,o?roles[int(o->role)]:"entity");lua_setfield(l,-2,"role");
    lua_pushstring(l,o?o->name.c_str():e->name.c_str());lua_setfield(l,-2,"name");
    put("x",o?o->pos.x:e->x);put("y",o?o->pos.y:0);put("z",o?o->pos.z:e->y);
    put("w",o?o->size.x:e->w);put("h",o?o->size.y:1);put("d",o?o->size.z:e->h);
    return 1;
}
int tint(lua_State* l){
    auto& r=editing(l);auto id=integer(l,1,1000000);auto rgb=unsigned(integer(l,2,0xffffff));
    if(r.draft.space.enabled){
        if(auto* o=r.draft.space.find(id)){o->color=rgb;return 0;}
    }else if(auto* e=entity(r,id)){e->color=rgb;return 0;}
    return luaL_error(l,"找不到对象");
}
// Resolve each descendant once, even in very deep 2D hierarchies.
bool translate2D(Scene& scene,int id,V3 delta){
    auto& nodes=scene.entities;
    std::vector<ParentLink> edges;
    if(!hierarchyOrder(nodes,edges).empty())return false;
    std::vector<bool> move(nodes.size());
    for(size_t i=0;i<nodes.size();++i)move[i]=nodes[i].id==id;
    for(auto [p,c]:edges)if(move[p])move[c]=true;
    for(size_t i=0;i<nodes.size();++i)if(move[i]){
        auto& e=nodes[i];e.x+=delta.x;e.y+=delta.z;
        if(std::abs(e.x)>65535||std::abs(e.y)>65535)return false;
    }
    return true;
}
int moveOne(lua_State* l){
    auto& r=editing(l);const int id=integer(l,1,1000000);
    V3 delta{scalar(l,2),scalar(l,3),scalar(l,4)};
    if(r.draft.space.enabled){
        auto* o=r.draft.space.find(id);
        if(!o)return luaL_error(l,"找不到物体");
        auto v=o->pos+delta;
        if(std::abs(v.x)>1000||std::abs(v.y)>1000||std::abs(v.z)>1000)return luaL_error(l,"移动超出范围");
        o->pos=v;
    }else{
        if(!entity(r,id))return luaL_error(l,"找不到对象");
        if(!translate2D(r.draft,id,delta))return luaL_error(l,"移动超出范围或层级无效");
    }
    return 0;
}
int spawn(lua_State* l){
    auto& r=editing(l,true);
    auto& world=r.draft.space;
    if(world.objects.size()>=1024)return luaL_error(l,"3D 场景已满");
    const auto kind=luaL_checkstring(l,1);
    const auto index=std::find(std::begin(roles),std::end(roles),std::string_view(kind))-std::begin(roles);
    if(index>=std::ssize(roles))return luaL_error(l,"未知类型");
    if(index==int(Role3D::Player)&&std::any_of(world.objects.begin(),world.objects.end(),
        [](auto& o){return o.role==Role3D::Player;}))return luaL_error(l,"场景已有玩家");
    if(world.nextId()==INT_MAX)return luaL_error(l,"对象 ID 超出限制");
    V3 pos{scalar(l,2),scalar(l,3),scalar(l,4)},size{scalar(l,5,.1,100),scalar(l,6,.1,100),scalar(l,7,.1,100)};
    unsigned color=unsigned(integer(l,8,0xffffff));
    world.objects.emplace_back();
    auto& o=world.objects.back();o.id=world.nextId();o.role=Role3D(index);
    o.pos=pos;o.size=size;o.color=color;
    o.name=message(l,9,60);
    if(o.role==Role3D::Player)o.shape=Mesh3D::Sphere;
    if(o.role==Role3D::Pickup){o.shape=Mesh3D::Crystal;o.glow=.75f;}
    if(o.role==Role3D::Exit){o.shape=Mesh3D::Ring;o.glow=.8f;}
    if(o.role==Role3D::Hazard)o.shape=Mesh3D::Pyramid;
    r.selected=o.id;
    lua_pushinteger(l,o.id);return 1;
}

int boot(lua_State* l){
    luaL_requiref(l,"_G",luaopen_base,1);lua_pop(l,1);
    luaL_requiref(l,"math",luaopen_math,1);lua_pop(l,1);
    for(auto key:{"collectgarbage","dofile","load","loadfile","print","warn","pcall","xpcall",
            "setmetatable","getmetatable","rawget","rawset","rawequal","rawlen"}){
        lua_pushnil(l);lua_setglobal(l,key);
    }
    static const luaL_Reg api[]={{"plugin",describe},{"command",reg},{"log",emit},{"selected",selected},
        {"spawn",spawn},{"sun",sun},{"theme",theme},{"goal",goal},{"move",moveOne},{"pickups",pickups},
        {"tint",tint},{"is3d",is3d},{"count",objectCount},{"hud",hud},{nullptr,nullptr}};
    luaL_newlib(l,api);lua_setglobal(l,"fuya");
    return 0;
}
bool evaluate(Extension& out,Run& r,int index,const Extension* previous=nullptr) {
    if(out.source.empty()||out.source.size()>maxSource||wide(out.source).empty()||out.source.find('\0')!=out.source.npos)
        throw std::runtime_error("插件必须为 UTF-8 Lua 文本，大小不超过 128 KiB");
    std::unique_ptr<lua_State,decltype(&lua_close)> owner(lua_newstate(limited,&r),lua_close);
    auto* l=owner.get();if(!l)throw std::runtime_error("插件初始化失败");
    r.ext=&out;r.until=std::chrono::steady_clock::now()+std::chrono::milliseconds(75);
    lua_sethook(l,budget,LUA_MASKCOUNT,1000);
    auto ok=[&](int result){
        if(result==LUA_OK&&!r.faulted)return;
        size_t n{};auto* text=lua_type(l,-1)==LUA_TSTRING?lua_tolstring(l,-1,&n):nullptr;
        throw std::runtime_error(text?std::string(text,std::min(n,size_t(512))):"插件执行错误");
    };
    lua_pushcfunction(l,boot);ok(lua_pcall(l,0,0,0));
    auto source=std::string_view(out.source);
    if(source.starts_with("\xef\xbb\xbf"))source.remove_prefix(3);
    ok(luaL_loadbufferx(l,source.data(),source.size(),"@plugin","t"));ok(lua_pcall(l,0,0,0));
    if(out.commands.empty()||out.title.empty())throw std::runtime_error("必须调用 fuya.plugin 并注册至少一个命令");
    if(index>=0){
        if(!previous||out.commands!=previous->commands||index>=int(out.commands.size()))
            throw std::runtime_error("插件注册结果不一致，请重新加载");
        r.active=true;
        lua_rawgeti(l,LUA_REGISTRYINDEX,r.handlers[index]);ok(lua_pcall(l,0,0,0));
    }
    out.enabled=true;
    return true;
}
}

bool readPlugin(const Extension& ext,std::string& code,std::string& error) {
    std::error_code ec;
    auto n=fs::file_size(ext.file,ec);
    if(ec||!n||n>maxSource){error="无法读取插件或大小超过 128 KiB";return false;}
    std::ifstream file(ext.file,std::ios::binary);code.resize(size_t(n));
    if(!file.read(code.data(),std::streamsize(n))||file.peek()!=EOF||wide(code).empty()||code.find('\0')!=code.npos){
        error="文件读取失败或 UTF-8 格式无效";return false;
    }
    error.clear();return true;
}

bool enablePlugin(Extension& ext) {
    try{
        Extension next;next.file=ext.file;next.sample=ext.sample;
        if(!readPlugin(ext,next.source,ext.error))return false;
        Run r;
        evaluate(next,r,-1);
        ext=std::move(next);return true;
    }catch(const std::exception& e){ext.error=e.what();return false;}
}
void disablePlugin(Extension& ext){
    ext.enabled=ext.changed=false;ext.error.clear();ext.commands.clear();ext.source.clear();
}
void discoverPlugins(PluginHost& host,const fs::path& folder){
    try{
        if(host.root!=folder)host={};
        fs::create_directories(folder);
        if(host.root.empty()){
            host.root=folder;
            for(auto& entry:examples){
                const auto file=folder/entry.file;
                if(!fs::exists(file))createExclusive(file,entry.source);
            }
        }
        std::vector<Extension> found;
        for(const auto& entry:fs::directory_iterator(folder)){
            if(found.size()>=64)break;
            if(!entry.is_regular_file()||_wcsicmp(entry.path().extension().c_str(),L".lua")||
                (GetFileAttributesW(entry.path().c_str())&FILE_ATTRIBUTE_REPARSE_POINT))continue;
            const auto& path=entry.path();
            auto it=std::find_if(host.plugins.begin(),host.plugins.end(),[&](auto& p){return p.file==path;});
            Extension value;value.file=path;value.title=utf8(path.stem().wstring());
            std::string source,err;
            if(it!=host.plugins.end()){
                value=*it;
                if(value.enabled)value.changed=!readPlugin(value,source,err)||source!=value.source;
            }else{
                for(auto& sample:examples)if(path.filename()==sample.file&&readPlugin(value,source,err)&&source==sample.source){
                    // Evaluate exactly the reviewed built-in bytes, never a second disk read.
                    value.sample=true;value.source=sample.source;Run r;evaluate(value,r,-1);
                }
            }
            found.push_back(std::move(value));
        }
        std::sort(found.begin(),found.end(),[](auto& a,auto& b){return a.file<b.file;});
        host.plugins=std::move(found);host.error.clear();
    }catch(const std::exception& e){host.error=e.what();}
}
bool createPlugin(PluginHost& host,fs::path& created){
    // New templates are discovered like any other external source. The
    // author must explicitly validate and enable them in the editor.
    static const std::string source=R"lua(-- 仅在编辑器执行。修改名称、颜色和命令后，点击“保存并启用”。
fuya.plugin("本地工具", "1.0", "对当前选中对象运行自定义命令。")

fuya.command("染成琥珀色", function()
    local obj = assert(fuya.selected(), "请先选择一个对象")
    fuya.tint(obj.id, 0xffb84d)
    fuya.log("已更新 " .. obj.name)
end)

fuya.command("向前移动", function()
    local obj = assert(fuya.selected(), "请先选择一个对象")
    local dz = fuya.is3d() and 1 or 16
    fuya.move(obj.id, 0, 0, dz)
end)
)lua";
    if(host.root.empty()||host.plugins.size()>=64){host.error="插件目录不可用或已达到 64 个上限";return false;}
    for(int i=1;i<=64;++i){
        auto path=host.root/(L"tool-"+std::to_wstring(i)+L".lua");
        if(!createExclusive(path,source)){
            if(GetLastError()==ERROR_FILE_EXISTS)continue;
            host.error="插件模板写入失败，请检查目录权限";return false;
        }
        created=path;
        discoverPlugins(host,host.root);
        return host.error.empty();
    }
    host.error="无法分配新插件文件名";return false;
}

bool editPlugin(Extension& ext,const std::string& original,const std::string& source,std::string& error){
    try{
        std::string current;
        if(!readPlugin(ext,current,error))return false;
        if(current!=original)throw std::runtime_error("磁盘内容已变化，关闭后重新打开以免覆盖");
        Extension checked;checked.file=ext.file;checked.source=source;
        Run r;evaluate(checked,r,-1);
        if(source!=original){
            auto temp=ext.file;
            temp+=L".tmp-"+std::to_wstring(GetTickCount64());
            if(!createExclusive(temp,source))throw std::runtime_error("无法写入插件副本");
            if(!MoveFileExW(temp.c_str(),ext.file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
                DeleteFileW(temp.c_str());throw std::runtime_error("无法保存插件");
            }
        }
        ext=std::move(checked);error.clear();return true;
    }catch(const std::exception& e){error=e.what();return false;}
}
bool executePlugin(Extension& ext,int index,Session& s,int& id){
    if(s.running||!ext.enabled||index<0||index>=int(ext.commands.size()))
        return s.say(L"请停止试玩并启用插件",true);
    try{
        // A fresh isolated VM works on a private scene copy. Failed commands
        // commit neither state nor undo records, even if several edits ran.
        Run r;r.draft=static_cast<const Scene&>(s.project);
        r.selected=r.draft.space.enabled?id:s.selection;
        Extension loaded;loaded.source=ext.source;
        evaluate(loaded,r,index,&ext);
        if(r.draft!=static_cast<const Scene&>(s.project)){
            s.mark();
            static_cast<Scene&>(s.project)=std::move(r.draft);
            if(s.project.space.enabled){id=r.selected;s.selection=0;}
        }
        if(s.logSink)for(auto& line:r.messages)s.logSink(L"[插件] "+wide(line),false);
        ext.error.clear();return s.say(L"已执行  "+wide(ext.title)+L"  /  "+wide(ext.commands[index]));
    }catch(const std::exception& e){
        ext.error=e.what();return s.say(L"插件未应用  "+wide(ext.error),true);
    }
}
} // namespace studio
