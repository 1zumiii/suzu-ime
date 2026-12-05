#include <cstdio>
#include <cstring>
#include <memory>

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

#include "lua/logic_binding.h"

namespace {

using Lua = std::unique_ptr<lua_State, decltype(&lua_close)>;

Lua make_vm() {
    Lua L(luaL_newstate(), lua_close);
    if (!L) return L;
    luaL_openlibs(L.get());
    suzu::lua::push_logic(L.get());
    lua_setglobal(L.get(), "logic");
    return L;
}

bool init_processor(lua_State * L) {
    if (luaL_dostring(L, R"(
        local backend = {}
        logic.set_backend(backend)
        local processor = logic.processor({
            schema_id = function() return "same-schema-after-reload" end,
            cfg = function(kind, key)
                if kind == "i" and key == "llm_rerank/cpu_cores" then return 2 end
            end,
        })
        processor:init()
        assert(backend.n_threads == 2, "backend config was not applied")
    )") == LUA_OK) return true;
    std::fprintf(stderr, "%s\n", lua_tostring(L, -1));
    return false;
}

}  // namespace

int main() {
    auto first = make_vm();
    if (!first) return 1;
    lua_pushliteral(first.get(), "reserve the backend reference");
    const int old_ref = luaL_ref(first.get(), LUA_REGISTRYINDEX);
    luaL_unref(first.get(), LUA_REGISTRYINDEX, old_ref);
    if (!init_processor(first.get())) return 1;
    first.reset();

    auto restarted = make_vm();
    if (!restarted) return 1;
    lua_pushliteral(restarted.get(), "independent reference");
    const int ref = luaL_ref(restarted.get(), LUA_REGISTRYINDEX);
    if (ref != old_ref) {
        std::fprintf(stderr, "test did not exercise reuse of the Lua registry slot\n");
        return 1;
    }
    if (!init_processor(restarted.get())) return 1;
    lua_rawgeti(restarted.get(), LUA_REGISTRYINDEX, ref);
    const char * value = lua_tostring(restarted.get(), -1);
    if (!value || std::strcmp(value, "independent reference") != 0) {
        std::fprintf(stderr, "backend registration replaced a reference in the restarted Lua VM\n");
        return 1;
    }
    return 0;
}
