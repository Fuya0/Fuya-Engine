#include "fuya/project.hpp"

#include <lua.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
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
    World world;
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
        return 0;
    }

    static int play(lua_State* L) {
        std::size_t size{};
        const char* name = luaL_checklstring(L, 1, &size);
        action(L).play({name, size});
        return 0;
    }

    static int win(lua_State* L) { action(L).world.phase = Phase::Won; return 0; }
    static int lose(lua_State* L) { action(L).world.phase = Phase::Lost; return 0; }

    void globals() {
        lua_pushglobaltable(L_);
        number(L_, "mouse_x", ctx_.pad.mx);
        number(L_, "mouse_y", ctx_.pad.my);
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
        lua_register(L, "key", key);
        lua_register(L, "add_score", addScore);
        lua_register(L, "play", play);
        lua_register(L, "win", win);
        lua_register(L, "lose", lose);
        s.globals();
        lua_newtable(L);
        s.table_ = luaL_ref(L, LUA_REGISTRYINDEX);
        syntax(L);
        lua_call(L, 0, 0);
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

    bool compile(const Asset& asset, std::string& error, bool syntaxOnly = false) {
        L_ = lua_newstate(allocate, this);
        if (!L_) { error = "Lua memory limit"; return false; }
        source_ = &asset;
        const bool ok = run(syntaxOnly ? syntax : load, error);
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

bool intersects(const Entity& a, const Entity& b) {
    return a.visible && b.visible && a.collider && b.collider &&
        std::abs(a.x - b.x) * 2 < a.w + b.w && std::abs(a.y - b.y) * 2 < a.h + b.h;
}

using Contact = std::pair<int, int>;

} // namespace

struct Game::Impl {
    Context ctx;
    int goal{}, initialLives{};
    double immunity{};
    std::set<Contact> contacts;
    std::vector<std::unique_ptr<Script>> scripts;
    std::string diagnostic;
    std::unique_ptr<Impl> previous;
    bool active{};

    void inherit(const Impl& source) {
        auto& world = ctx.world;
        const auto& old = source.ctx.world;
        world.time = old.time;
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
            e.speed = prior->speed;
            e.color = prior->color;
            e.text = prior->text;
            e.visible = prior->visible;
        }
    }

    bool prepare(const Project& project, const Impl* old, std::string& error) {
        if (project.width <= 0 || project.height <= 0) {
            error = "Invalid project dimensions";
            return false;
        }
        ctx.width = project.width;
        ctx.height = project.height;
        goal = project.goal;
        initialLives = ctx.world.lives = project.lives;
        ctx.world.entities = project.entities;
        if (old) inherit(*old);
        for (const auto& a : project.assets) {
            if (a.kind == Kind::Audio) ctx.audio.push_back(a.name);
            if (a.kind == Kind::Lua && std::none_of(project.entities.begin(), project.entities.end(),
                [&](const Entity& e) { return e.script == a.name; })) {
                Script check(ctx);
                if (!check.compile(a, error, true)) {
                    error = a.name + ": " + error;
                    return false;
                }
            }
        }

        scripts.resize(ctx.world.entities.size());
        for (std::size_t i = 0; i < scripts.size(); ++i) {
            const auto& e = ctx.world.entities[i];
            if (e.script.empty()) continue;
            const auto* asset = project.asset(e.script);
            if (!asset || asset->kind != Kind::Lua) {
                error = e.script + ": missing Lua asset";
                return false;
            }
            scripts[i] = std::make_unique<Script>(ctx);
            if (!scripts[i]->compile(*asset, error)) {
                error = e.script + ": " + error;
                return false;
            }
        }
        active = true;
        return true;
    }

    bool run(std::size_t index, const Entity* other = nullptr) {
        auto& vm = scripts[index];
        auto& self = ctx.world.entities[index];
        if (!vm || vm->call(self, other, diagnostic)) return true;
        diagnostic = self.script + ": " + diagnostic;
        vm.reset(); // A failing update cannot repeatedly stall future frames.
        return false;
    }

    void touch(Entity& obstacle) {
        auto& world = ctx.world;
        if (obstacle.pickup) {
            obstacle.visible = false;
            ctx.add(1);
            ctx.play(obstacle.sound);
        } else if (obstacle.hazard && immunity <= 0 && initialLives > 0) {
            world.lives = std::max(0, world.lives - 1);
            immunity = 1;
            ctx.play(obstacle.sound);
        }
    }

    bool step(float seconds, const Pad& pad) {
        auto& world = ctx.world;
        auto& entities = world.entities;
        ctx.pad = pad;
        ctx.dt = seconds;
        ctx.budget = sceneInstructions;
        world.time += seconds;
        immunity = std::max(0., immunity - seconds);
        for (std::size_t i = 0; i < entities.size(); ++i) {
            auto& e = entities[i];
            if (!e.visible) continue;
            if (!run(i)) return false;
            if (e.visible) move(e, ctx);
        }

        std::set<Contact> now;
        for (std::size_t i = 0; i < entities.size(); ++i) {
            auto& a = entities[i];
            if (!a.visible || !a.collider) continue;
            for (auto j = i + 1; j < entities.size(); ++j) {
                auto& b = entities[j];
                if (!intersects(a, b)) continue;
                const Contact pair = std::minmax(a.id, b.id);
                now.insert(pair);
                if (!contacts.contains(pair)) {
                    if (!run(i, &b) || !run(j, &a)) return false;
                }
                if (a.control) touch(b);
                if (b.control) touch(a);
                if (!a.visible) break;
            }
        }
        contacts.swap(now);
        if (world.phase == Phase::Playing) {
            if (initialLives > 0 && world.lives <= 0) world.phase = Phase::Lost;
            else if (goal > 0 && world.score >= goal) world.phase = Phase::Won;
        }
        return true;
    }

    // Compile and simulate a disposable frame before accepting a script.
    // Build fresh VMs afterward so no score, sound, Lua upvalue or input leaks
    // out of that probe into the first real frame.
    static std::unique_ptr<Impl> stage(const Project& project, const Impl* old, std::string& error) {
        error.clear();
        auto candidate = std::make_unique<Impl>();
        if (!candidate->prepare(project, old, error)) return {};
        if (std::any_of(candidate->scripts.begin(), candidate->scripts.end(),
                        [](const auto& script) { return bool(script); })) {
            if (!candidate->step(stepTime, {})) {
                error = candidate->diagnostic;
                return {};
            }
            candidate = std::make_unique<Impl>();
            if (!candidate->prepare(project, old, error)) return {};
        }
        return candidate;
    }
};

Game::Game() : impl_(std::make_unique<Impl>()) {}
Game::~Game() = default;
const World& Game::world() const { return impl_->ctx.world; }
std::string Game::error() const { return impl_->diagnostic; }

bool Game::start(const Project& project, std::string& error) {
    auto next = Impl::stage(project, nullptr, error);
    if (!next) { impl_->diagnostic = error; return false; }
    impl_ = std::move(next);
    return true;
}

bool Game::reload(const Project& project, std::string& error) {
    if (!impl_->active) return start(project, error);
    auto next = Impl::stage(project, impl_.get(), error);
    if (!next) { impl_->diagnostic = error; return false; }
    impl_->previous.reset();
    next->previous = std::move(impl_);
    impl_ = std::move(next);
    return true;
}

void Game::tick(float seconds, const Pad& pad) {
    impl_->ctx.world.sounds.clear();
    if (!impl_->active || !std::isfinite(seconds) || seconds <= 0) return;
    double remaining = std::min(seconds, 1.f);
    while (remaining > 1e-7 && world().phase == Phase::Playing) {
        const float dt = static_cast<float>(std::min(remaining, double(stepTime)));
        remaining -= dt;
        if (std::none_of(impl_->scripts.begin(), impl_->scripts.end(), [](const auto& vm) { return bool(vm); })) {
            impl_->step(dt, pad);
            continue;
        }

        // An input-dependent failure can be invisible during preflight. Roll
        // back the failed tick, retain the last good scene, then retry once.
        const auto saved = world();
        const auto immunity = impl_->immunity;
        if (impl_->step(dt, pad)) continue;
        impl_->ctx.world = saved;
        impl_->immunity = immunity;
        if (!impl_->previous) return;
        auto previous = std::move(impl_->previous);
        previous->inherit(*impl_);
        previous->diagnostic = impl_->diagnostic;
        previous->ctx.world.sounds = saved.sounds;
        impl_ = std::move(previous);
        if (!impl_->step(dt, pad)) return;
    }
}

} // namespace fuya::studio
