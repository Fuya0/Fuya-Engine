#include "expedition.hpp"
#include "space_game.hpp"
#include "fuya/project.hpp"
#include "fuya/gltf.hpp"
#include "fuya/rigid.hpp"

// Match fuya_lua's C++ linkage. Lua errors unwind native callback locals.
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <exception>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <functional>
#include <deque>

#include <algorithm>
#include <bit>
#include <atomic>
#include <cstring>
#include <tuple>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <set>
#include <utility>

namespace fuya::studio {
namespace {

constexpr float stepTime = 1.f / 120;
constexpr std::size_t scriptBytes = 2 * 1024 * 1024;
constexpr std::size_t sceneBytes = 32 * 1024 * 1024;
constexpr int instructions = 50000;
constexpr int sceneInstructions = 1000000;
constexpr int hookStride = 500;

bool pressed(const Pad& p,std::string_view k){
    return (k=="left"&&p.left)||(k=="right"&&p.right)||(k=="up"&&p.up)||(k=="down"&&p.down)||
        (k=="attack"&&p.attack)||(k=="dodge"&&p.dodge)||(k=="interact"&&p.interact)||
        (k=="action"&&p.action)||(k=="click"&&p.click)||(k=="sprint"&&p.sprint)||
        (k=="q"&&p.leftCam)||(k=="e"&&p.rightCam)||(k=="lock"&&p.toggleLock)||(k=="low"&&p.toggleLow);
}
struct Signal {
    int from{};
    std::string topic;
    double value{};
};
// Commands cross a fixed-step boundary. Owner zero is a host signal, never
// a mutable pointer into the editor or a script's storage.
enum class MotionOp { None,Impulse,Velocity };
struct Command {
    int owner{};
    size_t slot{};
    bool enabled{};
    std::string topic;
    double value{};
    MotionOp motion{};
    PhysicsBackend backend{};
    V3 vector{};
};
constexpr size_t maxCommands=64;
std::uint64_t nextGeneration(){
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1,std::memory_order_relaxed);
}
struct Context {
    // Own the runtime definition, including Lua sources for subsequent scenes.
    // Never retain references into the editor's mutable document.
    std::shared_ptr<const Project> project;
    const Scene* scene{};
    World world;
    rigid::State physics;
    physics::Simulation bodies;
    std::vector<Signal> signals;
    std::vector<int> hits;
    Entity* entity(int id){
        for(auto& e:world.entities)if(e.id==id)return &e;
        return nullptr;
    }
    bool exists(int id)const{
        if(world.space.enabled)return world.space.find(id)!=nullptr;
        for(auto& e:world.entities)if(e.id==id)return true;
        return false;
    }
    bool publish(int source,std::string_view topic,double payload){
        if(topic.empty()||topic.size()>255||topic.find('\0')!=topic.npos||!std::isfinite(payload)||signals.size()>=256)return false;
        signals.push_back({source,std::string(topic),payload});return true;
    }
    std::vector<Command> requests;
    Component* component(int id,size_t slot){
        if(world.space.enabled){
            auto* o=world.space.find(id);
            return o&&slot<o->behaviors.size()?&o->behaviors[slot]:nullptr;
        }
        auto* e=entity(id);
        return e&&slot<e->behaviors.size()?&e->behaviors[slot]:nullptr;
    }
    bool switchable(int id,size_t slot)const{
        if(!scene)return false;
        auto canToggle=[&](const auto* object){
            if(!object||slot>=object->behaviors.size())return false;
            const auto& b=object->behaviors[slot];
            if(b.kind==ComponentKind::Script){
                auto* code=project->asset(b.script);
                return code&&code->kind==Kind::Lua;
            }
            return b.kind==ComponentKind::Spin||
                   b.kind==ComponentKind::Label||b.kind==ComponentKind::Logic;
        };
        if(world.space.enabled)return world.space.scripted&&canToggle(scene->space.find(id));
        for(const auto& e:scene->entities)if(e.id==id)return canToggle(&e);
        return false;
    }
    SubmitResult schedule(std::vector<Command>& queue,int id,size_t slot,bool enabled){
        if(!component(id,slot))return SubmitResult::StaleHandle;
        if(!switchable(id,slot))return SubmitResult::Structural;
        for(auto& c:queue)if(c.motion==MotionOp::None&&c.owner==id&&c.slot==slot){
            c.enabled=enabled;return SubmitResult::Queued;
        }
        if(queue.size()>=maxCommands)return SubmitResult::Full;
        queue.push_back({id,slot,enabled,{},0});
        return SubmitResult::Queued;
    }
    void apply(const std::vector<Command>& commands){
        for(auto& c:commands){
            if(c.motion!=MotionOp::None)continue;
            if(!c.owner){publish(0,c.topic,c.value);continue;}
            if(auto* b=component(c.owner,c.slot)){
                if(auto* o=world.space.find(c.owner))remember(*o);
                b->enabled=c.enabled;
            }
        }
    }
    Vec2 cursor;
    int nextScene{}, previousScore{};
    // Journal only writes made to existing objects. Static geometry never
    // needs a deep copy in the 120 Hz script rollback path.
    int nextObject{1}, firstSpawn{};
    std::vector<int> order;
    std::map<int,Object3D> changes;
    void remember(const Object3D& o){
        if(o.id<firstSpawn)changes.try_emplace(o.id,o);
    }
    void beginWrites(){
        changes.clear();order.clear();
        firstSpawn=nextObject;
        for(auto& o:world.space.objects)order.push_back(o.id);
    }
    void rollback(){
        auto& space=world.space;
        std::vector<Object3D> restored;restored.reserve(order.size());
        for(int id:order){
            auto it=changes.find(id);
            if(it!=changes.end())restored.push_back(std::move(it->second));
            else if(auto* o=space.find(id))restored.push_back(std::move(*o));
        }
        space.objects=std::move(restored);
        nextObject=firstSpawn;
    }
    bool resetRun{};
    Pad pad;
    float dt{stepTime};
    int width{}, height{};
    std::size_t bytes{};
    int budget{sceneInstructions};
    // Each run chooses its own sequence. Reinstantiating the scene for a seek
    // reuses this seed, including math.random() calls made by the Lua chunk.
    lua_Integer randomSeed{std::chrono::steady_clock::now().time_since_epoch().count()};
    lua_Integer randomSequence{};
    std::vector<std::string> audio;

    bool powertrain(int id,float command){
        auto* o=world.space.find(id);
        if(!o||!o->drive.initialized||!std::isfinite(command)||command!=std::floor(command)||command<0||command>4)
            return false;
        remember(*o);
        auto& d=o->drive;
        switch(int(command)){
        case 0:case 1:d.locked=command!=0;break;
        case 2:case 3:d.low=command==3;break;
        case 4:d.engine=d.suspension=d.steering=d.impact=d.heat=0;break;
        }
        return true;
    }
    bool release(int id){
        if(!bodies.releaseJoint(id))return false;
        if(auto* o=world.space.find(id)){
            remember(*o);
            for(auto& c:o->behaviors)if(c.kind==ComponentKind::Joint)c.enabled=false;
        }
        return true;
    }
    void play(std::string_view name) {
        if (name.empty() || world.sounds.size() >= 32) return;
        const auto found = std::find(audio.begin(), audio.end(), name);
        if (found != audio.end()) world.sounds.push_back(*found);
    }

    void add(int amount) {
        world.score = static_cast<int>(std::clamp<long long>(
            static_cast<long long>(world.score) + amount, 0, std::numeric_limits<int>::max()));
        world.totalScore = static_cast<int>(std::min<long long>(
            static_cast<long long>(previousScore) + world.score, std::numeric_limits<int>::max()));
    }
};

void number(lua_State* L, const char* key, lua_Number value) {
    lua_pushnumber(L, value);
    lua_setfield(L, -2, key);
}

void boolean(lua_State* L, const char* key, bool value) {
    lua_pushboolean(L, value);
    lua_setfield(L, -2, key);
}

void text(lua_State* L, const char* key, const std::string& value) {
    lua_pushlstring(L, value.data(), value.size());
    lua_setfield(L, -2, key);
}

void pushEntity(lua_State* L, const Entity& e) {
    number(L, "id", e.id);
    number(L, "parent", e.parent);
    number(L, "prefab", e.prefab);
    number(L, "target", e.target);
    boolean(L, "ui", screenSpace(e));
    text(L, "name", e.name);
    number(L, "x", e.x);
    number(L, "y", e.y);
    number(L, "w", e.w);
    number(L, "h", e.h);
    number(L, "angle", e.angle);
    number(L, "vx", e.vx);
    number(L, "vy", e.vy);
    number(L, "gravity", e.gravity);
    number(L, "speed", e.speed);
    number(L, "color", e.color);
    text(L, "text", e.text);
    boolean(L, "visible", e.visible);
    boolean(L, "control", e.control);
    boolean(L, "body", e.body);
    boolean(L, "collider", e.collider);
    boolean(L, "pickup", e.pickup);
    boolean(L, "hazard", e.hazard);
    boolean(L, "bounce", e.bounce);
    number(L, "spin", e.spin);
    number(L, "mass", e.mass);
    number(L, "friction", e.friction);
    number(L, "restitution", e.restitution);
    boolean(L, "launcher", e.launcher);
    boolean(L, "explosive", e.explosive);
    boolean(L, "dynamic", e.rigid == Rigid::Dynamic);
}

float readNumber(lua_State* L, const char* key, float low = -1000000, float high = 1000000) {
    const auto type = lua_getfield(L, -1, key);
    const auto value = lua_tonumber(L, -1);
    if (type != LUA_TNUMBER || !std::isfinite(value) || value < low || value > high)
        luaL_error(L, "invalid self.%s", key);
    lua_pop(L, 1);
    return static_cast<float>(value);
}

void readEntity(lua_State* L, Entity& e) {
    e.x = readNumber(L, "x");
    e.y = readNumber(L, "y");
    e.w = readNumber(L, "w", .01f);
    e.h = readNumber(L, "h", .01f);
    e.angle = readNumber(L, "angle");
    e.vx = readNumber(L, "vx");
    e.vy = readNumber(L, "vy");
    e.gravity = readNumber(L, "gravity");
    e.spin = readNumber(L, "spin");
    e.speed = readNumber(L, "speed", 0);
    e.color = static_cast<unsigned>(readNumber(L, "color", 0, 16777215.f));
    if (lua_getfield(L, -1, "visible") != LUA_TBOOLEAN) luaL_error(L, "invalid self.visible");
    e.visible = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    if (lua_getfield(L, -1, "text") != LUA_TSTRING || lua_rawlen(L, -1) > 4096)
        luaL_error(L, "invalid self.text (maximum 4096 bytes)");
    e.text.assign(lua_tostring(L, -1), lua_rawlen(L, -1));
    lua_pop(L, 1);
}

// Each attached component has a private VM and a persistent self table.
#include "script_state.inl"

// Run setup, field marshalling and callback code under the same protected call:
// a script exhausting its quota can also leave no space for the next field write.
class Script {
    Context& ctx_;
    lua_State* L_{};
    std::size_t bytes_{};
    int remaining_{};
    std::chrono::steady_clock::time_point deadline_;
    Entity* entity_{};
    const Entity* other_{};
    const Asset* source_{};
    int table_{LUA_NOREF};
    int state_{LUA_NOREF};
    std::string_view seed_;
    std::string* snapshot_{};

    static void checkRoot(lua_State* L) {
        auto base = lua_gettop(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, script(L).state_);
        if (lua_getglobal(L, "fuya") != LUA_TTABLE ||
            lua_getfield(L, -1, "state") != LUA_TTABLE || !lua_rawequal(L, -1, -3))
            luaL_error(L, "assign fields of fuya.state; do not replace the table");
        lua_settop(L, base);
    }

    static int encode(lua_State* L) {
        checkRoot(L);
        auto& vm = script(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, vm.state_);
        lua_pushnil(L);
        if (!lua_next(L, -2)) {
            *vm.snapshot_ = "1.";
            return 0;
        }
        lua_pop(L, 3);
        script_state::Writer{L, *vm.snapshot_}.write();
        return 0;
    }
    static int decode(lua_State* L) {
        script_state::Reader{L, script(L).seed_}.read();
        return 0;
    }

    static Script& script(lua_State* L) {
        void* data{};
        lua_getallocf(L, &data);
        return *static_cast<Script*>(data);
    }

    static void* allocate(void* data, void* ptr, std::size_t oldSize, std::size_t size) {
        auto& s = *static_cast<Script*>(data);
        if (!ptr) oldSize = 0; // Lua uses osize as a type tag for fresh allocations.
        auto& allocations=MemoryScope::ledger(MemoryTag::Script);
        if (size > oldSize && (size - oldSize > scriptBytes - s.bytes_ ||
                               size - oldSize > sceneBytes - s.ctx_.bytes)){allocations.fail();return nullptr;}
        void* result{};
        if (size == 0) std::free(ptr);
        else {
            result = std::realloc(ptr, size);
            if (!result){allocations.fail();return nullptr;}
        }
        allocations.resize(oldSize,size);
        s.bytes_ = s.bytes_ - oldSize + size;
        s.ctx_.bytes = s.ctx_.bytes - oldSize + size;
        return result;
    }

    // Lua throws its internal error record as a pointer in C++ builds.
    // Do not intercept it. Translate only exceptions from the host.
    template<lua_CFunction Fn, bool native = true>
    static int guarded(lua_State* L) {
        try {
            // C++ callbacks can do substantial work between Lua count hooks.
            if constexpr (native) charge(L, 16);
            return Fn(L);
        } catch (const std::exception&) {
            return luaL_error(L, "native script operation failed");
        }
    }

    static void hook(lua_State* L, lua_Debug*) { charge(L, hookStride); }
    static void charge(lua_State* L, int cost) {
        auto& s = script(L);
        s.remaining_ -= cost;
        s.ctx_.budget -= cost;
        if (s.remaining_ <= 0 || s.ctx_.budget <= 0) luaL_error(L, "instruction limit exceeded");
        if (std::chrono::steady_clock::now() >= s.deadline_) luaL_error(L, "script time limit exceeded");
    }

    static int repeat(lua_State* L) {
        // Native library work does not consume VM instructions. Bound the
        // iteration count separately, even if the result would be empty.
        if (luaL_checkinteger(L, 2) > static_cast<lua_Integer>(scriptBytes))
            return luaL_error(L, "string repetition limit exceeded");
        const int argc = lua_gettop(L);
        lua_pushvalue(L, lua_upvalueindex(1));
        lua_insert(L, 1);
        lua_call(L, argc, 1);
        return 1;
    }

    // Never call the process stdout/stderr from an embedded script. Format
    // only primitive values and type names, with bounded stack storage.
    static int console(lua_State* L,bool warning) {
        auto& s=script(L);
        auto& messages=s.ctx_.world.console;
        if(messages.size()>=16)return 0;
        char data[768];
        std::size_t used=0;
        const auto append=[&](std::string_view value){
            auto count=std::min(value.size(),sizeof(data)-used);
            if(count<value.size())
                while(count&&(static_cast<unsigned char>(value[count])&0xc0)==0x80)--count;
            for(char ch:value.substr(0,count))data[used++]=ch=='\0'||ch=='\r'||ch=='\n'?' ':ch;
        };
        if(s.entity_)append(s.entity_->script);
        else if(s.source_)append(s.source_->name);
        append("  ");
        for(int i=1;i<=lua_gettop(L)&&used<sizeof(data);++i){
            if(i!=1)append("  ");
            const int kind=lua_type(L,i);
            if(kind==LUA_TSTRING||kind==LUA_TNUMBER){
                std::size_t size{};
                const char* str=lua_tolstring(L,i,&size);
                if(str)append({str,size});
            }else if(kind==LUA_TBOOLEAN)append(lua_toboolean(L,i)?"true":"false");
            else append(lua_typename(L,kind));
        }
        messages.push_back({warning,std::string(data,used)});
        return 0;
    }
    static int logLine(lua_State* L) {return console(L,false);}
    static int logWarning(lua_State* L) {return console(L,true);}

    static int key(lua_State* L) {
        const auto& pad = script(L).ctx_.pad;
        const std::string_view name = luaL_checkstring(L, 1);
        lua_pushboolean(L,pressed(pad,name));
        return 1;
    }

    static Context& action(lua_State* L) {
        auto& s = script(L);
        if(s.cleanup_)luaL_error(L,"teardown cannot modify the retiring world");
        if (!s.entity_&&!s.owner3D_) luaL_error(L, "game actions require an update or collision callback");
        return s.ctx_;
    }

    // Each component has an isolated VM. Object handles are stable IDs, never
    // pointers into a vector that a Lua callback may resize or erase.
    int owner3D_{};
    size_t slot3D_{};
    const char* method_{};
    bool cleanup_{},postPhysics_{};
    const Signal* signal_{};
    const physics::Contact* contact_{};
    static Context& spatial(lua_State* L) {
        auto& c=action(L);
        if(!c.world.space.enabled||!c.world.space.scripted)
            luaL_error(L,"this API requires a scripted 3D scene");
        return c;
    }
    static int handle(lua_State* L,int index) {
        auto id=luaL_checkinteger(L,index);
        if(id<=0||!std::in_range<int>(id))luaL_error(L,"invalid object ID");
        return int(id);
    }
    static float field(lua_State* L,int t,const char* key,float previous,float low=-1e6f,float high=1e6f) {
        const int kind=lua_getfield(L,t,key);
        const auto n=lua_tonumber(L,-1);
        lua_pop(L,1);
        if(kind==LUA_TNIL)return previous;
        if(kind!=LUA_TNUMBER||!std::isfinite(n)||n<low||n>high)
            luaL_error(L,"invalid field %s",key);
        return float(n);
    }
    static bool flag(lua_State* L,int t,const char* key,bool previous){
        const int kind=lua_getfield(L,t,key);
        bool v=lua_toboolean(L,-1)!=0;
        lua_pop(L,1);
        if(kind==LUA_TNIL)return previous;
        if(kind!=LUA_TBOOLEAN)luaL_error(L,"expected boolean %s",key);
        return v;
    }
    static void stringField(lua_State* L,int t,const char* key,std::string& into,size_t limit=128){
        if(lua_getfield(L,t,key)!=LUA_TNIL){
            size_t n{};
            const char* v=lua_tolstring(L,-1,&n);
            if(!v||n>limit||std::memchr(v,0,n))luaL_error(L,"invalid string %s",key);
            into.assign(v,n);
        }
        lua_pop(L,1);
    }
    static constexpr const char* shapes[]={"box","sphere","cylinder","crystal","ring","model","pyramid","pilot"};
    static void describe(lua_State* L,const Object3D& o){
        number(L,"id",o.id);text(L,"name",o.name);
        if(size_t(o.shape)>=std::size(shapes))luaL_error(L,"unknown 3D shape");
        lua_pushstring(L,shapes[int(o.shape)]);lua_setfield(L,-2,"shape");
        number(L,"x",o.pos.x);number(L,"y",o.pos.y);number(L,"z",o.pos.z);
        number(L,"sx",o.size.x);number(L,"sy",o.size.y);number(L,"sz",o.size.z);
        number(L,"rx",o.rotation.x);number(L,"ry",o.rotation.y);number(L,"rz",o.rotation.z);
        number(L,"color",float(o.color));number(L,"glow",o.glow);
        number(L,"metallic",o.metallic);number(L,"roughness",o.roughness);
        boolean(L,"visible",o.visible);text(L,"clip",o.clip);text(L,"mesh",o.mesh);
        number(L,"animationSpeed",o.animationSpeed);
    }
    static void patch(lua_State* L,int t,Object3D& o){
        luaL_checktype(L,t,LUA_TTABLE);
        stringField(L,t,"name",o.name);
        if(o.name.empty())luaL_error(L,"object needs a name");
        if(lua_getfield(L,t,"shape")!=LUA_TNIL){
            const std::string_view name=luaL_checkstring(L,-1);
            int i=0;
            while(i<8&&shapes[i]!=name)++i;
            if(i==8)luaL_error(L,"unknown 3D shape");
            o.shape=Mesh3D(i);
        }
        lua_pop(L,1);
        o.pos={field(L,t,"x",o.pos.x),field(L,t,"y",o.pos.y),field(L,t,"z",o.pos.z)};
        o.size={field(L,t,"sx",o.size.x,.01f,1000),field(L,t,"sy",o.size.y,.01f,1000),field(L,t,"sz",o.size.z,.01f,1000)};
        o.rotation={field(L,t,"rx",o.rotation.x),field(L,t,"ry",o.rotation.y),field(L,t,"rz",o.rotation.z)};
        o.color=unsigned(field(L,t,"color",float(o.color),0,16777215));
        o.visible=flag(L,t,"visible",o.visible);
        o.glow=field(L,t,"glow",o.glow,0,10);
        o.metallic=field(L,t,"metallic",o.metallic,0,1);
        o.roughness=field(L,t,"roughness",o.roughness,0,1);
        o.animationSpeed=field(L,t,"animationSpeed",o.animationSpeed,0,8);
        stringField(L,t,"mesh",o.mesh,512);
        if(o.shape==Mesh3D::Model){
            auto* a=script(L).ctx_.project->asset(o.mesh);
            if(!a||a->kind!=Kind::Mesh)luaL_error(L,"mesh asset not imported");
        }
        const auto old=o.clip.size();
        if(lua_getfield(L,t,"clip")!=LUA_TNIL){
            size_t n{};
            const char* v=luaL_checklstring(L,-1,&n);
            if(n>256||std::memchr(v,0,n))luaL_error(L,"invalid animation");
            if(old!=n||o.clip!=std::string_view(v,n)){o.clip.assign(v,n);o.animTime=0;}
        }
        lua_pop(L,1);
    }
    static int spawn3D(lua_State* L){
        auto& c=spatial(L);
        auto& objects=c.world.space.objects;
        if(objects.size()>=physics::maxBodies||c.nextObject>=1000000000)return luaL_error(L,"object limit exceeded");
        auto& o=objects.emplace_back();
        o.id=c.nextObject++;o.name="Object "+std::to_string(o.id);
        patch(L,1,o);
        lua_pushinteger(L,o.id);return 1;
    }
    static int get3D(lua_State* L){
        auto* o=spatial(L).world.space.find(handle(L,1));
        if(!o)return 0;
        lua_createtable(L,0,22);describe(L,*o);return 1;
    }
    static int set3D(lua_State* L){
        auto& c=spatial(L);
        auto* o=c.world.space.find(handle(L,1));
        if(o){c.remember(*o);patch(L,2,*o);}
        lua_pushboolean(L,o!=nullptr);return 1;
    }
    static int find3D(lua_State* L){
        auto& c=spatial(L);
        const std::string_view name=luaL_checkstring(L,1);
        for(auto& o:c.world.space.objects)if(o.name==name){lua_pushinteger(L,o.id);return 1;}
        return 0;
    }
    static int destroy3D(lua_State* L){
        auto& c=spatial(L);
        int id=handle(L,1);
        auto& all=c.world.space.objects;
        for(auto it=all.begin();it!=all.end();++it)if(it->id==id){
            c.remember(*it);
            all.erase(it);
            lua_pushboolean(L,true);return 1;
        }
        lua_pushboolean(L,false);return 1;
    }
    static int touching3D(lua_State* L){
        auto& space=spatial(L).world.space;
        auto* a=space.find(handle(L,1));auto* b=space.find(handle(L,2));
        lua_pushboolean(L,a&&b&&a->visible&&b->visible&&a!=b&&
            2*std::abs(a->pos.x-b->pos.x)<=a->size.x+b->size.x&&
            2*std::abs(a->pos.y-b->pos.y)<=a->size.y+b->size.y&&
            2*std::abs(a->pos.z-b->pos.z)<=a->size.z+b->size.z);
        return 1;
    }
    static int camera3D(lua_State* L){
        auto& space=spatial(L).world.space;
        auto& cam=space.camera;
        if(!lua_isnoneornil(L,1)){
            luaL_checktype(L,1,LUA_TTABLE);
            cam.target={field(L,1,"x",cam.target.x),field(L,1,"y",cam.target.y),field(L,1,"z",cam.target.z)};
            cam.yaw=field(L,1,"yaw",cam.yaw);
            cam.pitch=field(L,1,"pitch",cam.pitch,-89,89);
            cam.distance=field(L,1,"distance",cam.distance,.5f,500);
            cam.fov=field(L,1,"fov",cam.fov,15,110);
            cam.follow=false;
            space.theme=int(field(L,1,"theme",float(space.theme),0,2));
        }
        lua_createtable(L,0,8);
        number(L,"x",cam.target.x);number(L,"y",cam.target.y);number(L,"z",cam.target.z);
        number(L,"pitch",cam.pitch);number(L,"yaw",cam.yaw);number(L,"distance",cam.distance);
        number(L,"fov",cam.fov);number(L,"theme",space.theme);return 1;
    }
    static int ui3D(lua_State* L){
        auto& items=spatial(L).world.overlay;
        int id=handle(L,1);
        auto it=std::find_if(items.begin(),items.end(),[&](const auto& i){return i.id==id;});
        if(lua_isnoneornil(L,2)){if(it!=items.end())items.erase(it);return 0;}
        luaL_checktype(L,2,LUA_TTABLE);
        if(it==items.end()){
            if(items.size()>=256)return luaL_error(L,"UI limit exceeded");
            items.emplace_back().id=id;
            it=items.end()-1;
        }
        auto& o=*it;
        o.x=field(L,2,"x",o.x);o.y=field(L,2,"y",o.y);
        o.w=field(L,2,"w",o.w,0,16384);o.h=field(L,2,"h",o.h,0,16384);
        o.size=field(L,2,"size",o.size,6,180);o.radius=field(L,2,"radius",o.radius,0,1024);
        o.color=unsigned(field(L,2,"color",float(o.color),0,16777215));
        o.alpha=field(L,2,"alpha",o.alpha,0,1);o.align=int(field(L,2,"align",float(o.align),0,2));
        o.bold=flag(L,2,"bold",o.bold);o.panel=flag(L,2,"panel",o.panel);
        o.visible=flag(L,2,"visible",o.visible);stringField(L,2,"text",o.text,1024);
        return 0;
    }
    static int parameter(lua_State* L){
        auto& s=script(L);
        const std::string_view name=luaL_checkstring(L,1);
        auto& c=action(L);
        auto* o=c.world.space.find(s.owner3D_);
        auto* e=c.entity(s.owner3D_);
        auto* list=c.world.space.enabled?(o?&o->behaviors:nullptr):(e?&e->behaviors:nullptr);
        if(list&&s.slot3D_<list->size())
            for(auto& [key,val]:(*list)[s.slot3D_].params)if(key==name){lua_pushnumber(L,val);return 1;}
        lua_pushnumber(L,luaL_optnumber(L,2,0));return 1;
    }
    static int sendSignal(lua_State* L){
        auto& c=action(L);auto& s=script(L);
        size_t len{};auto* key=luaL_checklstring(L,1,&len);
        if(!c.publish(s.owner3D_?s.owner3D_:s.entity_->id,{key,len},luaL_optnumber(L,2,1)))
            return luaL_error(L,"invalid signal or event budget exceeded");
        return 0;
    }
    static int sharedValue(lua_State* L){
        auto& map=action(L).world.variables;
        size_t len{};
        auto* key=luaL_checklstring(L,1,&len);
        if(len>255||std::memchr(key,0,len))return luaL_error(L,"invalid shared key");
        const double fallback=luaL_optnumber(L,2,0);
        double value=fallback;
        if(auto it=map.find(key);it!=map.end())value=it->second;
        lua_pushnumber(L,value);return 1;
    }
    static float scalar(lua_State* L,int i,double fallback=0){
        auto x=luaL_optnumber(L,i,fallback);
        if(!std::isfinite(x)||std::abs(x)>1e6)luaL_error(L,"physics value out of range");
        return float(x);
    }
    static V3 vectorArg(lua_State* L,int i){return {scalar(L,i),scalar(L,i+1),scalar(L,i+2)};}
    static int bodyImpulse(lua_State* L){
        auto& sim=action(L).bodies;
        lua_pushboolean(L,sim.impulse(handle(L,1),vectorArg(L,2)));return 1;
    }
    static int bodyVelocity(lua_State* L){
        auto& sim=action(L).bodies;
        int id=handle(L,1);
        if(lua_gettop(L)>1){lua_pushboolean(L,sim.velocity(id,vectorArg(L,2)));return 1;}
        const auto v=sim.velocity(id);
        lua_pushnumber(L,v.x);lua_pushnumber(L,v.y);lua_pushnumber(L,v.z);return 3;
    }
    static int bodyAngular(lua_State* L){
        auto& sim=action(L).bodies;
        auto id=handle(L,1);
        if(lua_gettop(L)>1){lua_pushboolean(L,sim.angularVelocity(id,vectorArg(L,2)));return 1;}
        auto v=sim.angularVelocity(id);
        lua_pushnumber(L,v.x);lua_pushnumber(L,v.y);lua_pushnumber(L,v.z);return 3;
    }
    static int bodyPoint(lua_State* L){
        lua_pushboolean(L,action(L).bodies.impulseAt(handle(L,1),vectorArg(L,2),vectorArg(L,5)));return 1;
    }
    static int bodyTorque(lua_State* L){
        lua_pushboolean(L,action(L).bodies.torqueImpulse(handle(L,1),vectorArg(L,2)));return 1;
    }
    static int jointMotor(lua_State* L){
        lua_pushboolean(L,action(L).bodies.motor(handle(L,1),scalar(L,2),scalar(L,3)));return 1;
    }
    static int commandVehicle(lua_State* L){
        lua_pushboolean(L,action(L).powertrain(handle(L,1),scalar(L,2)));return 1;
    }
    static int groundProbe(lua_State* L){
        const auto& field=spatial(L).world.space.terrain;
        const float x=scalar(L,1),z=scalar(L,2);
        if(!field.deformable||!field.valid()||std::max(std::abs(x),std::abs(z))>field.span*.5f)return 0;
        const auto soil=physics::soilSample(field,{x,0,z});
        lua_pushnumber(L,soil.height);lua_pushnumber(L,soil.mud);lua_pushnumber(L,soil.sink);
        lua_pushnumber(L,soil.wet);return 4;
    }
    static int jointWinch(lua_State* L){
        auto& sim=action(L).bodies;
        const int owner=handle(L,1);
        const float command=scalar(L,2);
        lua_pushboolean(L,command>=-2&&command<=2&&command==std::trunc(command)&&sim.winch(owner,command));
        return 1;
    }
    static int winchStatus(lua_State* L){
        auto& ctx=action(L);
        const int id=handle(L,1);
        for(auto& line:ctx.world.space.cables)if(line.owner==id&&line.winch){
            lua_pushboolean(L,line.attached);lua_pushnumber(L,line.length);lua_pushnumber(L,line.distance);
            lua_pushnumber(L,line.tension);lua_pushboolean(L,line.wrapped);return 5;
        }
        return 0;
    }
    static int jointRelease(lua_State* L){
        lua_pushboolean(L,action(L).release(handle(L,1)));return 1;
    }
    static int gravityY(lua_State* L){
        lua_pushboolean(L,action(L).bodies.gravity(handle(L,1),scalar(L,2)));return 1;
    }
    static int onGround(lua_State* L){
        lua_pushboolean(L,action(L).bodies.grounded(handle(L,1)));return 1;
    }
    static int raycast(lua_State* L){
        int id=action(L).bodies.raycast(vectorArg(L,1),vectorArg(L,4),scalar(L,7,1000),int(scalar(L,8)));
        if(!id)return 0;
        lua_pushinteger(L,id);return 1;
    }
    static int overlap(lua_State* L){
        auto& c=action(L);
        c.hits=c.bodies.overlap(vectorArg(L,1),scalar(L,4,1),int(scalar(L,5)));
        lua_createtable(L,int(c.hits.size()),0);
        int index=1;
        for(int id:c.hits){lua_pushinteger(L,id);lua_rawseti(L,-2,index++);}
        return 1;
    }
    static int listComponents(lua_State* L){
        auto& c=action(L);
        const auto dimension=c.world.space.enabled?ComponentSpace::Spatial:ComponentSpace::Planar;
        auto describe=[&](const ComponentDescriptor& descriptor){
            lua_createtable(L,0,7);
            lua_pushlstring(L,descriptor.key.data(),descriptor.key.size());lua_setfield(L,-2,"key");
            lua_pushstring(L,descriptor.label);lua_setfield(L,-2,"label");
            boolean(L,"needs_body",descriptor.needsBody);boolean(L,"singleton",descriptor.singleton);
        };
        if(lua_isnoneornil(L,1)){
            lua_newtable(L);int index=0;
            for(const auto& item:componentCatalog())if(item.supports(dimension)){
                describe(item);lua_rawseti(L,-2,++index);
            }
            return 1;
        }
        const int id=handle(L,1);
        if(!c.exists(id))return luaL_error(L,"unknown component owner");
        lua_newtable(L);
        for(size_t i=0;;++i){
            const auto* b=c.component(id,i);
            if(!b)break;
            const auto* desc=describeComponent(b->kind);
            if(!desc)return luaL_error(L,"unknown component kind");
            describe(*desc);boolean(L,"enabled",b->enabled);boolean(L,"switchable",c.switchable(id,i));
            lua_createtable(L,0,int(b->params.size()));
            for(const auto& [key,value]:b->params)number(L,key.c_str(),value);
            lua_setfield(L,-2,"params");
            lua_rawseti(L,-2,lua_Integer(i+1));
        }
        return 1;
    }
    static int componentEnabled(lua_State* L){
        auto& ctx=action(L);
        auto* b=ctx.component(handle(L,1),size_t(handle(L,2)-1));
        if(!b)return 0;
        lua_pushboolean(L,b->enabled);return 1;
    }
    static int enableComponent(lua_State* L){
        auto& ctx=action(L);
        luaL_checktype(L,3,LUA_TBOOLEAN);
        auto result=ctx.schedule(ctx.requests,handle(L,1),size_t(handle(L,2)-1),lua_toboolean(L,3)!=0);
        lua_pushboolean(L,result==SubmitResult::Queued);return 1;
    }
    static int invokeComponent(lua_State* L){
        auto& s=script(L);
        s.globals();
        auto call=[&](const char* function,bool optional){
            auto& space=s.ctx_.world.space;
            auto* o=space.enabled?space.find(s.owner3D_):nullptr;
            Entity* e=space.enabled?nullptr:s.ctx_.entity(s.owner3D_);
            if(!o&&!e&&!s.cleanup_)return;
            if(lua_getglobal(L,function)==LUA_TNIL&&optional){lua_pop(L,1);return;}
            lua_rawgeti(L,LUA_REGISTRYINDEX,s.table_);
            if(o)describe(L,*o);
            else if(e)pushEntity(L,*e);
            else number(L,"id",s.owner3D_);
            number(L,"slot",double(s.slot3D_+1));
            if(auto* sig=s.signal_){
                lua_pushlstring(L,sig->topic.data(),sig->topic.size());
                lua_pushnumber(L,sig->value);lua_pushinteger(L,sig->from);
                lua_call(L,4,0);
            }else if(auto* hit=s.contact_){
                lua_pushinteger(L,s.owner3D_==hit->a?hit->b:hit->a);
                lua_pushboolean(L,hit->began);lua_pushnumber(L,hit->impulse);
                lua_pushnumber(L,hit->fraction);
                lua_pushnumber(L,hit->point.x);lua_pushnumber(L,hit->point.y);lua_pushnumber(L,hit->point.z);
                lua_call(L,8,0);
            }else{
                lua_pushnumber(L,s.ctx_.dt);lua_call(L,2,0);
            }
            if(e&&!s.cleanup_){lua_rawgeti(L,LUA_REGISTRYINDEX,s.table_);readEntity(L,*e);lua_pop(L,1);}
        };
        if(s.signal_)call("on_signal",true);
        else if(s.contact_)call("on_contact",true);
        else if(s.method_)call(s.method_,true);
        else call("update",false);
        checkRoot(L);
        return 0;
    }

    static int addScore(lua_State* L) {
        const auto amount = luaL_checkinteger(L, 1);
        if (!std::in_range<int>(amount)) return luaL_error(L, "score increment out of range");
        auto& ctx = action(L);
        ctx.add(static_cast<int>(amount));
        lua_pushinteger(L, ctx.world.score);
        lua_setglobal(L, "score");
        lua_pushinteger(L, ctx.world.totalScore);
        lua_setglobal(L, "total_score");
        return 0;
    }

    static int play(lua_State* L) {
        std::size_t size{};
        const char* name = luaL_checklstring(L, 1, &size);
        action(L).play({name, size});
        return 0;
    }

    static int impulse(lua_State* L) {
        auto& ctx = action(L);
        auto& s = script(L);
        if(!s.entity_)return luaL_error(L,"apply_impulse requires a 2D body");
        const auto& e = *s.entity_;
        const auto x = luaL_checknumber(L, 1), y = luaL_checknumber(L, 2);
        if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1e6 || std::abs(y) > 1e6)
            return luaL_error(L, "apply_impulse expects two finite numbers within +/-1000000");
        if (e.rigid != Rigid::Dynamic || screenSpace(e) || (e.launcher && !ctx.world.inFlight)) return 0;
        // Apply to the persistent table so readEntity retains the new velocity
        // together with any other changes made in this same callback.
        lua_rawgeti(L, LUA_REGISTRYINDEX, s.table_);
        const auto m = std::max(.05f, e.mass);
        number(L, "vx", std::clamp(readNumber(L,"vx") + x/m, -6000., 6000.));
        number(L, "vy", std::clamp(readNumber(L,"vy") + y/m, -6000., 6000.));
        return 0;
    }

    static int queueEffect(lua_State* L, int n) {
        auto& ctx = action(L);
        if(!script(L).entity_)return luaL_error(L,"effect requires a 2D emitter");
        auto& pending = ctx.physics.pending;
        if (pending.size() >= 256) return luaL_error(L, "effect limit exceeded");
        pending.push_back({script(L).entity_->id, n});
        return 0;
    }
    static int explode(lua_State* L) { return queueEffect(L, -1); }
    static int emit(lua_State* L) {
        const auto n = luaL_checkinteger(L, 1);
        if (n < 0 || n > 512) return luaL_error(L, "emit expects an integer from 0 to 512");
        return queueEffect(L, static_cast<int>(n));
    }

    static int gotoScene(lua_State* L) {
        const auto id = luaL_checkinteger(L, 1);
        if (!lua_isnoneornil(L, 2)) luaL_checktype(L, 2, LUA_TBOOLEAN);
        auto& ctx = action(L);
        if (!std::in_range<int>(id) || !ctx.project->scene(static_cast<int>(id)))
            return luaL_error(L, "goto_scene expects an existing scene ID");
        // Queue the first request. It must not destroy the VM inside a callback,
        // and a failed update must not subsequently change the scene.
        if (!ctx.nextScene) {
            ctx.nextScene = static_cast<int>(id);
            ctx.resetRun = lua_toboolean(L, 2) != 0;
        }
        return 0;
    }

    static int win(lua_State* L) { action(L).world.phase = Phase::Won; return 0; }
    static int lose(lua_State* L) { action(L).world.phase = Phase::Lost; return 0; }

    void globals() {
        lua_pushglobaltable(L_);
        number(L_, "mouse_x", ctx_.pad.mx);
        number(L_, "mouse_y", ctx_.pad.my);
        number(L_, "world_x", ctx_.cursor.x);
        number(L_, "world_y", ctx_.cursor.y);
        number(L_, "total_time", ctx_.world.totalTime);
        const auto& w = ctx_.world;
        if (w.expedition.player) {
            if (auto* hero = w.space.find(w.expedition.player)) {
                auto& space=w.space;
                auto world=space.absolute(hero->pos);
                number(L_, "absolute_x",world.x);number(L_, "absolute_y",world.y);number(L_, "absolute_z",world.z);
                number(L_, "origin_shifts",space.shifts);
                number(L_, "player_x", space.terrain.offsetX+hero->pos.x);
                number(L_, "player_y", hero->pos.y);
                number(L_, "player_z", space.terrain.offsetZ+hero->pos.z);
            }
            lua_pushinteger(L_, w.journal.node);
            lua_setfield(L_, -2, "quest_id");
            lua_pushinteger(L_, w.expedition.checkpoint);
            lua_setfield(L_, -2, "checkpoint_id");
        }
        number(L_, "shots", ctx_.world.shots);
        number(L_, "detonations", ctx_.world.detonations);
        boolean(L_, "in_flight", ctx_.world.inFlight);
        boolean(L_, "aiming", ctx_.world.aiming);
        lua_pushinteger(L_, ctx_.world.totalScore);
        lua_setfield(L_, -2, "total_score");
        lua_pushinteger(L_, ctx_.world.sceneId);
        lua_setfield(L_, -2, "scene_id");
        number(L_, "width", ctx_.width);
        number(L_, "height", ctx_.height);
        number(L_, "time", ctx_.world.time);
        lua_pushinteger(L_, ctx_.world.score);
        lua_setfield(L_, -2, "score");
        lua_pushinteger(L_, ctx_.world.lives);
        lua_setfield(L_, -2, "lives");
        lua_pop(L_, 1);
    }

    static int syntax(lua_State* L) {
        const auto& asset = *script(L).source_;
        std::string_view source(asset.data);
        if (source.starts_with("\xEF\xBB\xBF")) source.remove_prefix(3);
        if (luaL_loadbufferx(L, source.data(), source.size(), asset.name.c_str(), "t") != LUA_OK)
            return lua_error(L);
        return 0;
    }

    static int seedRandom(lua_State* L) {
        if (!lua_gettop(L)) {
            auto& context = script(L).ctx_;
            lua_pushinteger(L, context.randomSeed);
            lua_pushinteger(L, ++context.randomSequence);
        }
        const int count = lua_gettop(L);
        lua_pushvalue(L, lua_upvalueindex(1));
        lua_insert(L, 1);
        lua_call(L, count, 2); // Explicit math.randomseed(a [,b]) keeps Lua semantics.
        return 2;
    }

    static int load(lua_State* L) {
        auto& s = script(L);
        // Build a new global table from an allowlist. No io, os, package, debug,
        // dynamic loaders, coroutine, pcall or user-controlled metatables.
        luaopen_base(L);
        lua_newtable(L);
        for (const char* name : {"assert", "error", "ipairs", "next", "pairs",
                                 "select", "tonumber", "tostring", "type"}) {
            lua_getfield(L, -2, name);
            lua_setfield(L, -2, name);
        }
        lua_rawseti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
        lua_pop(L, 1);
        luaopen_math(L);
        lua_getfield(L, -1, "randomseed");
        lua_pushcclosure(L, guarded<seedRandom>, 1);
        lua_setfield(L, -2, "randomseed");
        lua_getfield(L, -1, "randomseed");
        lua_call(L, 0, 0);
        lua_setglobal(L, "math");
        luaopen_string(L);
        for (const char* name : {"dump", "find", "gmatch", "gsub", "match", "pack", "packsize", "unpack"}) {
            lua_pushnil(L);
            lua_setfield(L, -2, name);
        }
        lua_getfield(L, -1, "rep");
        lua_pushcclosure(L, guarded<repeat>, 1);
        lua_setfield(L, -2, "rep");
        lua_setglobal(L, "string");
        lua_register(L, "print", guarded<logLine>);
        lua_register(L, "warn", guarded<logWarning>);
        lua_register(L, "key", guarded<key>);
        lua_register(L, "add_score", guarded<addScore>);
        lua_register(L, "play", guarded<play>);
        lua_register(L, "win", guarded<win>);
        lua_register(L, "apply_impulse", guarded<impulse>);
        lua_register(L, "explode", guarded<explode>);
        lua_register(L, "emit", guarded<emit>);
        lua_register(L, "goto_scene", guarded<gotoScene>);
        lua_register(L, "lose", guarded<lose>);
        lua_register(L,"param",guarded<parameter>);
        lua_register(L,"send_signal",guarded<sendSignal>);
        lua_register(L,"shared_value",guarded<sharedValue>);
        lua_register(L,"body_impulse",guarded<bodyImpulse>);
        lua_register(L,"body_velocity",guarded<bodyVelocity>);
        lua_register(L,"body_angular",guarded<bodyAngular>);
        lua_register(L,"body_impulse_at",guarded<bodyPoint>);
        lua_register(L,"body_torque_impulse",guarded<bodyTorque>);
        lua_register(L,"joint_motor",guarded<jointMotor>);
        lua_register(L,"joint_winch",guarded<jointWinch>);
        lua_register(L,"vehicle_command",guarded<commandVehicle>);
        lua_register(L,"terrain_sample",guarded<groundProbe>);
        lua_register(L,"winch_status",guarded<winchStatus>);
        lua_register(L,"joint_release",guarded<jointRelease>);
        lua_register(L,"body_gravity",guarded<gravityY>);
        lua_register(L,"body_grounded",guarded<onGround>);
        lua_register(L,"raycast",guarded<raycast>);
        lua_register(L,"overlap",guarded<overlap>);
        lua_register(L,"get3d",guarded<get3D>);
        lua_register(L,"set3d",guarded<set3D>);
        lua_register(L,"find3d",guarded<find3D>);
        lua_register(L,"spawn3d",guarded<spawn3D>);
        lua_register(L,"destroy3d",guarded<destroy3D>);
        lua_register(L,"touching3d",guarded<touching3D>);
        lua_register(L,"camera3d",guarded<camera3D>);
        lua_register(L,"ui3d",guarded<ui3D>);
        s.globals();
        // Seed before executing the chunk so local aliases and migration
        // code see the restored table on their very first access.
        lua_newtable(L);
        if (s.seed_.empty()) lua_newtable(L);
        else decode(L);
        lua_pushvalue(L, -1);
        s.state_ = luaL_ref(L, LUA_REGISTRYINDEX);
        lua_setfield(L, -2, "state");
        lua_pushinteger(L,runtimeApiVersion);lua_setfield(L,-2,"api_version");
        lua_pushcfunction(L,guarded<listComponents>);lua_setfield(L,-2,"components");
        lua_pushcfunction(L,guarded<sendSignal>);lua_setfield(L,-2,"send_signal");
        lua_pushcfunction(L,guarded<sharedValue>);lua_setfield(L,-2,"shared_value");
        lua_pushcfunction(L,guarded<componentEnabled>);lua_setfield(L,-2,"component_enabled");
        lua_pushcfunction(L,guarded<enableComponent>);lua_setfield(L,-2,"set_enabled");
        lua_setglobal(L, "fuya");
        lua_newtable(L);
        s.table_ = luaL_ref(L, LUA_REGISTRYINDEX);
        syntax(L);
        lua_call(L, 0, 0);
        checkRoot(L);
        if (lua_getglobal(L, "update") != LUA_TFUNCTION)
            return luaL_error(L, "expected function update(self, dt)");
        for(const char* name:{"on_attach","on_enable","on_disable","on_destroy","post_physics","on_contact","on_signal"}){
            auto type=lua_getglobal(L,name);
            if(type!=LUA_TNIL&&type!=LUA_TFUNCTION)return luaL_error(L,"%s must be a function",name);
            if(type==LUA_TFUNCTION&&std::string_view(name)=="post_physics")s.postPhysics_=true;
            lua_pop(L,1);
        }
        const auto collision = lua_getglobal(L, "on_collision");
        if (collision != LUA_TNIL && collision != LUA_TFUNCTION)
            return luaL_error(L, "on_collision must be a function");
        return 0;
    }

    static int invoke(lua_State* L) {
        auto& s = script(L);
        const auto type = lua_getglobal(L, s.other_ ? "on_collision" : "update");
        if (s.other_ && type == LUA_TNIL) return 0;
        s.globals();
        lua_rawgeti(L, LUA_REGISTRYINDEX, s.table_);
        pushEntity(L, *s.entity_);
        if (s.other_) {
            lua_createtable(L, 0, 20);
            pushEntity(L, *s.other_);
        } else lua_pushnumber(L, s.ctx_.dt);
        lua_call(L, 2, 0);
        lua_rawgeti(L, LUA_REGISTRYINDEX, s.table_);
        readEntity(L, *s.entity_);
        return 0;
    }

    template<lua_CFunction Fn> bool run(std::string& error) {
        remaining_ = instructions;
        deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        lua_sethook(L_, hook, LUA_MASKCOUNT, hookStride);
        lua_pushcfunction(L_, (guarded<Fn, false>));
        const auto status = lua_pcall(L_, 0, 0, 0);
        lua_sethook(L_, nullptr, 0, 0);
        if (status == LUA_OK) return true;
        std::size_t n{};
        const auto* msg = lua_type(L_, -1) == LUA_TSTRING ? lua_tolstring(L_, -1, &n) : nullptr;
        error = msg ? std::string(msg, std::min<std::size_t>(n, 512)) : "Lua script error";
        lua_settop(L_, 0);
        return false;
    }

public:
    explicit Script(Context& context) : ctx_(context) {}
    Script(const Script&) = delete;
    Script& operator=(const Script&) = delete;
    ~Script() { if (L_) lua_close(L_); }

    bool save(std::string& bytes, std::string& error) {
        bytes.clear();
        snapshot_ = &bytes;
        bool ok = run<encode>(error);
        snapshot_ = nullptr;
        return ok;
    }

    // Validate dormant scenes too. Do not run any project code here.
    bool validate(std::string_view seed, std::string& error) {
        L_ = lua_newstate(allocate, this);
        if (!L_) { error = "Lua memory limit"; return false; }
        seed_ = seed;
        return run<decode>(error);
    }

    bool compile(const Asset& asset, std::string& error, bool syntaxOnly = false,
                 std::string_view seed = {}) {
        L_ = lua_newstate(allocate, this);
        if (!L_) { error = "Lua memory limit"; return false; }
        seed_ = seed;
        source_ = &asset;
        const bool ok = syntaxOnly ? run<syntax>(error) : run<load>(error);
        seed_ = {};
        source_ = nullptr;
        return ok;
    }

    bool touched{};
    bool postPhysics()const{return postPhysics_;}
    bool callComponent(int id,size_t slot,std::string& error,const Signal* signal=nullptr,
                       const physics::Contact* hit=nullptr,const char* method=nullptr,bool cleanup=false){
        touched=true;
        method_=method;cleanup_=cleanup;
        owner3D_=id;slot3D_=slot;signal_=signal;contact_=hit;
        const bool ok=run<invokeComponent>(error);
        owner3D_=0;signal_=nullptr;contact_=nullptr;method_=nullptr;cleanup_=false;return ok;
    }
    bool call(Entity& entity, const Entity* other, std::string& error) {
        touched=true;
        entity_ = &entity;
        other_ = other;
        const bool ok = run<invoke>(error);
        entity_ = nullptr;
        other_ = nullptr;
        return ok;
    }
};

void constrain(float& position, float& velocity, float size, float extent, bool bounce) {
    const float margin = std::min(size, extent) * .5f;
    if (position < margin) {
        position = margin;
        if (velocity < 0) velocity = bounce ? -velocity : 0;
    } else if (position > extent - margin) {
        position = extent - margin;
        if (velocity > 0) velocity = bounce ? -velocity : 0;
    }
}

void move(Entity& e, const Context& ctx) {
    if (e.control) {
        const auto& p = ctx.pad;
        const Vec2 direction{float(p.right) - float(p.left), float(p.down) - float(p.up)};
        const auto delta = direction * (e.speed * ctx.dt / std::max(1.f, length(direction)));
        e.x += delta.x;
        e.y += delta.y;
    }
    if (e.body) {
        e.vy += e.gravity * ctx.dt;
        e.x += e.vx * ctx.dt;
        e.y += e.vy * ctx.dt;
    }
    if (e.body || e.control) {
        constrain(e.x, e.vx, e.w, static_cast<float>(ctx.width), e.bounce);
        constrain(e.y, e.vy, e.h, static_cast<float>(ctx.height), e.bounce);
    }
}

struct Bounds {
    float x, y, w, h;
    bool overlaps(Bounds b) const {
        return std::abs(x - b.x) * 2 < w + b.w && std::abs(y - b.y) * 2 < h + b.h;
    }
};

Bounds bounds(const Entity& e, float time) {
    if (e.motion == Motion::None) return {e.x, e.y, e.w, e.h};
    const auto p = pose(e, time);
    return {p.x, p.y, p.w, p.h};
}

bool solid(const Entity& e) {
    return e.visible && e.collider && !screenSpace(e);
}

bool insideButton(const Entity& e, const Pad& pad, float time) {
    const auto p = pose(e, time);
    const auto radians = p.angle * (std::numbers::pi_v<float> / 180.f);
    const auto c = std::cos(radians), s = std::sin(radians);
    const auto x = pad.mx - p.x, y = pad.my - p.y;
    return std::abs(x * c + y * s) * 2 <= p.w && std::abs(y * c - x * s) * 2 <= p.h;
}

using Contact = std::pair<int, int>;

// A mixed scene has a single integration owner. The adapter contains only
// immutable shape definitions and disposable input/output buffers. All solver
// history (including contacts and sleep) remains in Context for rollback.
struct PlanarBridge {
    struct Slot {
        size_t source{};
        bool legacy{},dynamic{},rotates{};
        NodePose initial{};
        V3 velocity{};
    };
    World projected;
    std::map<int,Slot> slots;
    rigid::Result result;
    explicit PlanarBridge(Context& ctx,std::set<int>& simulated,std::map<int,std::string>& tags){
        auto& entities=ctx.world.entities;
        for(size_t i=0;i<entities.size();++i){
            const auto& e=entities[i];
            const bool legacy=e.rigid!=Rigid::Off&&!screenSpace(e);
            if(!legacy&&!simulated.contains(e.id))continue;
            auto& entry=slots.emplace(e.id,Slot{i,legacy}).first->second;
            auto& proxy=projected.entities.emplace_back();
            proxy.id=e.id;
            if(legacy){
                simulated.insert(e.id);
                tags.emplace(e.id,"legacy");
                Component b;b.kind=ComponentKind::Body;
                b.params={{"mode",e.rigid==Rigid::Dynamic?1:0},{"shape",e.shape==Shape::Ball?1:0},
                    {"mass",std::clamp(e.mass,.05f,1000.f)},{"bounce",e.restitution},{"friction",e.friction},
                    {"rotate",1},{"angularDrag",0},{"ccd",1},{"gravity",0},{"vx",0},{"vy",0},{"wz",0}};
                proxy.behaviors.push_back(std::move(b));
            }else{
                for(auto& part:e.behaviors)if(part.kind==ComponentKind::Body||part.kind==ComponentKind::Drive||
                        part.kind==ComponentKind::Joint||part.kind==ComponentKind::Collider)
                    proxy.behaviors.push_back(part);
                for(auto& part:proxy.behaviors)if(part.enabled&&part.kind==ComponentKind::Body){
                    entry.dynamic=part.value("mode")==1;entry.rotates=part.value("rotate")!=0;
                }
            }
        }
        sync(ctx);
        ctx.bodies.reset(projected);
    }
    void sync(Context& ctx){
        for(auto& proxy:projected.entities){
            auto& slot=slots.at(proxy.id);
            const auto& e=ctx.world.entities[slot.source];
            slot.initial=slot.legacy?samplePose(e,ctx.world.time):NodePose(e);
            slot.initial.apply(proxy);
            proxy.visible=e.visible&&(!slot.legacy||!e.launcher||ctx.world.inFlight);
            slot.velocity=ctx.bodies.velocity(e.id);
            if(slot.legacy){
                auto& p=proxy.behaviors.front().params;
                p.at("gravity")=std::clamp(e.gravity+ctx.scene->acceleration,-10000.f,10000.f);
                p.at("vx")=e.vx;p.at("vy")=e.vy;p.at("wz")=e.spin;
                if(e.rigid==Rigid::Dynamic&&e.launcher)slot.velocity={e.vx,e.vy,0};
            }
        }
    }
    // Legacy script calls write velocities to Entity. Mirror only explicit
    // edits so impulses from Body graph nodes are never overwritten.
    static void importVelocity(Context& ctx,const Entity& e,float vx,float vy,float spin){
        if(e.rigid!=Rigid::Dynamic)return;
        if(e.vx!=vx||e.vy!=vy)ctx.bodies.velocity(e.id,{e.vx,e.vy,0});
        if(e.spin!=spin)ctx.bodies.angularVelocity(e.id,{0,0,e.spin});
    }
    void advance(Context& ctx,float dt){
        auto& world=ctx.world;
        result=rigid::advance(ctx.physics,world,*ctx.scene,ctx.width,ctx.height,ctx.pad,ctx.cursor,dt,
          [&](rigid::Result& out){
            sync(ctx);
            ctx.bodies.step(projected,ctx.pad,dt);
            for(const auto& proxy:projected.entities){
                if(!proxy.visible)continue;
                const auto& slot=slots.at(proxy.id);
                auto& e=world.entities[slot.source];
                if(!slot.legacy&&slot.dynamic){
                    e.x=proxy.x;e.y=proxy.y;e.vx=proxy.vx;e.vy=proxy.vy;
                    if(slot.rotates){e.angle=proxy.angle;e.spin=proxy.spin;}
                }else if(e.rigid==Rigid::Dynamic){
                    if(e.motion==Motion::None){
                        e.x=proxy.x;e.y=proxy.y;e.angle=proxy.angle;
                    }else{
                        e.x+=proxy.x-slot.initial.x;e.y+=proxy.y-slot.initial.y;
                        e.angle=std::remainder(e.angle+proxy.angle-slot.initial.angle,360.f);
                    }
                    e.vx=proxy.vx;e.vy=proxy.vy;e.spin=proxy.spin;
                }
            }
            // Preserve a transient CCD hit even if the pair separated again
            // during this tick. Persistent contacts must not re-fire Lua.
            auto paired=[&](int a,int b){
                const auto& left=slots.at(a);const auto& right=slots.at(b);
                if(left.legacy||right.legacy)
                    out.touching.emplace_back(std::min(left.source,right.source),std::max(left.source,right.source));
            };
            for(auto [a,b]:ctx.bodies.touching())paired(a,b);
            for(auto& event:ctx.bodies.events)if(event.began){
                paired(event.a,event.b);
                const auto& a=slots.at(event.a);const auto& b=slots.at(event.b);
                if(!a.legacy&&!b.legacy)continue;
                auto n=event.normal,p=event.point;
                if(world.contacts.size()<512)world.contacts.push_back({{p.x,p.y},{n.x,n.y},event.impulse});
                if(event.impulse<=0)continue;
                auto v=a.velocity-b.velocity;
                const float incoming=std::abs(v.x*n.x+v.y*n.y);
                for(auto* slot:{&a,&b})if(slot->legacy){
                    const auto& e=world.entities[slot->source];
                    if(e.explosive&&incoming>=e.threshold)out.impacts.push_back(e.id);
                    else if(e.emitter!=Emitter::Off&&incoming>=std::max(35.f,e.threshold))out.bursts.push_back(e.id);
                }
            }
            std::sort(out.touching.begin(),out.touching.end());
            out.touching.erase(std::unique(out.touching.begin(),out.touching.end()),out.touching.end());
          });
        // Blast impulses and launcher recall are applied by the legacy
        // effects system after integration and must survive the next sync.
        for(const auto& proxy:projected.entities){
            const auto& slot=slots.at(proxy.id);
            if(slot.legacy&&proxy.visible)
                importVelocity(ctx,world.entities[slot.source],proxy.vx,proxy.vy,proxy.spin);
        }
    }
};

// Negative owner IDs reserve a separate namespace in the existing save file.
// A component is identified by object, asset and slot, including duplicates.
std::string componentKey(const Behavior3D& b,size_t slot){
    return b.script+"#"+std::to_string(slot);
}
template<class Accept>
std::string resolveOwner(const Project& p,int scene,int id,Accept accept){
    if(id>0){
        auto* e=script_state::owner(p,scene,id);
        return e&&accept(e->script)?e->script:"";
    }
    const auto* s=p.scene(scene);
    if(!s||id==std::numeric_limits<int>::min())return {};
    const std::vector<Component>* list=nullptr;
    if(s->space.scripted){
        if(auto* o=s->space.find(-id))list=&o->behaviors;
    }else if(!s->space.enabled){
        for(auto& e:s->entities)if(e.id==-id)list=&e.behaviors;
    }
    if(list)for(size_t i=0;i<list->size();++i){
        auto& b=(*list)[i];
        if(b.kind!=ComponentKind::Script)continue;
        auto key=componentKey(b,i);
        if(accept(key))return key;
    }
    return {};
}

} // namespace

struct Game::Impl {
    using Definition = std::shared_ptr<const Project>;
    Context ctx;
    int goal{}, initialLives{};
    double immunity{};
    std::set<Contact> contacts;
    std::vector<Bounds> boxes;
    std::vector<ParentLink> hierarchy;
    std::vector<NodePose> priorPoses;
    std::vector<std::unique_ptr<Script>> scripts;
    struct ScriptInstance {
        int owner;
        size_t slot;
        std::string key;
        std::unique_ptr<Script> vm;
        Lifecycle life{},priorLife{};
        bool lazy{},wasLazy{};
    };
    std::vector<ScriptInstance> components;
    std::uint64_t generation=nextGeneration();
    std::vector<Command> queued,delivered;

    bool invokeComponent(ScriptInstance& c,const Signal* signal=nullptr,const physics::Contact* hit=nullptr,
                         const char* method=nullptr,bool cleanup=false){
        if(!c.vm||(!cleanup&&!ctx.exists(c.owner)))return true;
        ++tickCost.luaCalls;
        std::string why;
        if(c.vm->callComponent(c.owner,c.slot,why,signal,hit,method,cleanup))return true;
        diagnostic=c.key+" / "+(method?method:signal?"on_signal":hit?"on_contact":"update")+": "+why;
        if(!cleanup){
            release(c);
            if(c.vm){c.vm.reset();--scriptCount;--liveBehaviors;}
        }
        return false;
    }
    bool dispatch(ScriptInstance& c,LifecycleEvent event,bool cleanup){
        const char* name=nullptr;
        switch(event){
        case LifecycleEvent::Attach:name="on_attach";break;
        case LifecycleEvent::Enable:name="on_enable";break;
        case LifecycleEvent::Start:name="start";break;
        case LifecycleEvent::Disable:name="on_disable";break;
        case LifecycleEvent::Destroy:name="on_destroy";break;
        }
        return invokeComponent(c,nullptr,nullptr,name,cleanup);
    }
    void release(ScriptInstance& c){
        c.life.retire([&](LifecycleEvent event){return dispatch(c,event,true);});
    }
    void shutdown(){
        if(!active)return;
        active=false;
        ctx.budget=sceneInstructions;
        for(auto i=components.rbegin();i!=components.rend();++i)release(*i);
        if(previous)previous->shutdown();
        previous.reset();
        components.clear();scripts.clear();scriptCount=0;
        queued.clear();delivered.clear();ctx.requests.clear();
        runbook={};forgetHistory();
    }
    size_t liveBehaviors{};
    bool initialize(ScriptInstance& c,const Asset& code,std::string& error){
        if(liveBehaviors>=512){error="too many active behaviors";return false;}
        auto vm=std::make_unique<Script>(ctx);
        const auto seed=dormant.find({ctx.world.sceneId,-c.owner,c.key});
        const std::string_view data=seed==dormant.end()?std::string_view{}:std::string_view(seed->second);
        if(!vm->compile(code,error,false,data))return false;
        if(seed!=dormant.end())dormant.erase(seed);
        c.vm=std::move(vm);c.lazy=false;++scriptCount;++liveBehaviors;
        return true;
    }
    bool runBehaviors(){
        for(auto& c:components){
            const auto* current=ctx.component(c.owner,c.slot);
            if(!current)continue;
            if(c.lazy&&current->enabled){
                const auto* asset=ctx.project->asset(current->script);
                if(!asset||!initialize(c,*asset,diagnostic)){
                    c.lazy=false; // quarantine until the next successful reload
                    diagnostic=c.key+": "+diagnostic;return false;
                }
            }
            if(!c.vm)continue;
            if(!c.life.sync(current->enabled,[&](LifecycleEvent e){return dispatch(c,e,false);}))return false;
            if(c.life.enabled()&&!invokeComponent(c))return false;
        }
        return true;
    }
    void releaseRemoved(){
        for(auto& c:components)if(c.vm&&!ctx.exists(c.owner)){
            release(c);c.vm.reset();--scriptCount;--liveBehaviors;
        }
    }
    struct NativeInstance {
        int owner;
        size_t slot;
        const Component* data;
    };
    std::vector<NativeInstance> native;
    std::map<int,std::string> tags;
    std::set<int> moving;
    std::set<int> simulated;
    std::unique_ptr<PlanarBridge> planar;
    Pad priorPad{};
    bool booted{};
    ScriptBank dormant; // inactive scenes only; the active VMs own live data
    RuntimeProfile tickCost;
    std::size_t scriptCount{};
    std::string diagnostic;
    std::unique_ptr<Impl> previous;
    std::unique_ptr<Dynamics> dynamics;
    bool active{}, scripted{}, timed{}, physical{}, challenge{};

    // Suppression survives a transfer. Keeping a button down cannot select a
    // second button or trigger an input handler in the destination scene.
    struct Input {
        bool click{}, action{}, blockClick{}, blockAction{};
    } input;

    void rememberParents(bool authored=false) {
        const auto& w=ctx.world;
        for(auto [p,c]:hierarchy){
            (void)c;
            priorPoses[p]=authored?NodePose(w.entities[p]):samplePose(w.entities[p],w.time);
        }
    }

    // Edges are parent-first, even when the scene's paint order is reversed.
    // A dynamic body owns its world pose in play mode. Its decorative children
    // can still follow the body's motion through impacts and rotation.
    void followParents() {
        auto& w=ctx.world;
        for(auto [p,c]:hierarchy){
            auto& child=w.entities[c];
            if(child.rigid==Rigid::Dynamic)continue;
            const NodePose now=samplePose(w.entities[p],w.time);
            NodePose next(child);
            inheritPose(next,priorPoses[p],now);
            if(std::abs(next.x)<=1e6f&&std::abs(next.y)<=1e6f&&std::abs(next.angle)<=1e6f&&
               next.w>0&&next.w<=1e6f&&next.h>0&&next.h<=1e6f)next.apply(child);
        }
    }

    bool preserveSoil(const Impl& source)const{
        const auto& design=ctx.scene->space;
        const auto& before=source.ctx.world.space;
        if(!design.scripted||!design.terrain.deformable||ctx.scene->sceneId!=source.ctx.scene->sceneId||
           design!=source.ctx.scene->space||design.objects.size()!=before.objects.size())return false;
        // A script can delete and respawn objects. The snapshot format relies
        // on stable authored order; never pair an old body with a new owner.
        for(size_t k=0;k<design.objects.size();++k)
            if(design.objects[k].id!=before.objects[k].id)return false;
        return true;
    }

    void inherit(const Impl& source) {
        auto& world = ctx.world;
        const auto& old = source.ctx.world;
        world.time = old.time;
        world.variables=old.variables;
        world.graph=old.graph;world.jumpHeld=old.jumpHeld;
        if(world.space.enabled&&old.space.enabled){
            if(preserveSoil(source)){
                world.space.terrain=old.space.terrain;
                world.space.cables=old.space.cables;
                world.space.camera=old.space.camera;
                for(size_t k=0;k<world.space.objects.size();++k){
                    auto& current=world.space.objects[k];
                    const auto& before=old.space.objects[k];
                    current.pos=before.pos;current.rotation=before.rotation;
                    current.color=before.color;current.visible=before.visible;
                    current.wheels=before.wheels;current.drive=before.drive;
                    current.behaviors=before.behaviors;
                }
                ctx.bodies=source.ctx.bodies;
                priorPad=source.priorPad;booted=source.booted;
            }
            world.ground=old.ground;world.gems=old.gems;world.velocity=old.velocity;world.coyote=old.coyote;
            world.finishClock=old.finishClock;world.success=old.success;world.lastGate=old.lastGate;
            // Expedition setup starts from authored coordinates and translates
            // them once before restoring local actors. Never mix those frames.
            world.jumpQueue=old.jumpQueue;
            const bool rebase=world.space.adventure&&old.space.coordinates.enabled;
            if(!rebase)world.space.camera.target=old.space.camera.target;
            world.space.sparks=old.space.sparks;world.space.unlocked=old.space.unlocked;
            for(auto& o:world.space.objects)if(auto* prev=old.space.find(o.id);prev&&o.role==prev->role){
                if(!rebase&&(o.role==Role3D::Player||o.role==Role3D::Mover))o.pos=prev->pos;
                if(o.role==Role3D::Pickup)o.visible=prev->visible;
            }
        }
        world.totalTime = old.totalTime;
        world.totalScore = old.totalScore;
        world.hovered = old.hovered;
        world.particles = old.particles;
        world.contacts = old.contacts;
        world.launchVelocity = old.launchVelocity;
        world.anchor = old.anchor;
        world.aiming = old.aiming;
        world.inFlight = old.inFlight;
        world.shots = old.shots;
        world.detonations = old.detonations;
        world.shake = old.shake;
        world.cooldown = old.cooldown;
        world.finishDelay = old.finishDelay;
        ctx.physics = source.ctx.physics;
        ctx.previousScore = source.ctx.previousScore;
        input = source.input;
        world.score = old.score;
        world.lives = old.lives;
        world.phase = old.phase;
        immunity = source.immunity;
        contacts = source.contacts;
        for (auto& e : world.entities) {
            auto prior = std::find_if(old.entities.begin(), old.entities.end(),
                                      [&](const auto& other) { return other.id == e.id; });
            if (prior == old.entities.end()) continue;
            e.x = prior->x;
            e.y = prior->y;
            e.w = prior->w;
            e.h = prior->h;
            e.angle = prior->angle;
            e.vx = prior->vx;
            e.vy = prior->vy;
            e.gravity = prior->gravity;
            e.spin = prior->spin;
            e.speed = prior->speed;
            e.color = prior->color;
            e.text = prior->text;
            e.visible = prior->visible;
        }
    }

    bool collect(ScriptBank& bank, std::string& error, const Project* reload = nullptr) const {
        bank = dormant;
        std::string bytes;
        for (size_t i = 0; i < scripts.size(); ++i) {
            const auto& e = ctx.world.entities[i];
            if (e.script.empty()) continue;
            if (!scripts[i]) {
                if (reload) continue; // allow a disabled component to be repaired
                error = e.script + ": 脚本出错，无法保存 fuya.state";
                return false;
            }
            if (!scripts[i]->save(bytes, error)) {
                error = e.script + ": " + error;
                return false;
            }
            if (bytes != "1.") bank[{ctx.world.sceneId, e.id, e.script}] = bytes;
        }
        for(auto& c:components){
            if(!ctx.exists(c.owner))continue;
            if(c.lazy||(!c.vm&&reload))continue;
            if(!c.vm||!c.vm->save(bytes,error)){error=c.key+": cannot save script state "+error;return false;}
            if(bytes!="1.")bank[{ctx.world.sceneId,-c.owner,c.key}]=bytes;
        }
        if (reload) {
            std::erase_if(bank, [&](const auto& pair) {
                const auto& [scene, id, name] = pair.first;
                return resolveOwner(*reload,scene,id,[&](const auto& key){return name==key;}).empty();
            });
        }
        return script_state::withinBudget(bank, error);
    }

    bool attachScripts(std::string& error, const ScriptBank* bank = nullptr) {
        if (bank) dormant = *bank;
        scripts.resize(ctx.world.entities.size());
        for (std::size_t i = 0; i < scripts.size(); ++i) {
            const auto& e = ctx.world.entities[i];
            if (e.script.empty()) continue;
            const auto* asset = ctx.project->asset(e.script);
            if (!asset || asset->kind != Kind::Lua) {
                error = e.script + ": missing Lua asset";
                return false;
            }
            scripted = true;
            ++scriptCount;
            scripts[i] = std::make_unique<Script>(ctx);
            auto seed = dormant.extract({ctx.world.sceneId, e.id, e.script});
            std::string_view data;
            if (seed) data = seed.mapped();
            if (!scripts[i]->compile(*asset, error, false, data)) {
                error = e.script + ": " + error;
                return false;
            }
        }
        // Bind to immutable scene data. Scripts may move or remove their
        // owners, so component instances only keep the stable owner ID.
        auto attach=[&](const auto& o){
            if(o.id<=0||o.id>=1000000000){error="invalid component owner";return false;}
            ctx.nextObject=std::max(ctx.nextObject,o.id+1);
            if(!validateComponents(o.behaviors,error,ctx.world.space.enabled?3:2))return false;
            for(size_t i=0;i<o.behaviors.size();++i){
                const auto& b=o.behaviors[i];
                if(!b.enabled&&!ctx.switchable(o.id,i))continue;
                if(b.kind!=ComponentKind::Script){
                    if(b.kind==ComponentKind::Body){
                        tags[o.id]=b.channel;
                        simulated.insert(o.id);
                        if(b.value("mode")==1)moving.insert(o.id);
                    }
                    // Only these components run a per-owner gameplay pass.
                    // Bodies, child shapes and joints are consumed once by the
                    // solver. Scanning all of them per contact is quadratic.
                    if(b.kind==ComponentKind::Logic||b.kind==ComponentKind::Spin||
                       b.kind==ComponentKind::Label||b.kind==ComponentKind::Vehicle)
                        native.push_back({o.id,i,&b});
                    continue;
                }
                auto* asset=ctx.project->asset(b.script);
                if(!asset||asset->kind!=Kind::Lua){error=b.script+": missing Lua asset";return false;}
                ScriptInstance c{o.id,i,componentKey(b,i),nullptr};
                c.lazy=!b.enabled;
                if(!c.lazy&&!initialize(c,*asset,error)){error=o.name+" / "+b.script+": "+error;return false;}
                components.push_back(std::move(c));scripted=true;
            }
            return true;
        };
        if(ctx.scene->space.scripted){
            for(auto& o:ctx.scene->space.objects)if(!attach(o))return false;
        }else if(!ctx.scene->space.enabled){
            for(auto& e:ctx.scene->entities)if(!e.behaviors.empty()){
                if(!attach(e))return false;
                if(simulated.contains(e.id)&&(screenSpace(e)||e.rigid!=Rigid::Off)){
                    error=e.name+": 物理体仅支持场景实体，请先关闭旧刚体";return false;
                }
            }
        }
        if(!simulated.empty()){
            const auto& e=ctx.world.entities;
            if(!ctx.world.space.enabled&&std::any_of(e.begin(),e.end(),[](auto& o){
                return !screenSpace(o)&&o.rigid!=Rigid::Off;
            }))planar=std::make_unique<PlanarBridge>(ctx,simulated,tags);
            else ctx.bodies.reset(ctx.world);
        }
        if(scripted && bank && !bank->empty())
            initialBank = std::make_shared<const ScriptBank>(*bank);
        active = true;
        return true;
    }

    bool prepare(Definition project, const Scene& scene, const Impl* old,
                 const World* carry, std::string& error, const ScriptBank* bank = nullptr,
                 bool deferScripts = false) {
        ctx.project = std::move(project);
        ctx.scene = &scene;
        ctx.width = ctx.project->width;
        ctx.height = ctx.project->height;
        ctx.world.sceneId = scene.sceneId;
        goal = scene.goal;
        initialLives = ctx.world.lives = scene.lives;
        ctx.world.entities = scene.entities;
        boxes.resize(scene.entities.size());
        timed = scene.goal > 0 || std::any_of(scene.entities.begin(), scene.entities.end(),
            [](const Entity& e) { return e.control && e.visible && !screenSpace(e); });
        for (const auto& e : scene.entities) if (!screenSpace(e)) {
            physical |= e.rigid != Rigid::Off || e.emitter != Emitter::Off;
            challenge |= e.explosive || e.launcher;
        }
        timed |= challenge;
        ctx.world.space=scene.space;
        if(scene.space.scripted){
            for(auto& o:ctx.world.space.objects)for(auto& b:o.behaviors)
                if(b.enabled&&b.kind==ComponentKind::Vehicle&&(b.value("drivetrain")||b.value("damage"))){
                    auto& d=o.drive;
                    d.initialized=true;d.locked=b.value("diffLock")!=0;d.low=b.value("low")!=0;
                    d.gear=1;d.rpm=850;
                }
            if(!scene.space.enabled||scene.space.adventure){error="incompatible 3D controller modes";return false;}
            timed=true;
        }else if(scene.space.enabled){
            auto& m=ctx.world.space;
            m.unlocked=scene.goal==0;
            for(auto& o:m.objects)if(o.visible&&o.role==Role3D::Player){
                timed=true;
                if(m.camera.follow)m.camera.target=m.camera.target+o.pos;
                break;
            }
        }
        rigid::initialize(ctx.physics, ctx.world);
        if (old) inherit(*old);
        if(scene.space.enabled&&scene.space.adventure){
            dynamics=std::make_unique<Dynamics>();
            if(!prepareExpedition(ctx.world,scene,*dynamics,old?&old->ctx.world:nullptr,error))return false;
            prepareMotion(ctx.world,*ctx.project);
        }
        error=hierarchyOrder(scene.entities,hierarchy);
        if(!error.empty())return false;
        if(!hierarchy.empty()){
            priorPoses.resize(scene.entities.size());
            if(!old){
                rememberParents(true);
                followParents();
            }
        }
        if (carry) {
            ctx.previousScore = ctx.world.totalScore = carry->totalScore;
            ctx.world.totalTime = carry->totalTime;
            auto& j=ctx.world.journal;
            auto& prev=carry->journal;
            bool failed=carry->phase==Phase::Lost;
            j.gear=j.initialGear=failed?prev.initialGear:prev.gear;
            j.equipped=j.initialEquipment=failed?prev.initialEquipment:prev.equipped;
            j.choice=j.initialChoice=failed?prev.initialChoice:prev.choice;
            j.completed=j.initialCount=failed?prev.initialCount:prev.completed;
            j.retry=failed||(!ctx.world.expedition.player&&prev.retry);
            j.saving=!prev.retry&&!failed&&scene.story.entry&&ctx.world.expedition.player;
            j.available=prev.available;
        }
        for (const auto& a : ctx.project->assets)
            if (a.kind == Kind::Audio) ctx.audio.push_back(a.name);

        if(deferScripts)return true;
        if(!attachScripts(error,bank))return false;
        if(old&&preserveSoil(*old))ctx.bodies=old->ctx.bodies;
        return true;
    }

    bool run(std::size_t index, const Entity* other = nullptr) {
        auto& vm = scripts[index];
        auto& self = ctx.world.entities[index];
        if (!vm) return true;
        const auto started = std::chrono::steady_clock::now();
        const auto vx=self.vx,vy=self.vy,spin=self.spin;
        const bool ok = vm->call(self, other, diagnostic);
        if(ok&&planar)PlanarBridge::importVelocity(ctx,self,vx,vy,spin);
        tickCost.scriptMs += std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        ++tickCost.luaCalls;
        if (ok) return true;
        --scriptCount;
        diagnostic = self.script + ": " + diagnostic;
        vm.reset(); // A failing update cannot repeatedly stall future frames.
        return false;
    }

    void touch(Entity& obstacle) {
        auto& world = ctx.world;
        if (obstacle.pickup) {
            obstacle.visible = false;
            if(!fireGraph(world,*ctx.scene,GraphEvent::Pickup))ctx.add(1);
            ctx.play(obstacle.sound);
        } else if (obstacle.hazard && immunity <= 0 && initialLives > 0) {
            if(!fireGraph(world,*ctx.scene,GraphEvent::Danger))world.lives = std::max(0, world.lives - 1);
            immunity = 1;
            ctx.play(obstacle.sound);
        }
    }

    // The cursor owns exactly one fixed step, including its contact and signal
    // cursors. A stop is before dispatch; resuming never repeats a side effect.
    struct Execution {
        struct Frame {
            const LogicFunction* fn;
            int pc;
            float arg,result;
        };
        int pass{},peer{};
        size_t event{},actor{},source{},actions{};
        bool active{},prepared{},stopped{},skip{},stepInto{};
        std::vector<Frame> frames;
    } runbook;
    bool debugging{};

    // Full solver checkpoints plus the inputs between them. Static 3D meshes,
    // material data and compiled graphs are shared with the running scene.
    struct Sample {
        Pad pad;float dt;Input input;int hovered{};std::size_t observable{};
        std::vector<Command> commands;
    };
    struct Snapshot {
        struct Pose {
            V3 pos,rotation;
            unsigned color,enabled;
            bool visible;
            std::array<Wheel3D,4> wheels;
            Drive3D drive;
        };
        struct VehicleState {
            size_t pose,slot;
            std::map<std::string,double> settings;
        };
        std::vector<VehicleState> tuning;
        std::vector<float> heights,rut,wet;
        int index{};
        World world;
        Camera3D camera;
        std::vector<Pose> poses;
        physics::Simulation bodies;
        rigid::State legacy;
        std::set<Contact> contacts;
        std::vector<NodePose> prior;
        Input input;
        Pad pad;
        double immunity{};
        int previousScore{};
        bool booted{};
        void capture(Impl& game,int frame){
            index=frame;
            previousScore=game.ctx.previousScore;
            auto& w=game.ctx.world;
            // The native graph can only write transform, tint, visibility,
            // joint activation and transient vehicle state on these objects.
            auto scene=std::move(w.space);
            w.space={};
            world=w;
            w.space=std::move(scene);
            camera=w.space.camera;
            const auto& t=w.space.terrain;
            if(t.deformable){heights=t.heights;rut=t.rut;wet=t.wet;}
            poses.reserve(w.space.objects.size());
            for(const auto& o:w.space.objects){
                unsigned flags=0;
                for(size_t i=0;i<o.behaviors.size();++i)if(o.behaviors[i].enabled)flags|=1u<<i;
                if(o.drive.initialized)for(size_t i=0;i<o.behaviors.size();++i)
                    if(o.behaviors[i].kind==ComponentKind::Vehicle)
                        tuning.push_back({poses.size(),i,o.behaviors[i].params});
                poses.push_back({o.pos,o.rotation,o.color,flags,o.visible,o.wheels,o.drive});
            }
            bodies=game.ctx.bodies;legacy=game.ctx.physics;contacts=game.contacts;
            prior=game.priorPoses;input=game.input;pad=game.priorPad;
            immunity=game.immunity;booted=game.booted;
        }
        void restore(Impl& game)const{
            auto& w=game.ctx.world;
            auto scene=std::move(w.space);
            w=world;w.space=std::move(scene);w.space.camera=camera;
            for(size_t i=0;i<poses.size();++i){
                auto& o=w.space.objects[i];const auto& p=poses[i];
                o.pos=p.pos;o.rotation=p.rotation;o.color=p.color;o.visible=p.visible;o.wheels=p.wheels;o.drive=p.drive;
                for(size_t j=0;j<o.behaviors.size();++j)o.behaviors[j].enabled=(p.enabled&(1u<<j))!=0;
            }
            for(auto& state:tuning)w.space.objects[state.pose].behaviors[state.slot].params=state.settings;
            auto& t=w.space.terrain;
            if(t.deformable){t.heights=heights;t.rut=rut;t.wet=wet;}
            game.ctx.bodies=bodies;game.ctx.physics=legacy;game.contacts=contacts;
            w.space.cables=bodies.cables();
            game.priorPoses=prior;game.input=input;game.priorPad=pad;
            game.immunity=immunity;game.booted=booted;
            game.ctx.previousScore=previousScore;
            game.ctx.signals.clear();game.ctx.nextScene=0;game.ctx.resetRun=false;game.ctx.pad=pad;
            game.runbook={};game.tickCost={};
        }
    };
    std::deque<Snapshot> snapshots;
    std::deque<Sample> tape;
    int cursor{};
    static constexpr int interval=24;
    static constexpr int scriptLimit=120*120;
    // A serialized fuya.state alone loses closures, Lua locals and arbitrary
    // self fields. Retain the original script inputs and just one checkpoint,
    // then reconstruct the entire VM from those inputs in an isolated world.
    std::shared_ptr<const ScriptBank> initialBank;
    std::unique_ptr<Impl> replay;
    int pending{-1};
    bool stepped{},exhausted{},faulted{};

    bool recordable()const{
        return debugging&&!dynamics&&(!simulated.empty()||scripted||physical)&&
               (!scripted||!stepped||!snapshots.empty())&&
               (!ctx.world.space.enabled||ctx.world.space.scripted);
    }
    void forgetHistory(){
        replay.reset();pending=-1;
        snapshots.clear();tape.clear();cursor=0;
        if(stepped)initialBank.reset();
    }
    void beginRecording(){
        if(!recordable())return;
        if(scripted&&faulted){forgetHistory();return;}
        replay.reset();pending=-1;
        if(snapshots.empty())snapshots.emplace_back().capture(*this,0);
        else truncate();
    }

    // Reject divergent replays instead of silently substituting a different
    // timeline (e.g. a script relying on unspecified table iteration order).
    std::size_t observed()const{
        const auto& w=ctx.world;
        std::size_t result=0;
        const auto mix=[&]<class T>(const T& v){
            result=std::rotl(result,9)^std::hash<T>{}(v);
        };
        mix(w.score);mix(w.totalScore);mix(w.lives);mix(w.phase);mix(w.time);
        for(const auto& [key,v]:w.variables){mix(key);mix(v);}
        for(const auto& e:w.entities){
            mix(e.id);mix(e.visible);mix(e.x);mix(e.y);mix(e.angle);
            mix(e.vx);mix(e.vy);mix(e.spin);mix(e.color);mix(e.text);
        }
        for(const auto& o:w.space.objects){
            mix(o.id);mix(o.visible);mix(o.pos.x);mix(o.pos.y);mix(o.pos.z);
            mix(o.rotation.x);mix(o.rotation.y);mix(o.rotation.z);mix(o.color);
            if(o.drive.initialized){
                mix(o.drive.low);mix(o.drive.locked);mix(o.drive.gear);mix(o.drive.rpm);
                mix(o.drive.engine);mix(o.drive.suspension);mix(o.drive.steering);mix(o.drive.heat);
                for(const auto& wheel:o.wheels){mix(wheel.sink);mix(wheel.mud);mix(wheel.rpm);}
            }
        }
        // Resting positions can match while a solver retains residual motion.
        // Include both kinds of velocity and support state in stable ID order.
        for(int id:simulated){
            physics::BodyPose body;
            mix(id);mix(ctx.bodies.pose(id,body));
            mix(body.velocity.x);mix(body.velocity.y);mix(body.velocity.z);
            mix(body.angularVelocity.x);mix(body.angularVelocity.y);mix(body.angularVelocity.z);
            mix(ctx.bodies.grounded(id));mix(ctx.bodies.sleeping(id));
        }
        return result;
    }

    void record(const Pad& pad,float dt){
        if(!recordable()||snapshots.empty())return;
        if(scripted&&cursor>=scriptLimit){
            forgetHistory();exhausted=true;
            return;
        }
        tape.push_back({pad,dt,input,ctx.world.hovered,scripted?observed():0,std::move(delivered)});++cursor;
        if(scripted||cursor%interval!=0)return;
        snapshots.emplace_back().capture(*this,cursor);
        const auto approximate=262144u+ctx.world.space.objects.size()*sizeof(Snapshot::Pose)+
            ctx.world.entities.size()*sizeof(Entity)+simulated.size()*4096+
            (ctx.world.space.terrain.deformable?ctx.world.space.terrain.heights.size()*sizeof(float)*3:0);
        auto capacity=std::clamp<size_t>((96u<<20)/approximate,4,61);
        if(snapshots.size()>capacity){
            snapshots.pop_front();
            for(int i=0;i<interval;++i)tape.pop_front();
        }
    }
    void truncate(){
        if(snapshots.empty())return;
        while(!snapshots.empty()&&snapshots.back().index>cursor)snapshots.pop_back();
        tape.resize(size_t(cursor-snapshots.front().index));
    }
    // A seek is transactional. Long replays yield to the editor between
    // batches. A second request can advance the same candidate or cancel it.
    static bool seekScript(std::unique_ptr<Impl>& live,int dest){
        auto& self=*live;
        const auto failed=[&](std::string reason){
            self.pending=-1;self.replay.reset();
            if(!reason.empty())self.diagnostic="Lua 回放失败  "+reason;
            return false;
        };
        if(!self.recordable()||self.snapshots.empty()||self.runbook.active||
           dest<0||dest>int(self.tape.size()))return failed({});
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(20);
        self.pending=dest;
        if(!self.replay||self.replay->cursor>dest){
            self.replay=std::make_unique<Impl>();
            auto& initial=*self.replay;
            std::string error;
            if(!initial.prepare(self.ctx.project,*self.ctx.scene,nullptr,nullptr,error,nullptr,true))
                return failed(error);
            self.snapshots.front().restore(initial);
            initial.ctx.randomSeed=self.ctx.randomSeed;
            if(!initial.attachScripts(error,self.initialBank.get()))return failed(error);
            initial.ctx.bodies=self.snapshots.front().bodies;
        }
        auto& trial=*self.replay;
        auto& w=trial.ctx.world;
        trial.debugging=false;trial.runbook={};trial.diagnostic.clear();
        const int batchEnd=std::min(dest,trial.cursor+512);
        while(trial.cursor<dest){
            const auto& event=self.tape[size_t(trial.cursor)];
            trial.input=event.input;trial.queued=event.commands;
            w.sounds.clear();w.console.clear();w.hovered=event.hovered;
            if(w.space.scripted)trial.ctx.beginWrites();
            if(!trial.step(event.dt,event.pad))return failed(trial.diagnostic);
            if(trial.observed()!=event.observable)return failed("脚本结果与原始记录不一致");
            ++trial.cursor;
            if(trial.cursor<dest&&(trial.cursor>=batchEnd||std::chrono::steady_clock::now()>=deadline))return false;
        }
        w.sounds.clear();w.console.clear();
        w.space.lighting=self.ctx.world.space.lighting;
        trial.debugging=true;trial.tickCost={};trial.generation=nextGeneration();trial.queued.clear();
        trial.initialBank=self.initialBank;
        trial.previous=std::move(self.previous);
        trial.snapshots=std::move(self.snapshots);
        trial.tape=std::move(self.tape);
        auto next=std::move(self.replay);
        // Cache the old VM for subsequent forward steps. It can be reused
        // only while the recorded future is untouched.
        self.pending=-1;
        if(!self.faulted)next->replay=std::move(live);
        live=std::move(next);
        return true;
    }

    bool seek(int dest){
        if(!recordable()||snapshots.empty()||runbook.active||dest<snapshots.front().index||
           dest>snapshots.front().index+int(tape.size()))return false;
        auto& base=snapshots[size_t(dest-snapshots.front().index)/interval];
        base.restore(*this);queued.clear();delivered.clear();
        debugging=false;
        for(int i=base.index;i<dest;++i){
            const auto& event=tape[size_t(i-snapshots.front().index)];
            input=event.input;queued=event.commands;
            ctx.world.sounds.clear();ctx.world.console.clear();
            if(!step(event.dt,event.pad)){debugging=true;cursor=i;return false;}
        }
        cursor=dest;debugging=true;generation=nextGeneration();
        ctx.world.sounds.clear();ctx.world.console.clear();
        return true;
    }

    void updateCockpit(float dt){
        auto& w=ctx.world;
        w.space.cables=ctx.bodies.cables();
        bool primary=true;
        for(const auto& cable:w.space.cables)if(cable.winch){
            const auto* owner=w.space.find(cable.owner);
            auto slot=size_t(cable.slot);
            const auto prefix=owner&&slot<owner->behaviors.size()?owner->behaviors[slot].channel:std::string{};
            if(!primary&&prefix.empty())continue;
            auto put=[&](const std::string& key,double v){
                if(w.variables.size()<256||w.variables.contains(key))w.variables[key]=v;
            };
            auto emit=[&](const std::string& key,double v){
                if(primary)put("winch"+key,v);
                if(!prefix.empty())put(prefix+key,v);
            };
            emit(".attached",cable.attached);emit(".length",cable.length);emit(".distance",cable.distance);
            emit(".tension",cable.tension);emit(".wrapped",cable.wrapped);
            primary=false;
        }
        if(!w.space.scripted)return;
        bool followed=false;
        for(auto& n:native)if(n.data->kind==ComponentKind::Vehicle){
            auto* car=w.space.find(n.owner);
            if(!car||!car->visible)continue;
            auto velocity=ctx.bodies.velocity(n.owner);
            const auto& prefix=n.data->channel.empty()?std::string("vehicle"):n.data->channel;
            auto publish=[&](const char* key,double v){
                auto name=prefix+key;
                if(w.variables.size()<256||w.variables.contains(name))w.variables[name]=v;
            };
            const auto speed=std::sqrt(velocity.x*velocity.x+velocity.z*velocity.z);
            publish(".speed",speed*3.6f);
            int touching=0;float compression=0;
            for(const auto& tire:car->wheels){
                touching+=tire.support!=0;compression+=tire.compression;
            }
            publish(".grounded",touching);publish(".travel",compression*250.f);
            if(car->drive.initialized){
                const auto& d=car->drive;
                publish(".gear",d.gear);publish(".engineRPM",d.rpm);publish(".torque",d.torque);
                publish(".low",d.low);publish(".locked",d.locked);
                publish(".heat",100*d.heat);publish(".engineDamage",100*d.engine);
                publish(".steeringDamage",100*d.steering);publish(".suspensionDamage",100*d.suspension);
                publish(".impact",d.impact);
            }
            if(w.space.terrain.deformable){
                float mud=0,sink=0;
                for(auto& tire:car->wheels){mud+=tire.mud;sink=std::max(sink,tire.sink);}
                publish(".mud",mud*25);publish(".sink",sink*1000);
            }
            if(n.data->value("fullWheel")||n.data->value("drivetrain")||w.space.terrain.deformable){
                float slip=0,spin=0,friction=0;int surface=0,wall=0;
                for(const auto& t:car->wheels){
                    if(t.support){slip=std::max(slip,t.slip);friction+=t.grip;surface=std::max(surface,t.surface);}
                    spin+=t.rpm;wall+=t.sideHit!=0;
                }
                publish(".slip",slip);publish(".surface",surface);publish(".rpm",spin*.25f);
                publish(".grip",friction/std::max(touching,1));publish(".side",wall);
            }
            if(!n.data->value("follow",1)||followed)continue;
            followed=true;
            auto& cam=w.space.camera;
            const auto& setup=ctx.scene->space.camera;
            const float yaw=std::remainder(car->rotation.y+setup.yaw,360.f);
            if(!booted)cam.yaw=yaw;
            else cam.yaw=std::remainder(cam.yaw+std::remainder(yaw-cam.yaw,360.f)*(1.f-std::exp(-dt*5.f)),360.f);
            const float heading=cam.yaw*.01745329252f;
            float lead=std::clamp(setup.distance*.29f,1.5f,6.f);
            V3 aim=car->pos+V3{std::sin(heading)*lead,.55f,std::cos(heading)*lead};
            if(n.data->value("towCamera")){
                float mix=booted?1.f-std::exp(-dt*3.8f):1.f;
                bool towing=false;
                for(auto& line:w.space.cables){
                    if(!line.attached||!line.winch||line.owner==n.owner)continue;
                    const auto* load=w.space.find(line.owner);
                    if(!load||size_t(line.slot)>=load->behaviors.size()||
                       int(load->behaviors[size_t(line.slot)].value("target"))!=n.owner)continue;
                    towing=true;break;
                }
                cam.distance=std::lerp(cam.distance,setup.distance+(towing?4.3f:0.f),mix);
                cam.pitch=std::lerp(cam.pitch,towing?std::max(setup.pitch,29.f):setup.pitch,mix);
                float pullback=std::clamp((cam.distance-setup.distance)/4.3f,0.f,1.f);
                aim=aim-V3{std::sin(heading),0,std::cos(heading)}*((lead+1.15f)*pullback);
            }
            if(booted)aim.y=cam.target.y+(aim.y-cam.target.y)*(1.f-std::exp(-dt*8.f));
            cam.target=aim;
        }
    }
    bool componentStep(float dt){
        auto& w=ctx.world;
        const bool spatial=w.space.scripted;
        const auto started=std::chrono::steady_clock::now();
        auto& cur=runbook;
        if(!cur.active){
            cur.active=true;
            if(spatial){
                const auto& a=ctx.pad.adjustment;
                const bool diff=ctx.pad.toggleLock&&!priorPad.toggleLock;
                const bool range=ctx.pad.toggleLow&&!priorPad.toggleLow;
                if(a.owner||diff||range)for(const auto& n:native)if(n.data->kind==ComponentKind::Vehicle){
                    auto* car=w.space.find(n.owner);
                    if(!car||!car->drive.initialized)continue;
                    if(n.data->value("shiftKeys",1)){
                        if(diff)ctx.powertrain(n.owner,car->drive.locked?0.f:1.f);
                        if(range)ctx.powertrain(n.owner,car->drive.low?2.f:3.f);
                    }
                    if(a.owner!=n.owner||!std::isfinite(a.value))continue;
                    if(a.field==-1){ctx.powertrain(n.owner,a.value);continue;}
                    if(size_t(a.field)>=std::size(driveParameters))continue;
                    const auto key=driveParameters[a.field];
                    if(scripted)ctx.remember(*car);
                    for(auto& v:car->behaviors)if(v.enabled&&v.kind==ComponentKind::Vehicle)
                        v.params[key.key]=std::clamp(a.value,key.low,key.high);
                }
            }
            if(!runBehaviors())return false;
            if(w.messageClock>0)w.messageClock=std::max(0.f,w.messageClock-dt);
        }
        const auto write=[&](const std::string& name,double v){
            if(name.empty())return true;
            if(w.variables.size()>=256&&!w.variables.contains(name))return false;
            w.variables[name]=std::clamp(v,-1e9,1e9);return true;
        };
        auto value=[&](const std::string& key){
            auto i=w.variables.find(key);
            return i==w.variables.end()?0.:i->second;
        };
        auto matches=[&](int id,const std::string& tag){
            auto i=tags.find(id);
            return i!=tags.end()&&(tag.empty()||i->second==tag);
        };
        auto budget=[&](){
            diagnostic="逻辑事件超出本步上限，请检查信号是否相互触发";
            return false;
        };
        auto execute=[&](const NativeInstance& inst){
            auto& trace=w.logicTrace;
            while(!cur.frames.empty()&&w.phase==Phase::Playing&&!ctx.nextScene){
                auto& frame=cur.frames.back();
                if(!frame.pc){
                    const auto result=frame.result;
                    cur.frames.pop_back();
                    if(!cur.frames.empty()){
                        cur.frames.back().result=result;
                        trace.path.clear();trace.stack.pop_back();
                    }
                    continue;
                }
                const auto& graph=frame.fn?frame.fn->graph:inst.data->logic;
                const auto* node=graph.find(frame.pc);
                if(!node){diagnostic="失效的节点连接";return false;}
                const auto& n=*node;
                trace.node=n.id;trace.peer=cur.peer;
                trace.function=frame.fn?frame.fn->name:std::string{};
                trace.argument=frame.arg;trace.result=frame.result;
                if(debugging&&!cur.skip&&(n.breakpoint||cur.stepInto)){
                    cur.stopped=true;cur.stepInto=false;return true;
                }
                cur.skip=false;
                if(++cur.actions>4096)return budget();
                trace.path.push_back(n.id);
                auto& link=frame.pc;
                link=n.next;
                const int id=n.target>0?n.target:n.target<0?cur.peer:inst.owner;
                const float scalar=n.input.empty()?n.value:n.input=="$arg"?frame.arg:
                    n.input=="$result"?frame.result:float(value(n.input));
                const float scale=n.input.empty()?1.f:std::clamp(scalar,-1.e6f,1.e6f);
                const V3 vector{n.a*scale,n.b*scale,n.c*scale};
                using enum LogicOp;
                switch(n.op){
                case Call:{
                    auto& funcs=inst.data->functions;
                    auto it=std::find_if(funcs.begin(),funcs.end(),[&](const auto& f){return f.name==n.text;});
                    if(it==funcs.end()||cur.frames.size()>16)return budget();
                    const auto& nodes=it->graph.nodes;
                    auto entry=std::find_if(nodes.begin(),nodes.end(),[](const auto& k){return k.op==LogicOp::Function;});
                    if(entry==nodes.end()){diagnostic="找不到函数入口";return false;}
                    trace.stack.push_back(it->name);trace.path.clear();
                    cur.frames.push_back({&*it,entry->id,scalar,0});break;
                }
                case Return:frame.result=scalar;link=0;break;
                case IfArg:if(frame.arg<scalar)link=n.other;break;
                case IfResult:if(frame.result<scalar)link=n.other;break;
                case Torque:ctx.bodies.torqueImpulse(id,vector);break;
                case AngularVelocity:ctx.bodies.angularVelocity(id,vector);break;
                case Powertrain:ctx.powertrain(id,scalar);break;
                case Winch:
                    if(scalar>=-2&&scalar<=2&&scalar==std::trunc(scalar))ctx.bodies.winch(id,scalar);
                    break;
                case Motor:ctx.bodies.motor(id,scalar,n.a);break;
                case ReleaseJoint:ctx.release(id);break;
                case Gravity:ctx.bodies.gravity(id,scalar);break;
                case PointImpulse:ctx.bodies.impulseAt(id,vector,{n.px,n.py,n.pz});break;
                case AddScore:ctx.add(int(scalar));break;
                case IfScore:if(w.score<scalar)link=n.other;break;
                case AddValue:case SetValue:
                    if(!write(n.text,(n.op==AddValue?value(n.text):0.)+scalar))return budget();
                    break;
                case IfValue:if(value(n.text)<scalar)link=n.other;break;
                case IfTag:if(!matches(id,n.text))link=n.other;break;
                case Send:if(!n.text.empty()&&!ctx.publish(inst.owner,n.text,scalar))return budget();break;
                case Impulse:ctx.bodies.impulse(id,vector);break;
                case Velocity:ctx.bodies.velocity(id,vector);break;
                case Hide:case Show:case Tint:case MoveTo:{
                    if(spatial){
                        if(auto* o=w.space.find(id)){
                            if(scripted)ctx.remember(*o);
                            if(n.op==MoveTo)o->pos=vector;
                            else if(n.op==Tint)o->color=unsigned(std::clamp(scalar,0.f,16777215.f));
                            else o->visible=n.op==Show;
                        }
                    }else if(auto* e=ctx.entity(id)){
                        if(n.op==MoveTo){e->x=vector.x;e->y=vector.y;}
                        else if(n.op==Tint)e->color=unsigned(std::clamp(scalar,0.f,16777215.f));
                        else e->visible=n.op==Show;
                    }
                    break;
                }
                case Hint:w.hint=n.text;w.messageClock=std::clamp(scalar,.1f,120.f);break;
                case Sound:ctx.play(n.text);break;
                case Win:w.phase=Phase::Won;break;
                case Lose:w.phase=Phase::Lost;break;
                case SwitchScene:if(scalar>0&&ctx.project->scene(int(scalar)))ctx.nextScene=int(scalar);break;
                default:break;
                }
            }
            return true;
        };
        // Process each event to completion before running the next callback.
        // pass 0 = sources, 1 = contact batch, 2 = queued signals.
        const float prev=w.time-dt;
        float physicalMs=0;
        while(cur.pass<3&&w.phase==Phase::Playing&&!ctx.nextScene){
            const auto* hit=cur.pass==1&&cur.event<ctx.bodies.events.size()?&ctx.bodies.events[cur.event]:nullptr;
            const auto sig=cur.pass==2&&cur.event<ctx.signals.size()?ctx.signals[cur.event]:Signal{};
            if((cur.pass==1&&!hit)||(cur.pass==2&&cur.event>=ctx.signals.size())){
                ++cur.pass;cur.event=0;continue;
            }
            if(!cur.prepared){
                cur.prepared=true;
                if(hit){
                    for(auto& c:components)if(c.owner==hit->a||c.owner==hit->b)
                        if(c.life.enabled()&&!invokeComponent(c,nullptr,hit))return false;
                }else if(cur.pass==2){
                    if(!write(sig.topic,sig.value))return budget();
                    for(auto& c:components)if(c.life.enabled()&&!invokeComponent(c,&sig))return false;
                }
            }
            for(;cur.actor<native.size();++cur.actor,cur.source=0){
                auto& inst=native[cur.actor];
                auto& b=*inst.data;
                if(b.kind!=ComponentKind::Logic&&(cur.pass||b.kind!=ComponentKind::Spin))continue;
                if(hit&&inst.owner!=hit->a&&inst.owner!=hit->b)continue;
                if(auto* current=ctx.component(inst.owner,inst.slot);!current||!current->enabled){
                    cur.frames.clear();continue;
                }
                if(!cur.frames.empty()){
                    if(!execute(inst))return false;
                    if(cur.stopped)return true;
                }
                if(w.phase!=Phase::Playing||ctx.nextScene)break;
                if(!cur.pass&&b.kind==ComponentKind::Spin){
                    const auto delta=float(b.value("speed",60))*dt;
                    if(spatial){
                        if(auto* o=w.space.find(inst.owner)){
                            if(scripted)ctx.remember(*o);
                            int axis=int(b.value("axis",1));
                            float& r=axis==0?o->rotation.x:axis==1?o->rotation.y:o->rotation.z;
                            r=std::remainder(r+delta,360.f);
                        }
                    }else if(auto* e=ctx.entity(inst.owner))e->angle=std::remainder(e->angle+delta,360.f);
                }
                if(b.kind!=ComponentKind::Logic||!ctx.exists(inst.owner))continue;
                while(cur.source<b.logic.nodes.size()&&w.phase==Phase::Playing&&!ctx.nextScene){
                    const auto& n=b.logic.nodes[cur.source++];
                    bool fire=false;
                    int peer=0;
                    float arg=0;
                    if(hit){
                        peer=inst.owner==hit->a?hit->b:hit->a;
                        fire=n.op==(hit->began?LogicOp::OnTouch:LogicOp::OnLeave)&&matches(peer,n.text);
                        arg=hit->impulse;
                    }else if(cur.pass==2){
                        fire=n.op==LogicOp::OnSignal&&n.text==sig.topic;peer=sig.from;arg=float(std::clamp(double(sig.value),-1e9,1e9));
                    }else switch(n.op){
                    case LogicOp::OnStart:fire=!booted;break;
                    case LogicOp::OnKey:fire=pressed(ctx.pad,n.text)&&!pressed(priorPad,n.text);break;
                    case LogicOp::After:fire=prev<n.value&&w.time>=n.value;break;
                    case LogicOp::Every:fire=std::floor(std::max(0.f,prev)/n.value)<std::floor(w.time/n.value);break;
                    default:break;
                    }
                    if(!fire)continue;
                    cur.peer=peer;
                    w.logicTrace={spatial,inst.owner,int(inst.slot),{},n.text,w.time};
                    cur.frames.push_back({nullptr,n.id,arg,0});
                    if(!execute(inst))return false;
                    if(cur.stopped)return true;
                }
            }
            cur.actor=cur.source=0;cur.prepared=false;
            if(cur.pass==0){
                ++cur.pass;
                const auto before=std::chrono::steady_clock::now();
                if(!simulated.empty()&&w.phase==Phase::Playing){
                    MemoryScope solving(MemoryTag::Physics);
                    if(spatial&&scripted)for(int id:moving)if(auto* o=w.space.find(id))ctx.remember(*o);
                    if(planar){
                        rememberParents();
                        planar->advance(ctx,dt);
                        followParents();
                    }else if(spatial&&scripted)ctx.bodies.stepBound(w,ctx.pad,dt);
                    else ctx.bodies.step(w,ctx.pad,dt);
                    updateCockpit(dt);
                }
                physicalMs=std::chrono::duration<float,std::milli>(std::chrono::steady_clock::now()-before).count();
                tickCost.physicsMs+=physicalMs;
                for(auto& c:components)if(c.vm&&c.life.enabled()&&c.vm->postPhysics())
                    if(!invokeComponent(c,nullptr,nullptr,"post_physics"))return false;
            }else ++cur.event;
        }
        releaseRemoved();
        const auto stepping=cur.stepInto;
        cur={};cur.stepInto=stepping;
        int labels=0;
        std::erase_if(w.overlay,[](const auto& item){return item.id<0;});
        for(auto& inst:native)if(inst.data->kind==ComponentKind::Label&&labels<64){
            auto& b=*inst.data;
            auto* current=ctx.component(inst.owner,inst.slot);
            if(!current||!current->enabled)continue;
            auto& o=w.overlay.emplace_back();
            o.id=-(++labels)*2;
            o.panel=true;o.alpha=b.value("panel",1)!=0?.84f:0.f;o.radius=10;o.color=0x0c1b30;
            o.x=float(b.value("x",24));o.y=float(b.value("y",24));
            o.w=std::clamp(float(b.value("w",230)),10.f,8192.f);
            o.h=std::clamp(float(b.value("h",48)),10.f,2048.f);
            auto item=o;item.id--;item.alpha=1;item.panel=false;
            item.color=unsigned(b.value("color",0xffffff));item.size=std::clamp(float(b.value("size",20)),6.f,150.f);
            item.align=int(b.value("align",1));
            const auto& t=b.channel;
            for(size_t i=0;i<t.size();){
                auto end=t[i]=='{'?t.find('}',i+1):std::string::npos;
                if(end==std::string::npos){item.text+=t[i++];continue;}
                auto key=t.substr(i+1,end-i-1);
                auto v=key=="score"?w.score:key=="time"?int(w.time):int(value(key));
                item.text+=std::to_string(v);i=end+1;
            }
            w.overlay.push_back(std::move(item));
        }
        priorPad=ctx.pad;booted=true;
        tickCost.scriptMs+=std::chrono::duration<float,std::milli>(
            std::chrono::steady_clock::now()-started).count()-physicalMs;
        return true;
    }

    // A scene-scoped handle selects exactly one solver. Legacy bodies retain
    // pixel units and launcher rules, and adventure actors retain drive limits.
    bool physicsBody(int owner,PhysicsBody& out)const{
        out={};
        if(!active||owner<=0)return false;
        const auto& w=ctx.world;
        if(dynamics){
            if(!dynamics->physicsBody(owner,out))return false;
        }else if(simulated.contains(owner)&&(!planar||!planar->slots.at(owner).legacy)){
            physics::BodyPose pose;
            if(!ctx.bodies.pose(owner,pose))return false;
            out.handle.backend=w.space.enabled?PhysicsBackend::Component3D:PhysicsBackend::Component2D;
            out.center=pose.center;
            out.velocity=pose.velocity;
            out.angularVelocity=pose.angularVelocity;
            out.mass=pose.mass;
            out.dynamic=out.canSleep=out.canReportGround=pose.dynamic;
            out.sleeping=ctx.bodies.sleeping(owner);
            out.grounded=ctx.bodies.grounded(owner);
        }else{
            if(w.space.enabled)return false;
            const auto it=std::find_if(w.entities.begin(),w.entities.end(),[&](const Entity& e){return e.id==owner;});
            if(it==w.entities.end()||screenSpace(*it)||it->rigid==Rigid::Off||!it->visible)return false;
            const auto& e=*it;
            out.handle.backend=PhysicsBackend::Legacy2D;
            auto transform=pose(e,w.time);
            out.center={transform.x,transform.y,0};
            out.dynamic=e.rigid==Rigid::Dynamic;
            if(out.dynamic){
                out.velocity={e.vx,e.vy,0};
                out.angularVelocity={0,0,e.spin};
                out.mass=std::clamp(e.mass,.05f,1000.f);
                if(planar&&(!e.launcher||w.inFlight)){
                    out.canSleep=out.canReportGround=true;
                    out.sleeping=ctx.bodies.sleeping(owner);
                    out.grounded=ctx.bodies.grounded(owner);
                }
            }
        }
        out.handle.generation=generation;out.handle.scene=w.sceneId;out.handle.owner=owner;
        return true;
    }
    SubmitResult motion(PhysicsHandle h,V3 v,MotionOp op){
        if(!active||ctx.world.phase!=Phase::Playing||pending>=0)return SubmitResult::Inactive;
        PhysicsBody body;
        if(!physicsBody(h.owner,body)||h!=body.handle)return SubmitResult::StaleHandle;
        if(!body.dynamic||(h.backend==PhysicsBackend::Legacy2D&&ctx.physics.launcher==h.owner&&!ctx.world.inFlight))
            return SubmitResult::Structural;
        for(float axis:{v.x,v.y,v.z})if(!std::isfinite(axis)||std::abs(axis)>1e6f)return SubmitResult::Invalid;
        if(!ctx.world.space.enabled&&v.z!=0)return SubmitResult::Invalid;
        if(queued.size()>=maxCommands)return SubmitResult::Full;
        queued.push_back({h.owner,0,false,{},0,op,h.backend,v});
        return SubmitResult::Queued;
    }
    void applyMotion(){
        for(const auto& c:delivered){
            if(c.motion==MotionOp::None)continue;
            // Replays have new generations. Recheck owner and backend, never
            // reinterpret an old body command as an edit of slot zero.
            PhysicsBody body;
            if(!physicsBody(c.owner,body)||body.handle.backend!=c.backend||!body.dynamic)continue;
            const bool impulse=c.motion==MotionOp::Impulse;
            if(dynamics){
                if(impulse)dynamics->impulse(c.owner,c.vector);
                else dynamics->setVelocity(c.owner,c.vector);
            }else if(c.backend==PhysicsBackend::Legacy2D){
                auto* e=ctx.entity(c.owner);
                if(!e||(e->launcher&&!ctx.world.inFlight))continue;
                const V3 v=impulse?body.velocity+c.vector*(1/body.mass):c.vector;
                e->vx=std::clamp(v.x,-6000.f,6000.f);e->vy=std::clamp(v.y,-6000.f,6000.f);
                if(planar)ctx.bodies.velocity(c.owner,{e->vx,e->vy,0});
            }else if(impulse)ctx.bodies.impulse(c.owner,c.vector);
            else ctx.bodies.velocity(c.owner,c.vector);
        }
    }

    bool step(float seconds, const Pad& pad) {
        stepped=true;
        if(!debugging)initialBank.reset();
        auto& world = ctx.world;
        auto& entities = world.entities;
        if(!runbook.active){
            ctx.signals.clear();
            if(planar)planar->result={};
            // A callback cannot change the set being iterated. Commands from
            // the previous step precede host overrides at this same boundary.
            ctx.apply(ctx.requests);ctx.requests.clear();
            delivered.clear();delivered.swap(queued);ctx.apply(delivered);
            if(!dynamics)applyMotion();
            ctx.pad = pad;
            ctx.nextScene = 0;
            ctx.resetRun = false;
            const Vec2 center = cameraCenter(*ctx.scene, ctx.width, ctx.height, entities);
            ctx.cursor = toWorld({pad.mx, pad.my}, center, ctx.scene->zoom, ctx.width, ctx.height);
            ctx.dt = seconds;
            ctx.budget = sceneInstructions;
            rememberParents();
            if(world.time==0)fireGraph(world,*ctx.scene,GraphEvent::Enter);
            if(!world.space.enabled){
                if(pad.action&&!world.jumpHeld)fireGraph(world,*ctx.scene,GraphEvent::Jump);
                world.jumpHeld=pad.action;
            }
            world.time += seconds;
            if(!world.expedition.player&&world.journal.noticeTime>0)
                world.journal.noticeTime=std::max(0.f,world.journal.noticeTime-seconds);
            if (timed) world.totalTime += seconds;
            immunity = std::max(0., immunity - seconds);
            for (std::size_t i = 0; i < entities.size(); ++i) {
                auto& e = entities[i];
                if (!e.visible) continue;
                if (!run(i)) return false;
                if (e.visible && e.rigid == Rigid::Off && !screenSpace(e)&&!simulated.contains(e.id)) move(e, ctx);
            }

            followParents();
        }
        if((!simulated.empty()||!components.empty()||!native.empty()||!ctx.signals.empty())&&!componentStep(seconds)){
            runbook={};return false;
        }
        if(runbook.stopped||world.space.scripted)return true;
        if(world.space.enabled){
            auto begin=std::chrono::steady_clock::now();
            if(dynamics){
                // The RP3D scene cannot be copied into a Lua transaction.
                // Commit only after all callbacks above have succeeded.
                applyMotion();
                dynamics->clearEvents();
                advanceExpedition(world,*ctx.scene,*dynamics,pad,seconds,tickCost);
            }
            else advanceSpace(world,*ctx.scene,pad,seconds);
            tickCost.physicsMs+=std::chrono::duration<float,std::milli>(std::chrono::steady_clock::now()-begin).count();
            return true;
        }
        std::set<Contact> now;
        bool outOfShots = false;
        if (physical || !ctx.physics.pending.empty() || !ctx.physics.fuses.empty() ||
            !world.particles.empty() || world.shake > 0) {
            rememberParents();
            const auto started = std::chrono::steady_clock::now();
            auto result = planar?std::move(planar->result):
                rigid::advance(ctx.physics, world, *ctx.scene, ctx.width, ctx.height,pad, ctx.cursor, seconds);
            tickCost.physicsMs += std::chrono::duration<float, std::milli>(
                std::chrono::steady_clock::now() - started).count();
            if (result.points) ctx.add(result.points);
            outOfShots = result.outOfShots;
            for (auto [i, j] : result.touching) {
                auto& a = entities[i];
                auto& b = entities[j];
                const Contact pair = std::minmax(a.id, b.id);
                now.insert(pair);
                if (!contacts.contains(pair) && (!run(i, &b) || !run(j, &a))) return false;
                if (a.visible && b.visible) {
                    if (a.control) touch(b);
                    if (b.control) touch(a);
                }
            }
            followParents();
        }
        if(scripted)rememberParents();
        // Sample a pose once per collider, not once for every candidate pair.
        for (std::size_t i = 0; i < entities.size(); ++i)
            if (solid(entities[i])) boxes[i] = bounds(entities[i], world.time);

        for (std::size_t i = 0; i < entities.size(); ++i) {
            auto& a = entities[i];
            if (!solid(a)) continue;
            for (auto j = i + 1; j < entities.size(); ++j) {
                auto& b = entities[j];
                if ((a.rigid != Rigid::Off && b.rigid != Rigid::Off) ||
                    (planar&&(a.rigid!=Rigid::Off||b.rigid!=Rigid::Off)&&
                     simulated.contains(a.id)&&simulated.contains(b.id))||
                    !solid(b) || !boxes[i].overlaps(boxes[j])) continue;
                const Contact pair = std::minmax(a.id, b.id);
                now.insert(pair);
                if (!contacts.contains(pair)) {
                    if (!run(i, &b) || !run(j, &a)) return false;
                    if (scripts[i]) boxes[i] = bounds(a, world.time);
                    if (scripts[j]) boxes[j] = bounds(b, world.time);
                }
                if (a.control) touch(b);
                if (b.control) touch(a);
                if (!a.visible) break;
            }
        }
        if(scripted)followParents();
        contacts.swap(now);
        if (world.phase == Phase::Playing) {
            if (initialLives > 0 && world.lives <= 0) world.phase = Phase::Lost;
            else if (goal > 0 && world.score >= goal) {
                if (!challenge){
                    if(!world.lastGate){
                        world.lastGate=1;
                        if(!fireGraph(world,*ctx.scene,GraphEvent::Portal))world.phase=Phase::Won;
                    }
                }
                else {
                    // Let fragments, shockwaves and secondary detonations play
                    // before a win screen replaces the current world.
                    if (world.finishDelay <= 0) world.finishDelay = 1.5f;
                    world.finishDelay = std::max(0.f, world.finishDelay - seconds);
                    if (world.finishDelay <= 0) world.phase = Phase::Won;
                }
            } else if (outOfShots && goal > 0) world.phase = Phase::Lost;
        }
        return true;
    }

    // Inspect buttons in draw order. Space/Enter follows the first enabled
    // button, whereas pointer hits select the topmost one.
    const Entity* button(const Pad& pad) {
        auto& world = ctx.world;
        const Entity* first = nullptr;
        const Entity* hovered = nullptr;
        for (const auto& e : world.entities) {
            if (!e.visible || e.shape != Shape::Button || !e.target) continue;
            if (!first) first = &e;
            if (insideButton(e, pad, world.time)) hovered = &e;
        }
        world.hovered = hovered ? hovered->id : 0;
        const bool click = pad.click && !input.click;
        const bool action = pad.action && !input.action;
        input.click = pad.click;
        input.action = pad.action;
        if (!pad.click) input.blockClick = false;
        if (!pad.action) input.blockAction = false;
        if (click && hovered) return hovered;
        // Adventure HUD buttons remain clickable, but Space belongs to the controller.
        return action && !world.expedition.player ? first : nullptr;
    }

    int destination() const {
        if (ctx.nextScene) return ctx.nextScene;
        if (ctx.world.phase == Phase::Won) return ctx.scene->onWin;
        if (ctx.world.phase == Phase::Lost) return ctx.scene->onLose;
        return 0;
    }

    static std::unique_ptr<Impl> stage(const Project& project, int id, const Impl* old,
                                       std::string& error) {
        error.clear();
        if (project.width <= 0 || project.height <= 0) {
            error = "Invalid project dimensions";
            return {};
        }
        // Snapshot authored data once per start/reload. Keep the audio names,
        // not copies of decoded or packed textures and sound files.
        auto data = std::make_shared<Project>();
        static_cast<Scene&>(*data) = project;
        data->title=project.title;
        data->entry = project.entry;
        data->width = project.width;
        data->height = project.height;
        data->scenes = project.scenes;
        for (const auto& a : project.assets) {
            if (a.kind == Kind::Audio) data->assets.push_back({a.name, a.kind, {}});
            if (a.kind == Kind::Mesh && gltfName(a.name)) {
                auto usesMotion=[&](const Scene& scene){
                    for(const auto& obj:scene.space.objects)
                        if(obj.matching.enabled&&obj.mesh==a.name)return true;
                    return false;
                };
                if(usesMotion(project)||std::any_of(project.scenes.begin(),project.scenes.end(),usesMotion))
                    data->assets.push_back(a);
            }
            if(a.kind==Kind::Mesh&&!data->asset(a.name))data->assets.push_back({a.name,a.kind,{}});
            if (a.kind != Kind::Lua) continue;
            Context ctx;
            Script check(ctx);
            if (!check.compile(a, error, true)) {
                error = a.name + ": " + error;
                return {};
            }
            data->assets.push_back(a);
        }

        const auto* current = data->scene(id);
        if (!current || !data->scene(data->entry)) {
            error = "Missing entry or active scene";
            return {};
        }
        ScriptBank bank;
        if (old && !old->collect(bank, error, data.get())) return {};
        std::vector<const Scene*> scenes{data.get()};
        for (const auto& scene : data->scenes) scenes.push_back(&scene);
        std::set<int> ids;
        for (const auto* scene : scenes) {
            const auto missing = [&](int target) { return target && !data->scene(target); };
            if (scene->sceneId <= 0 || !ids.insert(scene->sceneId).second ||
                !(scene->zoom > 0) || !std::isfinite(scene->zoom) ||
                missing(scene->onWin) || missing(scene->onLose) ||
                std::any_of(scene->entities.begin(), scene->entities.end(),
                            [&](const Entity& e) { return missing(e.target); })) {
                error = scene->sceneName + ": invalid scene, zoom or destination";
                return {};
            }
            if(scene->story.nodes.size()>64||scene->story.automaticCycle()){
                error=scene->sceneName+" • 剧情节点超限或自动条件循环";return {};
            }
            if(scene->space.objects.size()>physics::maxBodies){
                error=scene->sceneName+" • 三维场景最多 1024 个对象";return {};
            }
            if(!physics::checkCapacity(*scene,error)){error=scene->sceneName+" • "+error;return {};}
            if(!validateGraph(scene->graph,error))return {};
            for(auto& name:graphSounds(scene->graph))if(!data->asset(name)){
                error=scene->sceneName+" • 找不到声音 "+name;return {};
            }
            std::vector<ParentLink> order;
            error=hierarchyOrder(scene->entities,order);
            if(!error.empty()){
                error=scene->sceneName+": "+error;
                return {};
            }
            if(scene->space.adventure){
                int pilots=0,enemies=0;
                for(auto& o:scene->space.objects){
                    if(!validateAdventureBody(o,error)){error=o.name+" • "+error;return {};}
                    if(!o.visible)continue;
                    pilots+=int(o.role==Role3D::Player);enemies+=int(o.role==Role3D::Enemy);
                }
                if(pilots>1||enemies>64||(enemies&&!pilots)){error=scene->sceneName+" • 需一个玩家，最多 64 个敌人";return {};}
            }
            std::size_t bodies = 0, launchers = 0;
            for (const auto& e : scene->entities) if (!screenSpace(e)) {
                if (e.rigid != Rigid::Off) ++bodies;
                if (e.launcher && (e.rigid != Rigid::Dynamic || ++launchers > 1)) {
                    error = scene->sceneName + ": only one dynamic launcher is supported";
                    return {};
                }
            }
            if (bodies > rigid::maxBodies) {
                error = scene->sceneName + ": too many rigid bodies (maximum 256)";
                return {};
            }
            // Probe scripts attached to *every* level before export or reload.
            // Only keep the VMs for the actual level, without probe side effects.
            if (!scene->space.scripted && std::none_of(scene->entities.begin(), scene->entities.end(),
                             [](const Entity& e) { return !e.script.empty()||!e.behaviors.empty(); })) continue;
            Impl probe;
            if (!probe.prepare(data, *scene, scene == current ? old : nullptr, nullptr, error, &bank) ||
                !probe.step(stepTime, {})) {
                error = scene->sceneName + ": " + (error.empty() ? probe.diagnostic : error);
                return {};
            }
        }
        auto candidate = std::make_unique<Impl>();
        if (!candidate->prepare(data, *current, old, nullptr, error, &bank)) return {};
        return candidate;
    }

    // A scene switch replaces contacts, timers, Lua VMs and local score.
    // Retain the run totals unless explicitly starting a fresh run.
    static void transfer(std::unique_ptr<Impl>& source, int target, bool reset) {
        auto& ctx = source->ctx;
        auto next = std::make_unique<Impl>();
        const auto* scene = ctx.project->scene(target);
        ScriptBank bank;
        if (!reset && !source->collect(bank, source->diagnostic)) return;
        if (!scene || !next->prepare(ctx.project, *scene, nullptr, reset ? nullptr : &ctx.world,
                                     source->diagnostic, &bank)) return;
        source->shutdown();
        next->tickCost = source->tickCost;
        next->input = source->input;
        next->input.blockClick = next->input.click;
        next->input.blockAction = next->input.action;
        next->ctx.world.sounds = std::move(ctx.world.sounds);
        for(auto& line:next->ctx.world.console){
            if(ctx.world.console.size()>=16)break;
            ctx.world.console.push_back(std::move(line));
        }
        next->ctx.world.console=std::move(ctx.world.console);
        source = std::move(next);
    }

    // Only the public persistence contract is checkpointed. Unsupported
    // transient values must never prevent normal scripts from running.
    ScriptBank beforeCallbacks(){
        ScriptBank saved;
        size_t available=script_state::maxBytes;
        for(const auto& [key,value]:dormant)available-=std::min(available,value.size());
        std::string bytes,ignored;
        auto capture=[&](Script& vm,int id,const std::string& key){
            vm.touched=false;
            if(!available||saved.size()+dormant.size()>=script_state::maxScripts)return;
            if(vm.save(bytes,ignored)&&bytes!="1."&&bytes.size()<=available){
                available-=bytes.size();
                saved.emplace(ScriptKey{ctx.world.sceneId,id,key},bytes);
            }
        };
        for(size_t i=0;i<scripts.size();++i)if(scripts[i]){
            const auto& e=ctx.world.entities[i];
            capture(*scripts[i],e.id,e.script);
        }
        for(auto& c:components){
            c.priorLife=c.life;
            c.wasLazy=c.lazy;
            if(c.vm)capture(*c.vm,-c.owner,c.key);
        }
        // initialize() consumes a dormant seed. Keep it for an aborted first
        // activation. Its size is already charged against the budget above.
        if(!dormant.empty())for(const auto& c:components)if(c.lazy){
            auto seed=dormant.find({ctx.world.sceneId,-c.owner,c.key});
            if(seed!=dormant.end())saved.insert(*seed);
        }
        return saved;
    }

    // Failed VMs stay disabled, but keep their last good state for repair.
    // Recreate only VMs that ran earlier in the failed step. A fresh chunk
    // also resets closures that might reference mutated nested state tables.
    void recoverCallbacks(ScriptBank& saved){
        ctx.budget=sceneInstructions;
        auto keep=[&](int id,const std::string& key){
            auto seed=saved.extract({ctx.world.sceneId,id,key});
            if(seed)dormant.insert(std::move(seed));
        };
        auto logSize=ctx.world.console.size();
        for(size_t i=0;i<scripts.size();++i){
            auto& vm=scripts[i];
            const auto& e=ctx.world.entities[i];
            if(e.script.empty()||(vm&&!vm->touched))continue;
            keep(e.id,e.script);
            if(!vm)continue;
            vm.reset();
            auto it=dormant.find({ctx.world.sceneId,e.id,e.script});
            auto data=it==dormant.end()?std::string_view{}:std::string_view(it->second);
            auto replacement=std::make_unique<Script>(ctx);
            auto* code=ctx.project->asset(e.script);
            std::string why;
            if(code&&replacement->compile(*code,why,false,data)){
                vm=std::move(replacement);
                if(it!=dormant.end())dormant.erase(it);
            }else{
                --scriptCount;
                diagnostic+=" / "+e.script+": "+why;
            }
        }
        for(auto& c:components){
            if(c.vm&&!c.vm->touched)continue;
            keep(-c.owner,c.key);
            if(!c.vm)continue; // quarantined or still dormant
            c.vm.reset();
            --scriptCount;--liveBehaviors;
            // VM replacement is not a new component attachment. Restore the
            // last committed lifecycle, including a pending first start.
            c.life=c.priorLife;
            c.lazy=c.wasLazy;
            if(c.lazy)continue;
            // Rebind immediately so stop() can run teardown, even if the
            // next tick never comes or the component is currently disabled.
            auto* component=ctx.component(c.owner,c.slot);
            auto* code=component?ctx.project->asset(component->script):nullptr;
            std::string why;
            if(!code||!initialize(c,*code,why))
                diagnostic+=" / "+c.key+": "+(code?why:"missing Lua asset");
        }
        ctx.world.console.resize(logSize);
    }

    // A late failure may have updated entities, points, sounds and a queued
    // transfer. Roll back all gameplay state before retrying the old script.
    static bool advance(std::unique_ptr<Impl>& live, float seconds, const Pad& pad) {
        if (!live->scripted) return live->step(seconds, pad);
        // Exclude streamed geometry, terrain and actor paths. Scripted scenes
        // journal object changes separately and restore them before fallback.
        auto& world = live->ctx.world;
        World saved;
        {
            struct Hold {
                World& active;
                Space space;
                Expedition expedition;
                ~Hold() {
                    active.space = std::move(space);
                    active.expedition = std::move(expedition);
                }
            } hold{world, std::move(world.space), std::move(world.expedition)};
            saved = world;
        }
        // A previous version already owns its own rollback VMs. The retry
        // below goes through this same transaction if that version also fails.
        auto states=live->previous?ScriptBank{}:live->beforeCallbacks();
        auto requests=live->ctx.requests;
        auto contacts=live->contacts;
        const auto random=live->ctx.randomSequence;
        const auto prior=live->priorPad;
        const bool booted=live->booted;
        const auto immunity = live->immunity;
        const auto physics = live->ctx.physics;
        const auto bodies=live->ctx.bodies;
        auto camera=world.space.camera;
        auto theme=world.space.theme;
        // A late failure (e.g. in a collision callback) can follow a soil step.
        auto& terrain=world.space.terrain;
        std::vector<float> originalHeights,originalRut,originalWet;
        if(terrain.deformable){
            originalHeights=terrain.heights;originalRut=terrain.rut;originalWet=terrain.wet;
        }
        auto cables=world.space.cables;
        if(world.space.scripted)live->ctx.beginWrites();
        if (live->step(seconds, pad)) return true;
        if(world.space.scripted){
            live->ctx.rollback();
            world.space.camera=camera;world.space.theme=theme;world.space.cables=std::move(cables);
            if(terrain.deformable){
                terrain.heights=std::move(originalHeights);terrain.rut=std::move(originalRut);terrain.wet=std::move(originalWet);
            }
        }
        saved.space = world.space;
        saved.expedition = world.expedition;
        live->ctx.world = saved;
        live->ctx.bodies=bodies;
        live->immunity = immunity;
        live->ctx.physics = physics;
        live->ctx.requests=std::move(requests);
        live->ctx.signals.clear();
        live->ctx.hits.clear();
        live->ctx.nextScene=0;
        live->ctx.resetRun=false;
        live->ctx.randomSequence=random;
        live->contacts=std::move(contacts);
        live->priorPad=prior;live->booted=booted;live->runbook={};
        if (!live->previous) {
            live->recoverCallbacks(states);
            return false;
        }
        auto previous = std::move(live->previous);
        previous->inherit(*live);
        previous->queued=live->delivered;
        previous->generation=nextGeneration();
        live->shutdown();
        if(previous->dynamics&&saved.expedition.player){
            auto& w=previous->ctx.world;
            w.space=previous->ctx.scene->space;w.expedition={};
            std::string error;
            if(!prepareExpedition(w,*previous->ctx.scene,*previous->dynamics,&saved,error)){
                live->diagnostic=error;return false;
            }
            prepareMotion(w,*previous->ctx.project);
        }
        previous->tickCost = live->tickCost;
        previous->diagnostic = live->diagnostic;
        previous->ctx.world.sounds = saved.sounds;
        previous->ctx.world.console = saved.console;
        live = std::move(previous);
        return advance(live,seconds,pad);
    }
};

#include "checkpoint.inl"

Game::Game() : impl_(std::make_unique<Impl>()) {}
Game::~Game(){stop();}
void Game::stop(){
    impl_->shutdown();
    fileKey_=false;
}
void Game::unload(){
    auto empty=std::make_unique<Impl>();
    stop();
    impl_=std::move(empty);
}
bool Game::running()const{return impl_->active;}
std::vector<ComponentView> Game::components(int owner)const{
    std::vector<ComponentView> result;
    if(!running())return result;
    auto& ctx=impl_->ctx;
    auto visit=[&](const auto& object){
        if(owner&&owner!=object.id)return;
        for(size_t i=0;i<object.behaviors.size();++i){
            const auto& b=object.behaviors[i];
            result.push_back({{impl_->generation,ctx.world.sceneId,object.id,i},b.kind,b.enabled,
                              ctx.switchable(object.id,i)});
        }
    };
    if(ctx.world.space.scripted){
        for(const auto& o:ctx.world.space.objects)visit(o);
    }else if(ctx.world.space.adventure){
        for(const auto& o:ctx.world.space.objects)if(adventureBody(o))visit(o);
    }else if(!ctx.world.space.enabled){
        for(const auto& e:ctx.world.entities)visit(e);
    }
    return result;
}
SubmitResult Game::setEnabled(ComponentHandle handle,bool enabled){
    if(!running()||world().phase!=Phase::Playing||impl_->pending>=0)return SubmitResult::Inactive;
    if(handle.generation!=impl_->generation||handle.scene!=world().sceneId)return SubmitResult::StaleHandle;
    return impl_->ctx.schedule(impl_->queued,handle.owner,handle.slot,enabled);
}
SubmitResult Game::postSignal(std::string_view topic,double value){
    if(!running()||world().phase!=Phase::Playing||impl_->pending>=0)return SubmitResult::Inactive;
    if(topic.empty()||topic.size()>255||topic.find('\0')!=topic.npos||!std::isfinite(value))
        return SubmitResult::Invalid;
    if(impl_->queued.size()>=maxCommands)return SubmitResult::Full;
    impl_->queued.push_back({0,0,false,std::string(topic),value});
    return SubmitResult::Queued;
}
bool Game::physicsBody(int owner,PhysicsBody& out)const{
    return impl_->physicsBody(owner,out);
}
SubmitResult Game::applyImpulse(PhysicsHandle h,V3 v){
    return impl_->motion(h,v,MotionOp::Impulse);
}
SubmitResult Game::setVelocity(PhysicsHandle h,V3 v){
    return impl_->motion(h,v,MotionOp::Velocity);
}
const World& Game::world() const { return impl_->ctx.world; }
bool Game::setLighting(const Lighting3D& lighting){
    if(!impl_||!impl_->ctx.world.space.enabled||!validLighting(lighting))return false;
    impl_->ctx.world.space.lighting=lighting;
    return true;
}
RuntimeProfile Game::profile() const {
    auto result = impl_->tickCost;
    result.luaBytes = impl_->ctx.bytes;
    result.scriptCount = impl_->scriptCount;
    result.solver = impl_->ctx.bodies.stats();
    return result;
}
std::string Game::error() const { return impl_->diagnostic; }

bool Game::start(const Project& project, std::string& error, bool fromCurrent) {
    MemoryScope scope(MemoryTag::Scene);
    auto next = Impl::stage(project, fromCurrent ? project.sceneId : project.entry, nullptr, error);
    if (!next) { impl_->diagnostic = error; return false; }
    impl_->shutdown();
    impl_ = std::move(next);
    fileKey_=false;
    if(!saves_.empty())saveFolder(saves_);
    return true;
}

bool Game::reload(const Project& project, std::string& error) {
    if(impl_->runbook.active){error="单步结束后再刷新脚本";return false;}
    if (!impl_->active) return start(project, error);
    auto next = Impl::stage(project, world().sceneId, impl_.get(), error);
    if (!next) { impl_->diagnostic = error; return false; }
    if(impl_->previous)impl_->previous->shutdown();
    impl_->previous.reset();
    impl_->forgetHistory();
    if(impl_->faulted)impl_->shutdown();
    else next->previous = std::move(impl_);
    impl_ = std::move(next);
    return true;
}

std::vector<Pad> Game::driveInputs()const{
    const auto h=history();
    // An incomplete prefix cannot be reproduced from a cold start.
    if(!h.available||h.first||h.pending>=0||h.cursor<=0||h.limit)return {};
    std::vector<Pad> inputs;
    inputs.reserve(h.cursor);
    for(int i=0;i<h.cursor;++i){
        const auto& frame=impl_->tape[size_t(i)];
        if(frame.dt!=1.f/120||!frame.commands.empty())return {};
        inputs.push_back(frame.pad);
    }
    return inputs;
}

PhysicsHistory Game::history()const{
    if(impl_->scripted&&impl_->debugging&&impl_->exhausted)
        return {0,0,0,false,Impl::scriptLimit,-1,0,true};
    if(!impl_->recordable()||impl_->snapshots.empty())return {};
    if(impl_->scripted)
        return {0,impl_->cursor,int(impl_->tape.size()),!impl_->runbook.active,Impl::scriptLimit,
                impl_->pending,impl_->pending>=0&&impl_->replay?impl_->replay->cursor:0,false};
    int first=impl_->snapshots.front().index;
    return {first,impl_->cursor,first+int(impl_->tape.size()),!impl_->runbook.active};
}
bool Game::seekPhysics(int frame){
    if(impl_->scripted)return Impl::seekScript(impl_,frame);
    return impl_->seek(frame);
}
std::vector<PhysicsEvent> Game::physicsEvents()const{
    if(impl_->dynamics)return impl_->dynamics->events();
    std::vector<PhysicsEvent> result;
    for(auto& c:impl_->ctx.bodies.events)result.push_back({c.a,c.b,c.began,c.impulse,c.fraction,c.point,c.normal});
    return result;
}

void Game::debugLogic(bool enabled){
    debugEnabled_=enabled;
    impl_->debugging=enabled;
    if(!enabled)impl_->forgetHistory();
    if(!enabled&&logicPaused())resumeLogic();
}
bool Game::logicPaused() const{return impl_->runbook.stopped;}
void Game::resumeLogic(bool singleStep){
    auto& c=impl_->runbook;
    if(!c.stopped)return;
    c.stopped=false;c.stepInto=singleStep;c.skip=true;
}
void Game::tick(float seconds, const Pad& pad) {
    MemoryScope scope(MemoryTag::Game);
    if(!running()||logicPaused())return;
    impl_->tickCost = {};
    impl_->ctx.world.sounds.clear();
    impl_->ctx.world.console.clear();
    if (!impl_->active || world().phase != Phase::Playing || !std::isfinite(seconds) || seconds <= 0)
        return;
    if(!impl_->runbook.active&&!saves_.empty()){
        bool pressed=pad.save||pad.load||pad.resume;
        if(pressed&&!fileKey_){
            fileKey_=true;
            if(pad.save)updateSave(false);
            else{
                std::string error;
                if(!loadSlot(saves_/(pad.resume?"journey.sav":manualSlot(*impl_->ctx.project)),error)){
                    auto& j=impl_->ctx.world.journal;j.notice=error;j.noticeTime=2.3f;
                }
            }
            return;
        }
        fileKey_=pressed;
        if(world().journal.saving)updateSave(true);
    }
    impl_->debugging=debugEnabled_;
    if(!impl_->runbook.active)impl_->beginRecording();
    if (!impl_->runbook.active)if (const auto* button = impl_->button(pad)) {
        impl_->ctx.play(button->sound);
        Impl::transfer(impl_, button->target, button->resetRun);
        if(!saves_.empty()){
            std::error_code ec;
            impl_->ctx.world.journal.available=fs::is_regular_file(saves_/"journey.sav",ec);
        }
        return;
    }
    auto input = pad;
    if (impl_->input.blockClick) input.click = false;
    if (impl_->input.blockAction) input.action = false;
    double remaining = std::min(seconds, 1.f);
    while (remaining > 1e-7 && world().phase == Phase::Playing) {
        const float dt = static_cast<float>(std::min(remaining, double(stepTime)));
        remaining -= dt;
        impl_->debugging=debugEnabled_;
        const bool resumed=impl_->runbook.active;
        const auto sample=resumed?impl_->ctx.pad:input;
        const auto consumed=resumed?impl_->ctx.dt:dt;
        if(!Impl::advance(impl_,consumed,sample)){
            if(impl_->scripted)impl_->faulted=true;
            return;
        }
        if(logicPaused())return;
        impl_->record(sample,consumed);
        if(resumed)remaining=0;
        input.lookX=input.lookY=0;
        if (const int target = impl_->destination()) {
            Impl::transfer(impl_, target, impl_->ctx.resetRun);
            return;
        }
    }
}

#if defined(FUYA_TEST_ROUTES) && FUYA_TEST_ROUTES
namespace {
constexpr char probeName[]="__fuya_runtime_clock.lua";
unsigned stressCapacity(){
    wchar_t value[16]{};
    SetLastError(ERROR_SUCCESS);
    const auto size=GetEnvironmentVariableW(L"FUYA_STRESS_BODIES",value,16);
    if(!size&&GetLastError()==ERROR_ENVVAR_NOT_FOUND)return 1024;
    if(size&&size<16){
        const std::wstring_view v(value,size);
        if(v==L"0")return 0;
        if(v==L"256")return 256;
        if(v==L"1024")return 1024;
    }
    throw std::runtime_error("FUYA_STRESS_BODIES must be 0, 256 or 1024");
}
std::uint64_t runtimeClock(){
    LARGE_INTEGER now{};
    if(!QueryPerformanceCounter(&now))throw std::runtime_error("Missing runtime clock");
    return std::uint64_t(now.QuadPart);
}
struct CpuTimes {std::uint64_t kernel,user;};
CpuTimes currentCpuTimes(){
    FILETIME creation{},exit{},kernel{},user{};
    if(!GetThreadTimes(GetCurrentThread(),&creation,&exit,&kernel,&user))
        throw std::runtime_error("Missing runtime thread sample");
    auto read=[](FILETIME v){return (std::uint64_t(v.dwHighDateTime)<<32)|v.dwLowDateTime;};
    return {read(kernel),read(user)};
}
}

// Install a real update callback in the live adventure. Only the in-memory
// project is modified, before the renderer borrows any asset references.
// The callback drives the impulse magnitude for the component workload.
// The counter is written back through the same Lua bridge as a normal HUD.
void prepareRuntimeStress(Project& project){
    if(project.asset(probeName)||project.entry!=project.sceneId||!project.space.enabled||
       !project.space.adventure||project.space.scripted)
        throw std::runtime_error("Runtime stress needs a fresh adventure entry");
    Entity e;
    e.id=1;
    for(const auto& item:project.entities){
        if(item.id>=999999999)throw std::runtime_error("No runtime probe ID available");
        e.id=std::max(e.id,item.id+1);
    }
    e.name="Runtime clock";
    e.script=probeName;e.ui=true;e.x=e.y=-1024;e.w=e.h=1;
    project.assets.push_back({probeName,Kind::Lua,R"lua(
function update(self, dt)
    local s=fuya.state
    s.step=((s.step or 0)+1)%65536
    s.elapsed=(s.elapsed or 0)+dt
    self.angle=s.step
    self.vx=2.25
end
)lua"});
    project.entities.push_back(std::move(e));
}

struct RuntimeStress::Impl {
    // Never insert synthetic bodies into the RP3D world or its draw list.
    // Match the 120 Hz stability input, including the short final column.
    World load;
    physics::Simulation sim;
    RuntimeSample frame{};
    unsigned count=stressCapacity();
    bool open{},finished{};
    std::uint64_t tickIndex{},frames{},frequency{};
    struct Step {
        std::uint64_t index{},begin{},end{},events{};
        CpuTimes before{},after{};
        physics::SolverStats stats{};
        double ms{};
    };
    std::vector<Step> pending;
    std::ostringstream csv;

    Impl(){
        LARGE_INTEGER hz{};
        if(!QueryPerformanceFrequency(&hz)||hz.QuadPart<=0)throw std::runtime_error("Runtime QPC frequency");
        frequency=std::uint64_t(hz.QuadPart);
        pending.reserve(4);
        auto& s=load.space;
        s.enabled=s.scripted=true;
        s.objects.reserve(count);
        for(int i=0;i<int(count);++i){
            auto& o=s.objects.emplace_back();
            const auto column=(i-1)/8;
            o.id=i+1;o.role=i?Role3D::Crate:Role3D::Platform;
            o.pos=i?V3{(column%16)*1.25f,.5f+float((i-1)%8),(column/16)*1.25f}:V3{0,-.5f,0};
            o.size=i?V3{1,1,1}:V3{128,1,128};
            auto b=makeComponent(ComponentKind::Body,true);
            b.params["mode"]=i?1:0;b.params["mass"]=1;b.params["gravity"]=i?-9.81f:0;
            b.params["rotate"]=1;b.params["bounce"]=0;b.params["friction"]=.5;
            b.params["shape"]=0;b.params["ccd"]=0;
            o.behaviors.push_back(std::move(b));
        }
        if(count){
            sim.setWorkers(4);sim.reset(load);sim.allowSleep(false);sim.setStepTracing(true);
        }
        csv.exceptions(std::ios::failbit|std::ios::badbit);
        csv<<std::setprecision(12)
           <<"step,tid,qpc_begin,qpc_end,qpc_freq,thread_cycles,sync_qpc,prepare_qpc,warm_qpc,collision_qpc,solve_qpc,finish_qpc,"
             "sync_cycles,prepare_cycles,warm_cycles,collision_cycles,solve_cycles,finish_cycles,"
             "wait_qpc,wait_cycles,wait_calls,blocked_barriers,pid,thread_kernel_100ns,thread_user_100ns,"
             "kernel_total_100ns,user_total_100ns,call_begin,call_end,frame,step_ms,contacts,islands,iterations,events,"
             "penetration_m,residual_mps,reclaimed_lanes,workers,batches\n";
    }

    void solve(float impulse){
        auto& row=pending.emplace_back();
        row.index=++tickIndex;
        for(unsigned c=0;c<count/8;++c)if((tickIndex+13*c)%97==0)
            if(!sim.impulse(int(std::min(count,1+(c+1)*8)),{0,impulse,0}))
                throw std::runtime_error("Runtime component body missing");
        row.before=currentCpuTimes();
        row.begin=runtimeClock();
        sim.stepBound(load,{},stepTime);
        row.end=runtimeClock();
        row.after=currentCpuTimes();
        row.stats=sim.stats();
        row.events=sim.events.size();
        row.ms=1000.*double(row.end-row.begin)/double(frequency);
        const auto& st=row.stats;
        if(st.bodies!=count||st.dynamic+1!=count||st.sleeping||st.contacts<count*850/1024||
            st.islands<count/8||!(st.maxResidual<=.1f&&st.maxPenetration<=.008f))
            throw std::runtime_error("Runtime component contact bounds");
        frame.componentMs+=row.ms;++frame.physicsSteps;
        frame.contacts+=st.contacts;frame.barriers+=st.blockingBarriers;frame.reclaimed+=st.reclaimedLanes;
    }

    void write(const Step& row,std::uint64_t id){
        const auto& st=row.stats;
        const auto& t=st.trace;
        const physics::StepPhase phases[]={t.sync,t.prepare,t.warm,t.collision,t.solve,t.finish};
        physics::StepPhase total{};
        for(auto p:phases){total.qpc+=p.qpc;total.cycles+=p.cycles;}
        if(t.qpcFrequency!=frequency||t.tid!=GetCurrentThreadId()||row.begin>t.qpcBegin||
           t.qpcEnd<t.qpcBegin||row.end<t.qpcEnd||t.qpcEnd-t.qpcBegin!=total.qpc||
           total.cycles!=t.threadCycles||row.after.kernel<row.before.kernel||row.after.user<row.before.user||
           t.waitQpc>t.warm.qpc+t.solve.qpc||t.waitCycles>t.warm.cycles+t.solve.cycles||
           (t.waitCalls&&!st.blockingBarriers))
            throw std::runtime_error("Incomplete physics timeline");
        csv<<row.index<<','<<t.tid<<','<<t.qpcBegin<<','<<t.qpcEnd<<','<<frequency<<','<<t.threadCycles;
        for(auto p:phases)csv<<','<<p.qpc;
        for(auto p:phases)csv<<','<<p.cycles;
        csv<<','<<t.waitQpc<<','<<t.waitCycles<<','<<t.waitCalls<<','<<st.blockingBarriers
           <<','<<GetCurrentProcessId()<<','<<row.after.kernel-row.before.kernel<<','<<row.after.user-row.before.user
           <<','<<row.after.kernel<<','<<row.after.user<<','<<row.begin<<','<<row.end
           <<','<<id<<','<<row.ms<<','<<st.contacts<<','<<st.islands<<','<<st.iterations<<','<<row.events
           <<','<<st.maxPenetration<<','<<st.maxResidual<<','<<st.reclaimedLanes<<','<<st.workers<<','<<st.parallelBatches<<'\n';
    }
};

RuntimeStress::RuntimeStress()=default;
RuntimeStress::~RuntimeStress()=default;
void RuntimeStress::beginRuntimeSample(){
    if(!impl_)impl_=std::make_unique<Impl>();
    auto& r=*impl_;
    if(r.open||r.finished)throw std::logic_error("Runtime sample already started or closed");
    r.frame={};r.frame.bodies=r.count;r.pending.clear();r.open=true;
}
void RuntimeStress::tick(Game& game,float seconds,const Pad& pad){
    MemoryScope physicsScope(MemoryTag::Physics);
    if(!impl_||!impl_->open||seconds!=stepTime)throw std::logic_error("Runtime stress expects one fixed step");
    if(!game.running()||game.logicPaused())throw std::runtime_error("Runtime game stopped");
    if(game.world().phase!=Phase::Playing)return;
    const auto marker=[&]() -> const Entity& {
        const auto& entities=game.world().entities;
        if(entities.empty()||entities.back().script!=probeName)throw std::runtime_error("Runtime Lua owner missing");
        return entities.back();
    };
    const float expected=std::fmod(marker().angle+1.f,65536.f);
    game.tick(seconds,pad);
    const auto profile=game.profile();
    const auto& owner=marker();
    if(!game.running()||!game.error().empty()||!profile.luaCalls||!profile.luaBytes||
       owner.angle!=expected||owner.vx!=2.25f)
        throw std::runtime_error("Runtime script failed to advance: "+game.error());
    auto& r=*impl_;
    auto& s=r.frame;
    ++s.ticks;++s.luaUpdates;
    s.luaCalls+=unsigned(profile.luaCalls);s.luaBytes=profile.luaBytes;s.scriptCount=unsigned(profile.scriptCount);
    s.scriptMs+=profile.scriptMs;s.physicsMs+=profile.physicsMs;
    s.rpSteps+=profile.rpSteps;s.rpMs+=profile.rpMs;
    if(r.count)r.solve(owner.vx);
}
void RuntimeStress::endRuntimeSample(std::uint64_t frame){
    if(!impl_||!impl_->open)throw std::logic_error("No runtime sample open");
    for(const auto& row:impl_->pending)impl_->write(row,frame);
    ++impl_->frames;
    impl_->open=false;
}
RuntimeSample RuntimeStress::runtimeSample()const{
    return impl_?impl_->frame:RuntimeSample{};
}
std::string RuntimeStress::takeRuntimeRows(){
    if(!impl_||impl_->open||impl_->finished)throw std::logic_error("No complete runtime rows");
    return std::move(impl_->csv).str();
}
void RuntimeStress::finishRuntimeSamples(){
    if(!impl_||!impl_->frames||impl_->open||impl_->finished||(impl_->count&&!impl_->tickIndex))
        throw std::runtime_error("Incomplete runtime samples");
    if(!impl_->csv.view().empty())throw std::runtime_error("Unpublished runtime rows");
    impl_->finished=true;
}
#endif

} // namespace fuya::studio
