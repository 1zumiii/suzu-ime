#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

extern "C" {
#include <lauxlib.h>
#include <lualib.h>
}

#include "lua/logic_binding.h"
#include "suzu_core.h"

namespace fs = std::filesystem;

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

bool test_recent_scan(lua_State * L) {
    const std::string user_dir = (fs::temp_directory_path() / "suzu_recent_scan_test").u8string();
    lua_pushlstring(L, user_dir.data(), user_dir.size());
    lua_setglobal(L, "recent_scan_test_dir");
    if (luaL_dostring(L, R"(
        local recent = logic.recent({
            user_dir = function() return recent_scan_test_dir end,
            cfg = function(kind, key)
                if kind == "i" and key == "recent_boost_filter/scan" then return 17 end
                if kind == "b" and key == "recent_boost_filter/pairs" then return false end
            end,
        }, "recent_boost_filter")
        assert(recent:scan() == 17, "recent scan did not return the configured limit")
    )") == LUA_OK) return true;
    std::fprintf(stderr, "%s\n", lua_tostring(L, -1));
    return false;
}

#if defined(_WIN32)
bool verify_windows_single_module(const fs::path & expected_dir) {
    HMODULE h_mod = GetModuleHandleW(L"rime_llm.dll");
    if (!h_mod) {
        std::fprintf(stderr, "rime_llm.dll is not loaded in process\n");
        return false;
    }

    wchar_t path_buf[MAX_PATH * 4]{};
    DWORD len = GetModuleFileNameW(h_mod, path_buf, static_cast<DWORD>(std::size(path_buf)));
    if (len == 0 || len >= std::size(path_buf)) {
        std::fprintf(stderr, "GetModuleFileNameW failed for rime_llm.dll\n");
        return false;
    }

    std::error_code ec;
    fs::path loaded_path = fs::weakly_canonical(fs::path(path_buf), ec);
    fs::path expected_path = fs::weakly_canonical(expected_dir / L"rime_llm.dll", ec);
    if (loaded_path != expected_path) {
        std::fprintf(stderr, "unexpected rime_llm.dll path: loaded=%s expected=%s\n",
                     loaded_path.u8string().c_str(), expected_path.u8string().c_str());
        return false;
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) {
        std::fprintf(stderr, "CreateToolhelp32Snapshot failed\n");
        return false;
    }
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    int rime_llm_count = 0;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, L"rime_llm.dll") == 0) {
                ++rime_llm_count;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);

    if (rime_llm_count != 1) {
        std::fprintf(stderr, "expected rime_llm.dll load count == 1, got %d\n", rime_llm_count);
        return false;
    }
    std::printf("verified single module: %s (count=%d)\n",
                loaded_path.u8string().c_str(), rime_llm_count);
    return true;
}
#endif

// 在同一进程内同时通过 C ABI 和 Lua require("rime_llm") 观测同一实例的状态变化。
bool test_single_engine_c_and_lua() {
#if defined(_WIN32)
    wchar_t exe_buf[MAX_PATH * 4]{};
    DWORD exe_len = GetModuleFileNameW(nullptr, exe_buf, static_cast<DWORD>(std::size(exe_buf)));
    if (exe_len == 0 || exe_len >= std::size(exe_buf)) return false;
    fs::path exe_dir = fs::path(exe_buf).parent_path();
    std::string cpath_pattern = (exe_dir / L"?.dll").u8string();
#else
    fs::path exe_dir = fs::current_path();
    std::string cpath_pattern = (exe_dir / "?.so").u8string();
#endif

    fs::path tmp_root = fs::temp_directory_path() / "suzu_lua_binding_single_engine";
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    fs::create_directories(tmp_root, ec);

    SuzuCoreConfig cfg;
    SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
    std::string dir_utf8 = tmp_root.u8string();
    cfg.shared_data_dir = dir_utf8.c_str();
    cfg.user_data_dir = dir_utf8.c_str();
    cfg.app_name = "rime.suzu.lua_binding_test";

    SuzuCore * core = nullptr;
    SuzuSession * session = nullptr;
    if (suzu_core_create(&cfg, &core) != SUZU_OK || !core) {
        std::fprintf(stderr, "suzu_core_create failed\n");
        return false;
    }
    if (suzu_session_create(core, &session) != SUZU_OK || !session) {
        suzu_core_destroy(core);
        std::fprintf(stderr, "suzu_session_create failed\n");
        return false;
    }

    SuzuHostInfo host;
    SUZU_STRUCT_INIT(SuzuHostInfo, host);
    host.app_id = "test.host";
    const SuzuSnapshot * snap = nullptr;
    suzu_session_activate(session, &host, &snap);
    suzu_snapshot_release(snap);

    // 1. 从 C ABI 推入第一段宿主上文
    SuzuHostContext ctx;
    SUZU_STRUCT_INIT(SuzuHostContext, ctx);
    ctx.text_before_cursor = "单引擎验证一";
    ctx.source = SUZU_CONTEXT_TSF;
    ctx.generation = 1;
    if (suzu_session_set_host_context(session, &ctx) != SUZU_OK) {
        suzu_session_destroy(session);
        suzu_core_destroy(core);
        return false;
    }

    // 2. 在 Lua VM 中通过 package.cpath 加载 rime_llm 并观测 C ABI 写入的状态
    Lua L(luaL_newstate(), lua_close);
    if (!L) {
        suzu_session_destroy(session);
        suzu_core_destroy(core);
        return false;
    }
    luaL_openlibs(L.get());
    lua_getglobal(L.get(), "package");
    lua_pushlstring(L.get(), cpath_pattern.data(), cpath_pattern.size());
    lua_setfield(L.get(), -2, "cpath");
    lua_pop(L.get(), 1);

    if (luaL_dostring(L.get(), R"(
        local m = require("rime_llm")
        assert(type(m) == "table", "rime_llm must return module table")
        local text, src = m.llm_context()
        assert(src == "tsf", "expected src=tsf, got " .. tostring(src))
        assert(text == "单引擎验证一", "expected first context, got " .. tostring(text))
        _G._suzu_mod = m
    )") != LUA_OK) {
        std::fprintf(stderr, "Lua first observation failed: %s\n", lua_tostring(L.get(), -1));
        suzu_session_destroy(session);
        suzu_core_destroy(core);
        return false;
    }

    // 3. 再次通过 C ABI 变更状态，确认同一 Lua 模块立刻观测到新值
    ctx.text_before_cursor = "单引擎验证二";
    ctx.generation = 2;
    if (suzu_session_set_host_context(session, &ctx) != SUZU_OK) {
        suzu_session_destroy(session);
        suzu_core_destroy(core);
        return false;
    }

    if (luaL_dostring(L.get(), R"(
        local text, src = _G._suzu_mod.llm_context()
        assert(src == "tsf", "expected src=tsf after update, got " .. tostring(src))
        assert(text == "单引擎验证二", "expected second context, got " .. tostring(text))
        assert(type(_G._suzu_mod.status()) == "string", "status() must return string")
    )") != LUA_OK) {
        std::fprintf(stderr, "Lua second observation failed: %s\n", lua_tostring(L.get(), -1));
        suzu_session_destroy(session);
        suzu_core_destroy(core);
        return false;
    }

#if defined(_WIN32)
    if (!verify_windows_single_module(exe_dir)) {
        suzu_session_destroy(session);
        suzu_core_destroy(core);
        return false;
    }
#endif

    L.reset();
    suzu_session_destroy(session);
    suzu_core_destroy(core);
    fs::remove_all(tmp_root, ec);
    return true;
}

}  // namespace

int main() {
    auto first = make_vm();
    if (!first) return 1;
    lua_pushliteral(first.get(), "reserve the backend reference");
    const int old_ref = luaL_ref(first.get(), LUA_REGISTRYINDEX);
    luaL_unref(first.get(), LUA_REGISTRYINDEX, old_ref);
    if (!init_processor(first.get()) || !test_recent_scan(first.get())) return 1;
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
    restarted.reset();

    if (!test_single_engine_c_and_lua()) {
        return 1;
    }
    std::printf("lua_binding_test 全部通过\n");
    return 0;
}
