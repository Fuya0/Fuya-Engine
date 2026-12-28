#include "expedition.hpp"
#include "space_game.hpp"
#include "fuya/project.hpp"
#include "fuya/gltf.hpp"
#include "fuya/rigid.hpp"

#include <lua.hpp>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sstream>
#include <iomanip>
#include <fstream>

#include <algorithm>
#include <bit>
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

struct Context {
    // Own the runtime definition, including Lua sources for subsequent scenes.
    // Never retain references into the editor's mutable document.
    std::shared_ptr<const Project> project;
    const Scene* scene{};
    World world;
    rigid::State physics;
    Vec2 cursor;
    int nextScene{}, previousScore{};
    bool resetRun{};
    Pad pad;
    float dt{stepTime};
    int width{}, height{};
    std::size_t bytes{};
    int budget{sceneInstructions};
    std::vector<std::string> audio;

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
        script_state::Writer{L, *script(L).snapshot_}.write();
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
        if (size > oldSize && (size - oldSize > scriptBytes - s.bytes_ ||
                               size - oldSize > sceneBytes - s.ctx_.bytes)) return nullptr;
        void* result{};
        if (size == 0) std::free(ptr);
        else {
            result = std::realloc(ptr, size);
            if (!result) return nullptr;
        }
        s.bytes_ = s.bytes_ - oldSize + size;
        s.ctx_.bytes = s.ctx_.bytes - oldSize + size;
        return result;
    }

    static void hook(lua_State* L, lua_Debug*) {
        auto& s = script(L);
        s.remaining_ -= hookStride;
        s.ctx_.budget -= hookStride;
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
    // only primitive values and type names, with bounded stack storage. No
    // C++ owner crosses a Lua allocation that could longjmp on memory limits.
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
        const bool pressed = (name == "left" && pad.left) || (name == "right" && pad.right) ||
                             (name == "up" && pad.up) || (name == "down" && pad.down) ||
                             (name == "action" && pad.action) || (name == "click" && pad.click);
        lua_pushboolean(L, pressed);
        return 1;
    }

    static Context& action(lua_State* L) {
        auto& s = script(L);
        if (!s.entity_) luaL_error(L, "game actions require an update or collision callback");
        return s.ctx_;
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
        lua_setglobal(L, "math");
        luaopen_string(L);
        for (const char* name : {"dump", "find", "gmatch", "gsub", "match", "pack", "packsize", "unpack"}) {
            lua_pushnil(L);
            lua_setfield(L, -2, name);
        }
        lua_getfield(L, -1, "rep");
        lua_pushcclosure(L, repeat, 1);
        lua_setfield(L, -2, "rep");
        lua_setglobal(L, "string");
        lua_register(L, "print", logLine);
        lua_register(L, "warn", logWarning);
        lua_register(L, "key", key);
        lua_register(L, "add_score", addScore);
        lua_register(L, "play", play);
        lua_register(L, "win", win);
        lua_register(L, "apply_impulse", impulse);
        lua_register(L, "explode", explode);
        lua_register(L, "emit", emit);
        lua_register(L, "goto_scene", gotoScene);
        lua_register(L, "lose", lose);
        s.globals();
        // Seed before executing the chunk so local aliases and migration
        // code see the restored table on their very first access.
        lua_newtable(L);
        if (s.seed_.empty()) lua_newtable(L);
        else decode(L);
        lua_pushvalue(L, -1);
        s.state_ = luaL_ref(L, LUA_REGISTRYINDEX);
        lua_setfield(L, -2, "state");
        lua_setglobal(L, "fuya");
        lua_newtable(L);
        s.table_ = luaL_ref(L, LUA_REGISTRYINDEX);
        syntax(L);
        lua_call(L, 0, 0);
        checkRoot(L);
        if (lua_getglobal(L, "update") != LUA_TFUNCTION)
            return luaL_error(L, "expected function update(self, dt)");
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

    bool run(lua_CFunction fn, std::string& error) {
        remaining_ = instructions;
        deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        lua_sethook(L_, hook, LUA_MASKCOUNT, hookStride);
        lua_pushcfunction(L_, fn);
        if (lua_pcall(L_, 0, 0, 0) == LUA_OK) return true;
        std::size_t n{};
        const auto* msg = lua_type(L_, -1) == LUA_TSTRING ? lua_tolstring(L_, -1, &n) : nullptr;
        error = msg ? std::string(msg, std::min<std::size_t>(n, 512)) : "Lua script error";
        lua_pop(L_, 1);
        return false;
    }

public:
    explicit Script(Context& context) : ctx_(context) {}
    Script(const Script&) = delete;
    Script& operator=(const Script&) = delete;
    ~Script() { if (L_) lua_close(L_); }

    bool save(std::string& bytes, std::string& error) {
        bytes.clear();
        bytes.reserve(script_state::maxBlob);
        snapshot_ = &bytes;
        bool ok = run(encode, error);
        snapshot_ = nullptr;
        return ok;
    }

    // Validate dormant scenes too. Do not run any project code here.
    bool validate(std::string_view seed, std::string& error) {
        L_ = lua_newstate(allocate, this);
        if (!L_) { error = "Lua memory limit"; return false; }
        seed_ = seed;
        return run(decode, error);
    }

    bool compile(const Asset& asset, std::string& error, bool syntaxOnly = false,
                 std::string_view seed = {}) {
        L_ = lua_newstate(allocate, this);
        if (!L_) { error = "Lua memory limit"; return false; }
        seed_ = seed;
        source_ = &asset;
        const bool ok = run(syntaxOnly ? syntax : load, error);
        seed_ = {};
        source_ = nullptr;
        return ok;
    }

    bool call(Entity& entity, const Entity* other, std::string& error) {
        entity_ = &entity;
        other_ = other;
        const bool ok = run(invoke, error);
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

    void inherit(const Impl& source) {
        auto& world = ctx.world;
        const auto& old = source.ctx.world;
        world.time = old.time;
        world.graph=old.graph;world.jumpHeld=old.jumpHeld;
        if(world.space.enabled&&old.space.enabled){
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
        if (reload) {
            std::erase_if(bank, [&](const auto& pair) {
                const auto& [scene, id, name] = pair.first;
                auto* e = script_state::owner(*reload, scene, id);
                return !e || e->script != name;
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
        if(scene.space.enabled){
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

        return deferScripts || attachScripts(error, bank);
    }

    bool run(std::size_t index, const Entity* other = nullptr) {
        auto& vm = scripts[index];
        auto& self = ctx.world.entities[index];
        if (!vm) return true;
        const auto started = std::chrono::steady_clock::now();
        const bool ok = vm->call(self, other, diagnostic);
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

    bool step(float seconds, const Pad& pad) {
        auto& world = ctx.world;
        auto& entities = world.entities;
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
            if (e.visible && e.rigid == Rigid::Off && !screenSpace(e)) move(e, ctx);
        }

        followParents();
        if(world.space.enabled){
            auto begin=std::chrono::steady_clock::now();
            if(dynamics)advanceExpedition(world,*ctx.scene,*dynamics,pad,seconds);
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
            auto result = rigid::advance(ctx.physics, world, *ctx.scene, ctx.width, ctx.height,
                                         pad, ctx.cursor, seconds);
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
                for(auto& o:scene->space.objects)if(o.visible){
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
            if (std::none_of(scene->entities.begin(), scene->entities.end(),
                             [](const Entity& e) { return !e.script.empty(); })) continue;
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

    // A late failure may have updated entities, points, sounds and a queued
    // transfer. Roll back all gameplay state before retrying the old script.
    static bool advance(std::unique_ptr<Impl>& live, float seconds, const Pad& pad) {
        if (!live->scripted) return live->step(seconds, pad);
        // Lua can only read 3D state and the 3D step runs after the last Lua
        // callback. Exclude streamed geometry, terrain and actor paths from
        // this 120 Hz rollback copy; take a full snapshot only on failure.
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
        const auto immunity = live->immunity;
        const auto physics = live->ctx.physics;
        if (live->step(seconds, pad)) return true;
        saved.space = world.space;
        saved.expedition = world.expedition;
        live->ctx.world = saved;
        live->immunity = immunity;
        live->ctx.physics = physics;
        if (!live->previous) return false;
        auto previous = std::move(live->previous);
        previous->inherit(*live);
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
        if (live->step(seconds, pad)) return true;
        live->ctx.world = saved;
        live->immunity = immunity;
        live->ctx.physics = physics;
        return false;
    }
};

#include "checkpoint.inl"

Game::Game() : impl_(std::make_unique<Impl>()) {}
Game::~Game() = default;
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
    return result;
}
std::string Game::error() const { return impl_->diagnostic; }

bool Game::start(const Project& project, std::string& error, bool fromCurrent) {
    auto next = Impl::stage(project, fromCurrent ? project.sceneId : project.entry, nullptr, error);
    if (!next) { impl_->diagnostic = error; return false; }
    impl_ = std::move(next);
    if(!saves_.empty())saveFolder(saves_);
    return true;
}

bool Game::reload(const Project& project, std::string& error) {
    if (!impl_->active) return start(project, error);
    auto next = Impl::stage(project, world().sceneId, impl_.get(), error);
    if (!next) { impl_->diagnostic = error; return false; }
    impl_->previous.reset();
    next->previous = std::move(impl_);
    impl_ = std::move(next);
    return true;
}

void Game::tick(float seconds, const Pad& pad) {
    impl_->tickCost = {};
    impl_->ctx.world.sounds.clear();
    impl_->ctx.world.console.clear();
    if (!impl_->active || world().phase != Phase::Playing || !std::isfinite(seconds) || seconds <= 0)
        return;
    if(!saves_.empty()){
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
    if (const auto* button = impl_->button(pad)) {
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
        if (!Impl::advance(impl_, dt, input)) return;
        input.lookX=input.lookY=0;
        if (const int target = impl_->destination()) {
            Impl::transfer(impl_, target, impl_->ctx.resetRun);
            return;
        }
    }
}

} // namespace fuya::studio
