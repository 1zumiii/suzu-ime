// 进程内 Lua 模块 rime_llm（macOS 鼠须管、Windows 小狼毫；Linux 上用于测试）。
// 接口与旧核心兼容，见 core/README.md。推理全部交给 runtime/ 的 Engine，本文件只做参数转换。
//
// 可写属性必须走 __index / __newindex，不能预先放进模块表：__newindex 只对表里不存在的键触发，
// 预填充的键被赋值时只是覆盖表项，永远到不了这里的 setter。
#include <cstring>
#include <string>

#include "lua/logic_binding.h"
#include "lua/lua_common.h"
#include "platform/ctxlink.h"
#include "runtime/engine.h"
#include "runtime/log.h"

#if defined(_WIN32)
#define SUZU_EXPORT extern "C" __declspec(dllexport)
#else
#define SUZU_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace {

using suzu::Engine;
using suzu::ScoreStatus;
namespace sl = suzu::lua;

// 时限：第一阶段（allow_sync = false）与第二阶段（现场解码另一段上文）分开设
double g_budget_ms = 40;
double g_sync_budget_ms = 70;
int g_open_count = 0;           // 打开的模块表个数；最后一个被回收时停止工作线程并释放模型

Engine & engine() { return suzu::shared_engine(); }

// 没有设置词表时，按模型文件名找同名词表（suzu.gguf → suzu.vocab.txt）
std::string guess_vocab(const std::string & model) {
    if (model.size() < 5 || model.compare(model.size() - 5, 5, ".gguf") != 0) return "";
    std::string v = model.substr(0, model.size() - 5) + ".vocab.txt";
    FILE * f = fopen(v.c_str(), "rb");
    if (!f) return "";
    fclose(f);
    return v;
}

int l_score(lua_State * L) {
    size_t cl = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    luaL_checktype(L, 2, LUA_TTABLE);
    bool allow_sync = sl::read_allow_sync(L, 3);
    auto cands = sl::read_candidates(L, 2, 64);
    // 以下不再调用任何可能 longjmp 的 Lua 函数，直到压栈结果
    suzu::ScoreResult r = engine().score(std::string(ctx, cl), cands, allow_sync ? g_sync_budget_ms : g_budget_ms);
    if (r.status != ScoreStatus::Ok) return sl::push_skip(L, suzu::score_reason(r.status));
    sl::remember_scores(r.cands, r.scores);
    sl::push_ranking(L, r.cands, r.scores);
    return 1;
}

// generate(上文, 输入串, k = 10, allow_sync = true)：候选生成，返回 { {w, s, r}, … }, 匹配词数；失败返回 nil, 原因
int l_generate(lua_State * L) {
    size_t cl = 0, il = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    const char * in = luaL_checklstring(L, 2, &il);
    lua_Integer k = luaL_optinteger(L, 3, 10);
    bool allow_sync = sl::read_allow_sync(L, 4);
    suzu::GenResult r = engine().generate(std::string(ctx, cl), std::string(in, il), (int)k,
                                          allow_sync ? g_sync_budget_ms : g_budget_ms);
    if (r.status != ScoreStatus::Ok) return sl::push_skip(L, suzu::score_reason(r.status));
    return sl::push_generated(L, r.words, r.scores, r.ranks, r.matched);
}

// lattice(上文, 输入串, beam = 2, max_h = 7, budget_ms = g_budget_ms, max_abbrev = 0)：词图神经束搜索，返回 { {w, s}, … }；
// 失败返回 nil, 原因。max_abbrev 是含简拼的词边每条保留的词数，0 表示与 max_h 相同
int l_lattice(lua_State * L) {
    size_t cl = 0, il = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    const char * in = luaL_checklstring(L, 2, &il);
    lua_Integer beam = luaL_optinteger(L, 3, 2);
    lua_Integer max_h = luaL_optinteger(L, 4, 7);
    double budget = lua_isnumber(L, 5) ? lua_tonumber(L, 5) : (double)g_budget_ms;
    lua_Integer max_abbrev = luaL_optinteger(L, 6, 0);
    const suzu::WaitPolicy policy = lua_toboolean(L, 7) != 0 ? suzu::WaitPolicy::AsyncRefresh : suzu::WaitPolicy::Sync;
    suzu::LatticeResult r = engine().lattice_decode(std::string(ctx, cl), std::string(in, il), (int)beam, (int)max_h,
                                                    budget, (int)max_abbrev, policy);
    if (r.status != ScoreStatus::Ok) return sl::push_skip(L, suzu::score_reason(r.status));
    lua_createtable(L, (int)r.texts.size(), 0);
    for (size_t i = 0; i < r.texts.size(); i++) {
        lua_createtable(L, 0, 2);
        lua_pushlstring(L, r.texts[i].data(), r.texts[i].size());
        lua_setfield(L, -2, "w");
        lua_pushnumber(L, r.scores[i]);
        lua_setfield(L, -2, "s");
        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }
    return 1;
}

// mixed(上文, 输入串, beam = 2, max_h = 7, budget_ms = g_budget_ms, 选项表)：中英混输词图搜索。
// 选项表字段同 MixedOptions（dict_letter、unk_letter、edge、cap_pinyin、case_variant、ctx_mode、lower、lower_extra、lower_ambiguous），缺省用默认值。
// 返回 { paths = { {w, s}, … }, plain = 纯拼音最好的分数或 nil }；失败返回 nil, 原因
int l_mixed(lua_State * L) {
    size_t cl = 0, il = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    const char * in = luaL_checklstring(L, 2, &il);
    lua_Integer beam = luaL_optinteger(L, 3, 2);
    lua_Integer max_h = luaL_optinteger(L, 4, 7);
    double budget = lua_isnumber(L, 5) ? lua_tonumber(L, 5) : (double)g_budget_ms;
    suzu::MixedOptions opt;
    suzu::WaitPolicy policy = suzu::WaitPolicy::Sync;
    if (lua_istable(L, 6)) {
        auto num = [&](const char * k, float * dst) {
            lua_getfield(L, 6, k);
            if (lua_isnumber(L, -1)) *dst = (float)lua_tonumber(L, -1);
            lua_pop(L, 1);
        };
        num("dict_letter", &opt.dict_letter);
        num("unk_letter", &opt.unk_letter);
        num("edge", &opt.edge);
        num("cap_pinyin", &opt.cap_pinyin);
        num("case_variant", &opt.case_variant);
        num("lower_extra", &opt.lower_extra);
        lua_getfield(L, 6, "ctx_mode");
        if (lua_isnumber(L, -1)) opt.ctx_mode = (int)lua_tointeger(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, 6, "lower");
        opt.lower = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 6, "lower_ambiguous");
        opt.lower_ambiguous = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 6, "async_refresh");
        const bool async_ref = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        if (async_ref) policy = suzu::WaitPolicy::AsyncRefresh;
    }
    suzu::MixedResult r = engine().mixed_decode(std::string(ctx, cl), std::string(in, il), (int)beam, (int)max_h,
                                                budget, opt, policy);
    if (r.status != ScoreStatus::Ok) return sl::push_skip(L, suzu::score_reason(r.status));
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

// score_gen(上文, 候选表, 输入串, k = 10, 模式 = "both" | "gen_first")：第一阶段的打分与生成合成一次请求，
// 共用第一阶段时限 budget_ms。返回一张表，字段见 lua_common.h 的 push_score_gen
int l_score_gen(lua_State * L) {
    size_t cl = 0, il = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    luaL_checktype(L, 2, LUA_TTABLE);
    const char * in = luaL_checklstring(L, 3, &il);
    lua_Integer k = luaL_optinteger(L, 4, 10);
    const char * mode = luaL_optstring(L, 5, "both");
    auto cands = sl::read_candidates(L, 2, 64);
    // 以下不再调用任何可能 longjmp 的 Lua 函数，直到压栈结果
    suzu::ScoreGenResult r = engine().score_gen(std::string(ctx, cl), cands, std::string(in, il), (int)k,
                                                strcmp(mode, "gen_first") == 0 ? suzu::ScoreGenMode::GenFirst
                                                                              : suzu::ScoreGenMode::Both,
                                                g_budget_ms);
    sl::ScoreGenOut o;
    o.score_tried = r.score_tried;
    o.score_ok = r.score_tried && r.score.status == ScoreStatus::Ok;
    o.why = suzu::score_reason(r.score.status);
    if (o.score_ok) { o.cands = std::move(r.score.cands); o.scores = std::move(r.score.scores); }
    o.gen_tried = r.gen_tried;
    o.gen_ok = r.gen_tried && r.gen.status == ScoreStatus::Ok;
    o.gen_why = suzu::score_reason(r.gen.status);
    if (o.gen_ok) {
        o.words = std::move(r.gen.words);
        o.gen_scores = std::move(r.gen.scores);
        o.ranks = std::move(r.gen.ranks);
        o.matched = r.gen.matched;
    }
    return sl::push_score_gen(L, o);
}

// word_freq(词)：词典权重（词频先验），不在索引里或词典未就绪时返回 nil
int l_word_freq(lua_State * L) {
    size_t n = 0;
    const char * w = luaL_checklstring(L, 1, &n);
    int v = engine().word_weight(std::string(w, n));
    if (v < 0) { lua_pushnil(L); return 1; }
    lua_pushinteger(L, v);
    return 1;
}

int l_get_scores(lua_State * L) { sl::push_last_scores(L); return 1; }

int l_prepare(lua_State * L) {
    size_t cl = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    lua_pushboolean(L, engine().prepare(std::string(ctx, cl)) ? 1 : 0);
    return 1;
}

int l_is_ready(lua_State * L) { lua_pushboolean(L, engine().is_ready() ? 1 : 0); return 1; }
int l_touch(lua_State *) { engine().touch(); return 0; }

int l_status(lua_State * L) {
    std::string s = "{\"backend\":\"inproc\"," + engine().status_fields() + "}";
    lua_pushlstring(L, s.data(), s.size());
    return 1;
}

int l_llm_context(lua_State * L) {
    std::string text;
    const char * src = nullptr;
    if (suzu::ctxlink::pick(text, src)) {
        lua_pushlstring(L, text.data(), text.size());
        lua_pushstring(L, src);
        return 2;
    }
    lua_pushnil(L);
    return 1;
}
int l_kick_context(lua_State *) { suzu::ctxlink::kick(); return 0; }
int l_edit_reset_context(lua_State *) { suzu::ctxlink::edit_reset(); return 0; }
int l_invalidate_context(lua_State *) { suzu::ctxlink::invalidate(); return 0; }
int l_fg_changed(lua_State * L) { lua_pushboolean(L, suzu::ctxlink::fg_changed() ? 1 : 0); return 1; }
int l_click_happened(lua_State * L) { lua_pushboolean(L, suzu::ctxlink::click_happened() ? 1 : 0); return 1; }

int l_index(lua_State * L) {
    const char * k = luaL_checkstring(L, 2);
    suzu::EngineConfig c = engine().config();
    if (!strcmp(k, "model_path")) lua_pushstring(L, c.model_path.c_str());
    else if (!strcmp(k, "student_vocab")) lua_pushstring(L, c.vocab_path.c_str());
    else if (!strcmp(k, "student_ctx")) lua_pushinteger(L, c.context_chars);
    else if (!strcmp(k, "n_threads")) lua_pushinteger(L, c.n_threads);
    else if (!strcmp(k, "n_seq_max")) lua_pushinteger(L, c.max_candidates + 1);
    else if (!strcmp(k, "idle_unload_sec")) lua_pushinteger(L, c.idle_unload_sec);
    else if (!strcmp(k, "use_repack")) lua_pushboolean(L, c.repack ? 1 : 0);
    else if (!strcmp(k, "poll")) lua_pushinteger(L, c.poll);
    else if (!strcmp(k, "share_decode")) lua_pushboolean(L, c.share_decode ? 1 : 0);
    else if (!strcmp(k, "lexicon_dir")) lua_pushstring(L, c.lexicon_dir.c_str());
    else if (!strcmp(k, "gen_beam")) lua_pushinteger(L, c.gen_beam);
    else if (!strcmp(k, "log_dir")) lua_pushstring(L, suzu::log_dir().c_str());
    else if (!strcmp(k, "budget_ms")) lua_pushnumber(L, g_budget_ms);
    else if (!strcmp(k, "timeouts")) lua_pushinteger(L, (lua_Integer)sl::timeouts());
    else if (!strcmp(k, "sync_budget_ms")) lua_pushnumber(L, g_sync_budget_ms);
    else lua_pushnil(L);
    return 1;
}

// 属性赋值。先把参数按类型取出来，再改配置：Lua 报错用 longjmp，不能发生在构造了带析构的 C++ 对象之后。
struct PropValue { const char * s = nullptr; lua_Integer i = 0; lua_Number d = 0; bool b = false; };

void apply_property(const char * k, const PropValue & v) {
    if (!strcmp(k, "log_dir")) { suzu::log_set_dir(v.s); return; }
    if (!strcmp(k, "budget_ms")) { g_budget_ms = v.d; return; }
    if (!strcmp(k, "sync_budget_ms")) { g_sync_budget_ms = v.d; return; }
    if (!strcmp(k, "lexicon_dir")) { engine().set_lexicon_dir(v.s); return; }   // 目录没变时核对文件有没有变
    suzu::EngineConfig c = engine().config();
    if (!strcmp(k, "model_path")) {
        c.model_path = v.s;
        if (c.vocab_path.empty()) c.vocab_path = guess_vocab(c.model_path);
    }
    else if (!strcmp(k, "student_vocab")) c.vocab_path = v.s;
    else if (!strcmp(k, "student_ctx")) c.context_chars = v.i > 1 ? (int)v.i : 1;
    else if (!strcmp(k, "n_threads")) c.n_threads = v.i > 1 ? (int)v.i : 1;
    else if (!strcmp(k, "n_seq_max")) c.max_candidates = v.i > 2 ? (int)v.i - 1 : 2;   // 旧口径：候选数上限 = n_seq_max - 1
    else if (!strcmp(k, "idle_unload_sec")) c.idle_unload_sec = v.i > 0 ? (int)v.i : 0;
    else if (!strcmp(k, "use_repack")) c.repack = v.b;
    else if (!strcmp(k, "share_decode")) c.share_decode = v.b;
    else if (!strcmp(k, "poll")) c.poll = v.i < 0 ? 0 : v.i > 100 ? 100 : (int)v.i;
    else if (!strcmp(k, "gen_beam")) c.gen_beam = v.i > 0 ? (int)v.i : 0;
    else return;   // 其余属性（旧脚本会设置 max_ctx、min_tokens、n_ctx）：接受并忽略
    engine().set_config(c);
}

int l_newindex(lua_State * L) {
    const char * k = luaL_checkstring(L, 2);
    PropValue v;
    static const char * const kStr[] = {"model_path", "student_vocab", "log_dir", "lexicon_dir"};
    static const char * const kNum[] = {"budget_ms", "sync_budget_ms"};
    bool done = false;
    for (const char * n : kStr) if (!strcmp(k, n)) { v.s = luaL_checkstring(L, 3); done = true; }
    for (const char * n : kNum) if (!strcmp(k, n)) { v.d = luaL_checknumber(L, 3); done = true; }
    if (!done && (!strcmp(k, "use_repack") || !strcmp(k, "share_decode"))) { v.b = lua_toboolean(L, 3) != 0; done = true; }
    if (!done) v.i = luaL_checkinteger(L, 3);   // 其余属性都是整数
    apply_property(k, v);
    return 0;
}

int l_set_model(lua_State * L) {
    const char * model = luaL_checkstring(L, 1);
    const char * vocab = luaL_checkstring(L, 2);
    auto config = engine().config();
    config.model_path = model;
    config.vocab_path = vocab;
    engine().set_config(config);
    return 0;
}

// librime-lua 的主 Lua 状态。会话清掉后，脚本里的 Memory 等对象要等 Lua 回收才会关闭用户词库。
lua_State * g_main_state = nullptr;

// 模块表被回收（Lua 状态关闭、或 package.loaded 被清掉后的重新初始化）
int l_gc(lua_State *) {
    if (--g_open_count <= 0) {
        g_open_count = 0;
        g_main_state = nullptr;
        engine().shutdown();
    }
    return 0;
}

}  // namespace

// 同步用户数据前调用（调用方已持有 Rime 锁，Lua 不会并发运行）：回收已关闭会话留下的脚本对象，
// 让它们持有的用户词库句柄关闭，否则同步时打不开 LevelDB。
SUZU_EXPORT void suzu_lua_collect_garbage() {
    if (g_main_state) lua_gc(g_main_state, LUA_GCCOLLECT, 0);
}

SUZU_EXPORT int luaopen_rime_llm(lua_State * L) {
    g_open_count++;
    lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_MAINTHREAD);
    g_main_state = lua_tothread(L, -1);
    lua_pop(L, 1);
    lua_newtable(L);
    static const sl::Fn fns[] = {
        {"set_model", l_set_model},
        {"score", l_score}, {"generate", l_generate}, {"lattice", l_lattice}, {"mixed", l_mixed}, {"score_gen", l_score_gen}, {"get_scores", l_get_scores}, {"word_freq", l_word_freq}, {"prepare", l_prepare}, {"is_ready", l_is_ready},
        {"status", l_status}, {"touch", l_touch}, {"now_ms", sl::l_now_ms}, {"sleep_ms", sl::l_sleep_ms},
        {"match_code", sl::l_match_code}, {"llm_context", l_llm_context}, {"kick_context", l_kick_context},
        {"edit_reset_context", l_edit_reset_context}, {"invalidate_context", l_invalidate_context}, {"fg_changed", l_fg_changed},
        {"click_happened", l_click_happened},
    };
    sl::set_functions(L, fns, sizeof fns / sizeof fns[0]);
    sl::push_logic(L);   // 业务层（rime/lua 的薄壳脚本经 rime_llm.logic 调用）
    lua_setfield(L, -2, "logic");
    lua_pushstring(L, sl::kDefaultCodePattern);
    lua_setfield(L, -2, "default_code_pattern");
    lua_pushstring(L, "inproc");
    lua_setfield(L, -2, "backend");

    lua_createtable(L, 0, 3);
    lua_pushcfunction(L, l_index);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, l_newindex);
    lua_setfield(L, -2, "__newindex");
    lua_pushcfunction(L, l_gc);
    lua_setfield(L, -2, "__gc");
    lua_setmetatable(L, -2);
    // 不在这里加载模型：此时 Lua 侧还没设置 model_path；第一次 prepare / score 时按需加载
    return 1;
}
