// librime_llm.so — 守护进程客户端的 Lua 包装，对 Lua 暴露与进程内模块同名的接口，推理由守护进程 rimellmd 完成。
// 由 package.loadlib("librime_llm.so", "luaopen_rime_llm") 加载。
// 连接、计数、各 RPC 与时限都在 client_core（不含 Lua 头文件）；JNI 导出在 client_jni.cpp。
// Trime 内置 librime_jni.so 时不经这里，直接用 daemon_backend.h 的 AiBackend。
#include <cstring>
#include <string>
#include <vector>

#include "client/client_core.h"
#include "lua/logic_binding.h"
#include "lua/lua_common.h"

namespace {

namespace sl = suzu::lua;
namespace cl = suzu::client;
using cl::conn;

int l_score(lua_State * L) {
    size_t n = 0;
    const char * ctx = luaL_checklstring(L, 1, &n);
    luaL_checktype(L, 2, LUA_TTABLE);
    bool allow_sync = sl::read_allow_sync(L, 3);
    std::vector<std::string> cands = sl::read_candidates(L, 2, cl::kMaxCandidates);
    std::string why;
    std::vector<std::string> ranked;
    std::vector<double> scores;
    if (!cl::score(std::string(ctx, n), cands, allow_sync ? cl::sync_budget_ms() : cl::budget_ms(), &why, &ranked, &scores))
        return sl::push_skip(L, why.c_str());
    sl::remember_scores(ranked, scores);
    sl::push_ranking(L, ranked, scores);   // 应答已按分数降序，这里稳定排序不改变顺序
    return 1;
}

// generate(上文, 输入串, k = 10, allow_sync = true)：候选生成（守护进程版本 3 起）。与进程内模块同一接口
int l_generate(lua_State * L) {
    size_t cn = 0, in_n = 0;
    const char * ctx = luaL_checklstring(L, 1, &cn);
    const char * in = luaL_checklstring(L, 2, &in_n);
    lua_Integer k = luaL_optinteger(L, 3, 10);
    bool allow_sync = sl::read_allow_sync(L, 4);
    std::string why;
    std::vector<std::string> words;
    std::vector<double> scores;
    std::vector<int> ranks;
    if (!cl::generate(std::string(ctx, cn), std::string(in, in_n), k, allow_sync ? cl::sync_budget_ms() : cl::budget_ms(),
                      &why, &words, &scores, &ranks))
        return sl::push_skip(L, why.c_str());
    return sl::push_generated(L, words, scores, ranks, (int)words.size());
}

// lattice(上文, 输入串, beam = 1, max_h = 7, budget_ms = budget_ms, max_abbrev = 0)：词图神经束搜索，与进程内模块同一接口
int l_lattice(lua_State * L) {
    size_t cn = 0, in_n = 0;
    const char * ctx = luaL_checklstring(L, 1, &cn);
    const char * in = luaL_checklstring(L, 2, &in_n);
    lua_Integer beam = luaL_optinteger(L, 3, 1);
    lua_Integer max_h = luaL_optinteger(L, 4, 7);
    int budget = lua_isnumber(L, 5) ? (int)lua_tointeger(L, 5) : cl::budget_ms();
    lua_Integer max_abbrev = luaL_optinteger(L, 6, 0);
    std::string why;
    std::vector<std::string> texts;
    std::vector<double> scores;
    if (!cl::lattice(std::string(ctx, cn), std::string(in, in_n), beam, max_h, budget, max_abbrev, &why, &texts, &scores))
        return sl::push_skip(L, why.c_str());
    lua_createtable(L, (int)texts.size(), 0);
    for (size_t i = 0; i < texts.size(); i++) {
        lua_createtable(L, 0, 2);
        lua_pushlstring(L, texts[i].data(), texts[i].size());
        lua_setfield(L, -2, "w");
        lua_pushnumber(L, scores[i]);
        lua_setfield(L, -2, "s");
        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }
    return 1;
}

// mixed(上文, 输入串, beam = 1, max_h = 7, budget_ms = budget_ms, 选项表)：中英混输（M），与进程内模块同一接口。
// 旧守护进程不认识 M，应答 ERR，返回 nil, "unsupported"
int l_mixed(lua_State * L) {
    size_t cn = 0, in_n = 0;
    const char * ctx = luaL_checklstring(L, 1, &cn);
    const char * in = luaL_checklstring(L, 2, &in_n);
    lua_Integer beam = luaL_optinteger(L, 3, 1);
    lua_Integer max_h = luaL_optinteger(L, 4, 7);
    int budget = lua_isnumber(L, 5) ? (int)lua_tointeger(L, 5) : cl::budget_ms();
    cl::MixedParams p;
    auto num_field = [&](const char * k) {
        std::string v;
        if (lua_istable(L, 6)) {
            lua_getfield(L, 6, k);
            if (lua_isnumber(L, -1)) v = cl::format_number((double)lua_tonumber(L, -1));
            lua_pop(L, 1);
        }
        return v;
    };
    p.dict_letter = num_field("dict_letter");
    p.unk_letter = num_field("unk_letter");
    p.edge = num_field("edge");
    p.cap_pinyin = num_field("cap_pinyin");
    p.case_variant = num_field("case_variant");
    p.ctx_mode = num_field("ctx_mode");
    if (lua_istable(L, 6)) {
        lua_getfield(L, 6, "lower");
        p.lower = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 6, "lower_ambiguous");
        p.lower_ambiguous = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        p.lower_extra = num_field("lower_extra");
    }
    std::string why;
    cl::MixedReply r;
    if (!cl::mixed(std::string(ctx, cn), std::string(in, in_n), beam, max_h, budget, p, &why, &r))
        return sl::push_skip(L, why.c_str());
    lua_createtable(L, 0, 2);
    lua_createtable(L, (int)r.texts.size(), 0);
    for (size_t i = 0; i < r.texts.size(); i++) {
        lua_createtable(L, 0, 2);
        lua_pushlstring(L, r.texts[i].data(), r.texts[i].size());
        lua_setfield(L, -2, "w");
        lua_pushnumber(L, r.scores[i]);
        lua_setfield(L, -2, "s");
        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }
    lua_setfield(L, -2, "paths");
    if (r.has_plain) {
        lua_pushnumber(L, r.plain);
        lua_setfield(L, -2, "plain");
    }
    return 1;
}

// score_gen(上文, 候选表, 输入串, k = 10, 模式 = "both" | "gen_first")：与进程内模块同一接口，共用第一阶段时限。
int l_score_gen(lua_State * L) {
    size_t cn = 0, in_n = 0;
    const char * cp = luaL_checklstring(L, 1, &cn);
    luaL_checktype(L, 2, LUA_TTABLE);
    const char * ip = luaL_checklstring(L, 3, &in_n);
    lua_Integer k = luaL_optinteger(L, 4, 10);
    bool gen_first = strcmp(luaL_optstring(L, 5, "both"), "gen_first") == 0;
    std::vector<std::string> cands = sl::read_candidates(L, 2, cl::kMaxCandidates);
    cl::ScoreGenResult r;
    cl::score_gen(std::string(cp, cn), cands, std::string(ip, in_n), k, gen_first, &r);
    sl::ScoreGenOut o;
    o.score_tried = r.score_tried;
    o.score_ok = r.score_ok;
    o.why = std::move(r.why);
    o.cands = std::move(r.cands);
    o.scores = std::move(r.scores);
    o.gen_tried = r.gen_tried;
    o.gen_ok = r.gen_ok;
    o.gen_why = std::move(r.gen_why);
    o.words = std::move(r.words);
    o.gen_scores = std::move(r.gen_scores);
    o.ranks = std::move(r.ranks);
    o.matched = r.matched;
    return sl::push_score_gen(L, o);
}

int l_get_scores(lua_State * L) { sl::push_last_scores(L); return 1; }

int l_prepare(lua_State * L) {
    size_t n = 0;
    const char * ctx = luaL_checklstring(L, 1, &n);
    lua_pushboolean(L, cl::prepare(std::string(ctx, n)));
    return 1;
}

int l_is_ready(lua_State * L) {
    lua_pushboolean(L, cl::is_ready());
    return 1;
}

int l_touch(lua_State *) {
    cl::touch();
    return 0;
}

int l_screen_off(lua_State * L) {
    lua_pushboolean(L, cl::screen_off(lua_toboolean(L, 1) != 0));
    return 1;
}

int l_status(lua_State * L) {
    auto s = cl::status();
    if (!s) { lua_pushnil(L); return 1; }
    lua_pushlstring(L, s->data(), s->size());
    return 1;
}

int l_set_enabled(lua_State * L) {
    lua_pushboolean(L, cl::set_enabled(lua_toboolean(L, 1) != 0));
    return 1;
}

int l_set_lexicon(lua_State * L) {
    lua_pushboolean(L, cl::set_lexicon(luaL_checkstring(L, 1)));
    return 1;
}

int l_connected(lua_State * L) { lua_pushboolean(L, cl::connected()); return 1; }

// 光标上文：改版 Trime 读输入框里光标前的文字，经 JNI（SuzuAppContext）写进来，Lua 用 llm_context 读。
// 空串时返回 nil，Lua 退回上屏历史。
int l_llm_context(lua_State * L) {
    std::string t = cl::app_context();
    if (t.empty()) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L, t.data(), t.size());
    lua_pushstring(L, "app");
    return 2;
}

// fix_note(所选词, 候选表, 是否选了 AI 改过的首位)：登记；fix_note() 或参数不是表：清空
int l_fix_note(lua_State * L) {
    std::vector<std::string> cands;
    size_t wl = 0;
    const char * w = lua_isstring(L, 1) ? lua_tolstring(L, 1, &wl) : nullptr;
    if (w && lua_istable(L, 2)) cands = sl::read_candidates(L, 2, 8);
    std::string word = w ? std::string(w, wl) : std::string();
    bool aichg = lua_toboolean(L, 3) != 0;
    cl::fix_note(w ? &word : nullptr, cands, aichg);
    return 0;
}

// lookup_take()：有待处理的请求时返回 编号、文字、光标位置（字数，从 0 起），否则返回 nil
int l_lookup_take(lua_State * L) {
    auto t = cl::lookup_take();
    if (!t) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, t->id);
    lua_pushlstring(L, t->text.data(), t->text.size());
    lua_pushinteger(L, t->cur);
    return 3;
}

// lookup_put(编号, 起点, 终点, 词表)：起点、终点为字数（从 0 起，不含终点），词表第一个是原词，其后是同音词，
// 其他长度的候选带前缀 \x01起点:终点:（混排用）；只传编号表示没找到
int l_lookup_put(lua_State * L) {
    long long id = (long long)luaL_checkinteger(L, 1);
    if (lua_isinteger(L, 2) && lua_isinteger(L, 3) && lua_istable(L, 4)) {
        long long s = (long long)lua_tointeger(L, 2), e = (long long)lua_tointeger(L, 3);
        std::vector<std::string> ws = sl::read_candidates(L, 4, 32);
        cl::lookup_put(id, true, s, e, ws);
    } else {
        cl::lookup_put(id, false, 0, 0, {});
    }
    return 0;
}

int l_noop(lua_State *) { return 0; }
int l_false(lua_State * L) { lua_pushboolean(L, 0); return 1; }

int l_index(lua_State * L) {
    const char * k = luaL_checkstring(L, 2);
    if (!strcmp(k, "model_path")) lua_pushstring(L, cl::model_path().c_str());
    else if (!strcmp(k, "n_threads")) lua_pushinteger(L, cl::n_threads());
    else if (!strcmp(k, "n_seq_max")) lua_pushinteger(L, cl::n_seq_max());
    else if (!strcmp(k, "idle_unload_sec")) lua_pushinteger(L, cl::idle_unload_sec());
    else if (!strcmp(k, "log_dir")) lua_pushstring(L, conn().token_dir().c_str());
    else if (!strcmp(k, "port")) lua_pushinteger(L, conn().port());
    else if (!strcmp(k, "budget_ms")) lua_pushinteger(L, cl::budget_ms());
    else if (!strcmp(k, "timeouts")) lua_pushinteger(L, (lua_Integer)sl::timeouts());
    else if (!strcmp(k, "sync_budget_ms")) lua_pushinteger(L, cl::sync_budget_ms());
    else if (!strcmp(k, "use_repack")) lua_pushboolean(L, 0);
    else lua_pushnil(L);
    return 1;
}

// 先按类型取出参数再动 C++ 对象：Lua 报错用 longjmp，不能发生在构造了带析构的对象之后
int l_newindex(lua_State * L) {
    const char * k = luaL_checkstring(L, 2);
    if (!strcmp(k, "model_path")) { const char * v = luaL_checkstring(L, 3); cl::set_model_path(v); return 0; }
    if (!strcmp(k, "log_dir")) { const char * v = luaL_checkstring(L, 3); conn().set_token_dir(v); return 0; }
    if (!strcmp(k, "student_vocab") || !strcmp(k, "use_repack")) return 0;   // 由守护进程的启动参数决定
    lua_Integer v = luaL_checkinteger(L, 3);
    if (!strcmp(k, "port")) conn().set_port((int)v);
    else if (!strcmp(k, "budget_ms")) cl::set_budget_ms(v);
    else if (!strcmp(k, "sync_budget_ms")) cl::set_sync_budget_ms(v);
    else if (!strcmp(k, "n_threads")) cl::set_n_threads(v);
    else if (!strcmp(k, "idle_unload_sec")) cl::set_idle_unload_sec(v);
    else if (!strcmp(k, "n_seq_max")) cl::set_n_seq_max(v);
    // 其余属性（旧脚本会设置 max_ctx、min_tokens、n_ctx）：接受并忽略，不下发给守护进程
    return 0;
}

int l_gc(lua_State *) { conn().close(); return 0; }

}  // namespace

extern "C" __attribute__((visibility("default"))) int luaopen_rime_llm(lua_State * L) {
    cl::jni_link_anchor();   // 把静态库里的 JNI 导出（client_jni.cpp）一起链进 librime_llm.so
    lua_newtable(L);
    static const sl::Fn fns[] = {
        {"score", l_score}, {"generate", l_generate}, {"lattice", l_lattice}, {"mixed", l_mixed}, {"score_gen", l_score_gen}, {"get_scores", l_get_scores}, {"prepare", l_prepare}, {"is_ready", l_is_ready},
        {"touch", l_touch}, {"screen_off", l_screen_off}, {"set_enabled", l_set_enabled}, {"set_lexicon", l_set_lexicon}, {"status", l_status},
        {"connected", l_connected}, {"llm_context", l_llm_context}, {"kick_context", l_noop}, {"edit_reset_context", l_noop}, {"invalidate_context", l_noop},
        {"fg_changed", l_false}, {"click_happened", l_false}, {"match_code", sl::l_match_code},
        {"now_ms", sl::l_now_ms}, {"sleep_ms", sl::l_sleep_ms}, {"fix_note", l_fix_note},
        {"lookup_take", l_lookup_take}, {"lookup_put", l_lookup_put},
    };
    sl::set_functions(L, fns, sizeof fns / sizeof fns[0]);
    sl::push_logic(L);   // 业务层（rime/lua 的薄壳脚本经 rime_llm.logic 调用）
    lua_setfield(L, -2, "logic");
    lua_pushstring(L, sl::kDefaultCodePattern);
    lua_setfield(L, -2, "default_code_pattern");
    lua_pushstring(L, "daemon-client");
    lua_setfield(L, -2, "backend");
    lua_createtable(L, 0, 3);
    lua_pushcfunction(L, l_index);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, l_newindex);
    lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, l_gc);
    lua_setfield(L, -2, "__gc");
    lua_setmetatable(L, -2);
    return 1;
}
