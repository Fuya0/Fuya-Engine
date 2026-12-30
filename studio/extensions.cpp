#include "extensions.hpp"
#include <windows.h>
// Match fuya_lua's C++ linkage. Lua errors unwind native callback locals.
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <exception>
#include <algorithm>
#include <array>
#include <atomic>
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
    bool active{},faulted{},declared{};
    std::string issue;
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
std::string_view argText(lua_State* l,int i){
    luaL_checktype(l,i,LUA_TSTRING);
    size_t n{};
    const auto* text=lua_tolstring(l,i,&n);
    return {text,n};
}
const PluginFeature* feature(std::string_view name){
    for(auto& entry:pluginFeatures)if(name==entry.name)return &entry;
    return nullptr;
}
int supports(lua_State* l){
    lua_pushboolean(l,feature(argText(l,1))!=nullptr);return 1;
}
int hasCapability(lua_State* l){
    const auto* entry=feature(argText(l,1));
    const auto& r=context(l);
    lua_pushboolean(l,r.declared&&entry&&r.ext->contract.allows(entry->access));return 1;
}
PluginContract contract(lua_State* l){
    PluginContract result;
    if(lua_isnoneornil(l,4)){
        // Preserve the original editor API without granting future features.
        result.capabilities=unsigned(PluginAccess::Read)|unsigned(PluginAccess::Edit)|
            unsigned(PluginAccess::Create)|unsigned(PluginAccess::Settings);
        return result;
    }
    luaL_checktype(l,4,LUA_TTABLE);
    lua_pushnil(l);
    while(lua_next(l,4)){
        const auto key=argText(l,-2);
        if(key!="api"&&key!="capabilities")luaL_error(l,"未知插件声明选项");
        lua_pop(l,1);
    }
    lua_getfield(l,4,"api");
    if(!lua_isinteger(l,-1)||lua_tointeger(l,-1)!=pluginApiVersion)
        luaL_error(l,"插件 API 不兼容，编辑器支持版本 %d",pluginApiVersion);
    result.api=pluginApiVersion;
    lua_pop(l,1);
    lua_getfield(l,4,"capabilities");
    luaL_checktype(l,-1,LUA_TTABLE);
    const int list=lua_gettop(l);
    const size_t n=lua_rawlen(l,list);
    size_t total{};
    lua_pushnil(l);
    while(lua_next(l,list)){
        if(!lua_isinteger(l,-2)||lua_tointeger(l,-2)<1||size_t(lua_tointeger(l,-2))>n)
            luaL_error(l,"capabilities 必须为连续数组");
        const auto* entry=feature(argText(l,-1));
        if(!entry)luaL_error(l,"未知插件能力 %s",lua_tostring(l,-1));
        if(result.allows(entry->access))luaL_error(l,"重复的插件能力 %s",lua_tostring(l,-1));
        result.capabilities|=unsigned(entry->access);
        ++total;
        lua_pop(l,1);
    }
    if(total!=n)luaL_error(l,"capabilities 必须为连续数组");
    lua_pop(l,1);
    return result;
}
int describe(lua_State* l){
    auto& r=context(l);
    if(r.active||r.declared)return luaL_error(l,"每个插件只能在加载时声明一次");
    r.ext->contract=contract(l);
    r.declared=true;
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
    auto& ids=r.ext->commandIds;
    if(lua_isnoneornil(l,3))ids.push_back(title);
    else{
        auto id=argText(l,3);
        if(id.empty()||id.size()>64||id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-")!=id.npos)
            return luaL_error(l,"命令 ID 只允许 1 至 64 个英文字符、数字、点、下划线或短横线");
        ids.emplace_back(id);
    }
    if(std::count(ids.begin(),ids.end(),ids.back())>1)return luaL_error(l,"命令 ID 重复");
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
constexpr const char* roles[]{"decor","platform","player","pickup","exit","hazard","mover","spring",
                              "enemy","wall","crate","heal","beacon","light"};
static_assert(std::size(roles)==size_t(Role3D::Light)+1);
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
    lua_pushstring(l,!o?"entity":size_t(o->role)<std::size(roles)?roles[int(o->role)]:"unknown");
    lua_setfield(l,-2,"role");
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
    if(index>int(Role3D::Spring))return luaL_error(l,"该角色不支持直接创建");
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

ComponentSpace dimension(const Run& r){
    return r.draft.space.enabled?ComponentSpace::Spatial:ComponentSpace::Planar;
}
std::vector<Component>* attached(lua_State* l,int id){
    auto& r=context(l);
    if(r.draft.space.enabled){
        if(auto* o=r.draft.space.find(id))return &o->behaviors;
    }else if(auto* e=entity(r,id))return &e->behaviors;
    return nullptr;
}
int components(lua_State* l){
    const auto& r=context(l);
    auto describe=[&](const ComponentDescriptor& item){
        lua_createtable(l,0,6);
        lua_pushlstring(l,item.key.data(),item.key.size());lua_setfield(l,-2,"key");
        lua_pushstring(l,item.label);lua_setfield(l,-2,"label");
        lua_pushboolean(l,item.needsBody);lua_setfield(l,-2,"needs_body");
        lua_pushboolean(l,item.singleton);lua_setfield(l,-2,"singleton");
    };
    if(lua_isnoneornil(l,1)){
        lua_newtable(l);int count=0;
        for(auto& item:componentCatalog())if(item.supports(dimension(r))){
            describe(item);lua_rawseti(l,-2,++count);
        }
        return 1;
    }
    const auto* parts=attached(l,integer(l,1,1000000));
    if(!parts)return luaL_error(l,"找不到组件所属对象");
    const auto& list=*parts;
    lua_createtable(l,int(list.size()),0);
    int slot=0;
    for(auto& part:list){
        const auto* item=describeComponent(part.kind);
        if(!item)return luaL_error(l,"未知组件");
        describe(*item);
        lua_pushboolean(l,part.enabled);lua_setfield(l,-2,"enabled");
        lua_createtable(l,0,int(part.params.size()));
        for(auto& [key,value]:part.params){
            lua_pushnumber(l,value);lua_setfield(l,-2,key.c_str());
        }
        lua_setfield(l,-2,"params");lua_rawseti(l,-2,++slot);
    }
    return 1;
}
int addPart(lua_State* l){
    auto& r=editing(l);
    const auto id=integer(l,1,1000000);
    auto* parts=attached(l,id);
    if(!parts)return luaL_error(l,"找不到组件所属对象");
    auto& list=*parts;
    const auto* item=findComponent(argText(l,2));
    if(!item||item->kind==ComponentKind::Script)return luaL_error(l,"请选择内置组件");
    if(r.draft.space.enabled){
        if(!r.draft.space.scripted)return luaL_error(l,"请先启用自由组件模式");
    }else if(item->needsBody||item->kind==ComponentKind::Body){
        const auto* owner=entity(r,id);
        if(!owner||screenSpace(*owner)||owner->rigid!=Rigid::Off)
            return luaL_error(l,"请选择场景实体并关闭原有刚体");
    }
    if(!attachComponent(list,item->kind,dimension(r),r.issue))return luaL_error(l,"%s",r.issue.c_str());
    lua_pushinteger(l,lua_Integer(list.size()));return 1;
}
int setParameter(lua_State* l){
    auto& r=editing(l);
    auto* parts=attached(l,integer(l,1,1000000));
    if(!parts)return luaL_error(l,"找不到组件所属对象");
    auto& list=*parts;
    const int slot=integer(l,2,int(list.size()));
    if(!slot)return luaL_error(l,"组件序号从 1 开始");
    const auto key=argText(l,3);
    auto& params=list[slot-1].params;
    const auto it=std::find_if(params.begin(),params.end(),[&](const auto& pair){return pair.first==key;});
    if(it==params.end())return luaL_error(l,"找不到该组件参数");
    it->second=luaL_checknumber(l,4);
    if(!validateComponents(list,r.issue,int(dimension(r))))return luaL_error(l,"%s",r.issue.c_str());
    return 0;
}

// No scene callback is published directly. A Lua alias or reassignment of
// the fuya table cannot bypass access checks held by the native closure.
struct Binding {const char* name;PluginAccess access;lua_CFunction call;};
constexpr Binding bindings[]{
    {"selected",PluginAccess::Read,selected},{"pickups",PluginAccess::Read,pickups},
    {"is3d",PluginAccess::Read,is3d},{"count",PluginAccess::Read,objectCount},
    {"components",PluginAccess::Read,components},{"spawn",PluginAccess::Create,spawn},
    {"move",PluginAccess::Edit,moveOne},{"tint",PluginAccess::Edit,tint},
    {"set_parameter",PluginAccess::Edit,setParameter},{"attach_component",PluginAccess::Edit,addPart},
    {"theme",PluginAccess::Settings,theme},{"sun",PluginAccess::Settings,sun},
    {"goal",PluginAccess::Settings,goal},{"hud",PluginAccess::Settings,hud}
};
int invoke(lua_State* l){
    const auto& entry=bindings[size_t(lua_tointeger(l,lua_upvalueindex(1)))];
    const auto& r=context(l);
    if(!r.active){
        if(entry.access==PluginAccess::Read&&r.ext->contract.api==0)return entry.call(l);
        return luaL_error(l,"场景 API 仅可在命令中调用");
    }
    if(!r.ext->contract.allows(entry.access)){
        for(auto& feature:pluginFeatures)if(entry.access==feature.access)
            return luaL_error(l,"%s 需要声明 %s",entry.name,feature.name.data());
        return luaL_error(l,"该操作不可用");
    }
    return entry.call(l);
}
// Lua itself throws an opaque pointer. Only translate native exceptions.
template<lua_CFunction Fn> int guarded(lua_State* l){
    try { return Fn(l); }
    catch(const std::exception&) { return luaL_error(l,"native plugin operation failed"); }
}
int boot(lua_State* l){
    luaL_requiref(l,"_G",luaopen_base,1);lua_pop(l,1);
    luaL_requiref(l,"math",luaopen_math,1);lua_pop(l,1);
    for(auto key:{"collectgarbage","dofile","load","loadfile","print","warn","pcall","xpcall",
            "setmetatable","getmetatable","rawget","rawset","rawequal","rawlen"}){
        lua_pushnil(l);lua_setglobal(l,key);
    }
    static const luaL_Reg api[]={{"plugin",guarded<describe>},{"command",guarded<reg>},{"log",guarded<emit>},
        {"supports",guarded<supports>},{"has_capability",guarded<hasCapability>},{nullptr,nullptr}};
    luaL_newlib(l,api);
    lua_pushinteger(l,pluginApiVersion);lua_setfield(l,-2,"api_version");
    for(size_t i=0;i<std::size(bindings);++i){
        lua_pushinteger(l,lua_Integer(i));lua_pushcclosure(l,guarded<invoke>,1);
        lua_setfield(l,-2,bindings[i].name);
    }
    lua_setglobal(l,"fuya");
    return 0;
}
void evaluate(Extension& out,Run& r,int index,const Extension* previous=nullptr,const Scene* scene=nullptr,int selectedId=0) {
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
    lua_pushcfunction(l,guarded<boot>);ok(lua_pcall(l,0,0,0));
    auto source=std::string_view(out.source);
    if(source.starts_with("\xef\xbb\xbf"))source.remove_prefix(3);
    ok(luaL_loadbufferx(l,source.data(),source.size(),"@plugin","t"));ok(lua_pcall(l,0,0,0));
    if(out.commands.empty()||out.title.empty())throw std::runtime_error("必须调用 fuya.plugin 并注册至少一个命令");
    if(index>=0){
        if(!previous||!scene||out.commands!=previous->commands||out.commandIds!=previous->commandIds||
           out.contract!=previous->contract||out.title!=previous->title||out.version!=previous->version||
           out.description!=previous->description||index>=int(out.commands.size()))
            throw std::runtime_error("插件注册结果不一致，请重新加载");
        // Registration sees only an empty world, even on later invocations.
        r.draft=*scene;r.selected=selectedId;r.active=true;
        lua_rawgeti(l,LUA_REGISTRYINDEX,r.handlers[index]);ok(lua_pcall(l,0,0,0));
    }
}
// Publish only validated snapshots. No Lua closures, VM state or stale
// shortcuts survive the exchange; the next call gets a new isolated VM.
void publish(Extension& ext,Extension candidate){
    static std::atomic<std::uint64_t> generation{0};
    candidate.generation=++generation;
    candidate.enabled=true;
    ext=std::move(candidate);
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

PluginCommand Extension::bind(std::string_view id)const{
    if(!enabled||std::find(commandIds.begin(),commandIds.end(),id)==commandIds.end())return {};
    return {generation,std::string(id)};
}
bool enablePlugin(Extension& ext) {
    try{
        Extension next;next.file=ext.file;
        std::string issue;
        if(!readPlugin(ext,next.source,issue))throw std::runtime_error(issue);
        next.sample=ext.sample&&ext.source==next.source;
        Run r;
        evaluate(next,r,-1);
        publish(ext,std::move(next));return true;
    }catch(const std::exception& e){
        ext.error=e.what();
        if(ext.enabled){ext.changed=true;ext.reloadError=ext.error;}
        return false;
    }
}
void disablePlugin(Extension& ext){
    Extension inactive;inactive.file=ext.file;
    inactive.title=utf8(ext.file.stem().wstring());
    ext=std::move(inactive);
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
                    Extension builtin;builtin.file=path;builtin.sample=true;builtin.source=sample.source;
                    Run r;evaluate(builtin,r,-1);publish(value,std::move(builtin));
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
fuya.plugin("本地工具", "1.0", "对当前选中对象运行自定义命令。",
    {api=1, capabilities={"scene.read", "object.write"}})

fuya.command("染成琥珀色", function()
    local obj = assert(fuya.selected(), "请先选择一个对象")
    fuya.tint(obj.id, 0xffb84d)
    fuya.log("已更新 " .. obj.name)
end, "tint")

fuya.command("向前移动", function()
    local obj = assert(fuya.selected(), "请先选择一个对象")
    local dz = fuya.is3d() and 1 or 16
    fuya.move(obj.id, 0, 0, dz)
end, "move")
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
        publish(ext,std::move(checked));error.clear();return true;
    }catch(const std::exception& e){error=e.what();return false;}
}
bool executePlugin(Extension& ext,int index,Session& s,int& id){
    if(index<0||size_t(index)>=ext.commandIds.size())return s.say(L"插件命令不可用",true);
    return executePlugin(ext,ext.bind(ext.commandIds[index]),s,id);
}
bool executePlugin(Extension& ext,const PluginCommand& command,Session& s,int& id){
    if(s.running||!ext.enabled)return s.say(L"请停止试玩并启用插件",true);
    const auto handler=std::find(ext.commandIds.begin(),ext.commandIds.end(),command.id);
    if(!command.generation||ext.generation!=command.generation||handler==ext.commandIds.end())
        return s.say(L"插件命令已过期，请重新选择",true);
    const int index=int(handler-ext.commandIds.begin());
    try{
        // A fresh isolated VM works on a private scene copy. Failed commands
        // commit neither state nor undo records, even if several edits ran.
        Run r;
        Extension loaded;loaded.source=ext.source;
        evaluate(loaded,r,index,&ext,&s.project,s.project.space.enabled?id:s.selection);
        if(r.draft!=static_cast<const Scene&>(s.project)){
            s.mark(ext.title+" / "+ext.commands[index]);
            static_cast<Scene&>(s.project)=std::move(r.draft);
            if(s.project.space.enabled){id=r.selected;s.selection=0;}
        }
        if(s.logSink)for(auto& line:r.messages)s.notifyLog(L"[插件] "+wide(line),false);
        ext.error.clear();return s.say(L"已执行  "+wide(ext.title)+L"  /  "+wide(ext.commands[index]));
    }catch(const std::exception& e){
        ext.error=e.what();return s.say(L"插件未应用  "+wide(ext.error),true);
    }
}
} // namespace studio
