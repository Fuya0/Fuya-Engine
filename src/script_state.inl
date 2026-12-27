// Per-run Lua data. Identify a component by stable owner IDs AND script name,
// never by a mutable vector position. VM code, callbacks and pointers stay local.
using ScriptKey = std::tuple<int, int, std::string>;
using ScriptBank = std::map<ScriptKey, std::string>;

namespace script_state {
constexpr std::size_t maxBlob = 64 * 1024;
constexpr std::size_t maxBytes = 512 * 1024;
constexpr std::size_t maxScripts = 2048;
constexpr int maxTables = 1024;
constexpr int maxPairs = 4096;

// Binary v1 graph: table #1 is the root. Each 'r' references an existing
// table or discovers exactly one new table. Records follow breadth first.
// This represents cycles, aliases and arbitrary string bytes without recursion,
// compiling Lua source, or converting large integers through floating point.
// Only trivial locals cross a Lua API call (including Lua's longjmp on OOM).
static_assert(sizeof(lua_Integer) == 8 && sizeof(lua_Number) == 8);
static_assert(std::endian::native == std::endian::little);
struct Writer {
    lua_State* L;
    std::string& bytes; // caller reserves maxBlob before entering lua_pcall
    int ids{}, queue{}, count{}, pairs{};

    void raw(const char* data, size_t size) {
        if (size > maxBlob - bytes.size()) luaL_error(L, "fuya.state exceeds 64 KiB");
        bytes.append(data, size);
    }
    template<class T> void put(T n) { raw(reinterpret_cast<const char*>(&n), sizeof n); }

    int reference(int pos) {
        pos = lua_absindex(L, pos);
        lua_pushvalue(L, pos);
        lua_rawget(L, ids);
        int index = int(lua_tointeger(L, -1));
        lua_pop(L, 1);
        if (!index) {
            if (++count > maxTables) luaL_error(L, "fuya.state exceeds 1024 tables");
            index = count;
            lua_pushvalue(L, pos);
            lua_pushinteger(L, index);
            lua_rawset(L, ids);
            lua_pushvalue(L, pos);
            lua_rawseti(L, queue, index);
        }
        return index;
    }

    void value(int pos, bool key) {
        switch (lua_type(L, pos)) {
        case LUA_TBOOLEAN: put(lua_toboolean(L, pos) ? 't' : 'f'); return;
        case LUA_TNUMBER: {
            if (lua_isinteger(L, pos)) { put('i'); put(lua_tointeger(L, pos)); return; }
            auto n = lua_tonumber(L, pos);
            if (!std::isfinite(n)) luaL_error(L, "fuya.state contains a non-finite number");
            put('d'); put(n); return;
        }
        case LUA_TSTRING: {
            size_t len;
            const char* bytesIn = lua_tolstring(L, pos, &len);
            put('s'); put(uint32_t(len)); raw(bytesIn, len); return;
        }
        case LUA_TTABLE:
            if (!key) { put('r'); put(uint32_t(reference(pos))); return; }
            break;
        }
        luaL_error(L, "unsupported fuya.state %s type: %s", key ? "key" : "value", luaL_typename(L, pos));
    }

    void write() {
        if (lua_getglobal(L, "fuya") != LUA_TTABLE || lua_getfield(L, -1, "state") != LUA_TTABLE)
            luaL_error(L, "fuya.state must be a table");
        int root = lua_gettop(L);
        lua_newtable(L); ids = lua_gettop(L);
        lua_newtable(L); queue = lua_gettop(L);
        reference(root);
        put('1');
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(L, queue, i);
            lua_pushnil(L);
            while (lua_next(L, -2)) {
                if (++pairs > maxPairs) luaL_error(L, "fuya.state exceeds 4096 entries");
                value(-2, true);
                value(-1, false);
                lua_pop(L, 1);
            }
            put('.');
            lua_pop(L, 1);
        }
    }
};

struct Reader {
    lua_State* L;
    std::string_view bytes;
    int queue{}, count{}, pairs{};

    template<class T> T get() {
        if (bytes.size() < sizeof(T)) luaL_error(L, "truncated fuya.state");
        T n;
        std::memcpy(&n, bytes.data(), sizeof(T));
        bytes.remove_prefix(sizeof(T));
        return n;
    }

    void discover() {
        if (++count > maxTables) luaL_error(L, "too many fuya.state tables");
        lua_newtable(L);
        lua_rawseti(L, queue, count);
    }

    void value(char kind, bool key) {
        switch (kind) {
        case 't': case 'f': lua_pushboolean(L, kind == 't'); return;
        case 'i': lua_pushinteger(L, get<lua_Integer>()); return;
        case 'd': {
            auto n = get<lua_Number>();
            if (!std::isfinite(n)) luaL_error(L, "non-finite fuya.state number");
            lua_pushnumber(L, n); return;
        }
        case 's': {
            auto length = get<uint32_t>();
            if (length > bytes.size()) luaL_error(L, "bad fuya.state string");
            lua_pushlstring(L, bytes.data(), length);
            bytes.remove_prefix(length);
            return;
        }
        case 'r':
            if (!key) {
                auto ref = get<uint32_t>();
                if (ref == uint32_t(count + 1)) discover();
                if (!ref || ref > uint32_t(count)) luaL_error(L, "bad fuya.state reference");
                lua_rawgeti(L, queue, ref);
                return;
            }
            break;
        }
        luaL_error(L, "bad fuya.state type");
    }

    void read() {
        if (get<char>() != '1') luaL_error(L, "unsupported fuya.state version");
        lua_newtable(L); queue = lua_gettop(L);
        discover();
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(L, queue, i);
            for (char key = get<char>(); key != '.'; key = get<char>()) {
                if (++pairs > maxPairs) luaL_error(L, "too many fuya.state entries");
                value(key, true);
                lua_pushvalue(L, -1);
                if (lua_rawget(L, -3) != LUA_TNIL) luaL_error(L, "duplicate fuya.state key");
                lua_pop(L, 1);
                value(get<char>(), false);
                lua_rawset(L, -3);
            }
            lua_pop(L, 1);
        }
        if (!bytes.empty()) luaL_error(L, "trailing fuya.state data");
        lua_rawgeti(L, queue, 1);
        lua_remove(L, queue);
    }
};

const Entity* owner(const Project& p, int scene, int entity) {
    if (auto* s = p.scene(scene))
        for (auto& e : s->entities) if (e.id == entity && !e.script.empty()) return &e;
    return nullptr;
}

bool withinBudget(const ScriptBank& bank, std::string& error) {
    size_t used = 0;
    for (auto& [key, blob] : bank) used += blob.size();
    if (used <= maxBytes && bank.size() <= maxScripts) return true;
    error = "fuya.state 总量超过 512 KiB 或脚本数超过 2048";
    return false;
}
} // namespace script_state
