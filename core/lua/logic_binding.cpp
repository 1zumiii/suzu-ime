// 业务层的 Lua 绑定。
//
// 薄壳脚本把 librime-lua 的对象留在 Lua 里：候选、翻译器、反查库、通知都由脚本操作，
// C++ 只接收和返回普通数据（字符串、数字、表）。业务层需要的会话能力（选项、配置、上屏记录、翻译器查询……）
// 由脚本提供的 host 表（一组闭包）实现；推理后端调用 rime_llm 模块表上的函数，语义与原 Lua 完全相同。
//
// 约定：
//   - 所有回调都用 lua_pcall，出错按“没有结果”处理；绑定函数自己从不抛 Lua 错误（longjmp 会跳过 C++ 析构）。
//   - 回调用当前调用者的 lua_State（过滤器在 librime-lua 的协程里运行），由 Entry 记在线程局部变量里。
//   - 同一个 Lua 虚拟机内的输入框共用原先存于 _G 和模块中的状态。重建虚拟机时重新建立绑定。
#include "lua/logic_binding.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <lauxlib.h>
}

#include "logic/ab_question.h"
#include "logic/ai_backend.h"
#include "logic/host.h"
#include "logic/recent_words.h"
#include "logic/rerank_filter.h"
#include "logic/rerank_processor.h"
#include "logic/shared.h"

namespace suzu::lua {

namespace {

using namespace suzu::logic;

thread_local lua_State * t_L = nullptr;

// 绑定函数的入口：记下当前 lua_State，加业务层的锁；出 C++ 异常时恢复栈顶
struct Entry {
    explicit Entry(lua_State * L) : prev(t_L), top(lua_gettop(L)), lk(shared().mu) { t_L = L; }
    ~Entry() { t_L = prev; }
    lua_State * prev;
    int top;
    std::lock_guard<std::recursive_mutex> lk;
};

template <class F>
int guarded(lua_State * L, F && f) {
    Entry e(L);
    try {
        return f();
    } catch (...) {
        lua_settop(L, e.top);
        lua_pushnil(L);
        return 1;
    }
}

std::string to_str(lua_State * L, int idx) {
    size_t n = 0;
    const char * s = lua_type(L, idx) == LUA_TSTRING || lua_type(L, idx) == LUA_TNUMBER ? lua_tolstring(L, idx, &n) : nullptr;
    return s ? std::string(s, n) : std::string();
}
std::optional<std::string> opt_str(lua_State * L, int idx) {
    if (lua_type(L, idx) != LUA_TSTRING) return std::nullopt;
    return to_str(L, idx);
}
std::string field_str(lua_State * L, int t, const char * k) {
    lua_getfield(L, t, k);
    std::string s = to_str(L, -1);
    lua_pop(L, 1);
    return s;
}
double field_num(lua_State * L, int t, const char * k, double def = 0) {
    lua_getfield(L, t, k);
    double v = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : def;
    lua_pop(L, 1);
    return v;
}
void push_str(lua_State * L, const std::string & s) { lua_pushlstring(L, s.data(), s.size()); }
void set_str(lua_State * L, const char * k, const std::string & s) {
    push_str(L, s);
    lua_setfield(L, -2, k);
}
void set_num(lua_State * L, const char * k, double v) {
    lua_pushnumber(L, v);
    lua_setfield(L, -2, k);
}

// 只在 pcall 里调用的小函数：取 / 写表字段（可能触发会报错的元方法）
int do_get(lua_State * L) {
    lua_gettable(L, 1);
    return 1;
}
int do_set(lua_State * L) {
    lua_settable(L, 1);
    return 0;
}

// 调 ref 指向的表上的函数 name。push_args 压参数并返回个数；成功时结果留在栈顶，由 Call 析构时清掉
struct Call {
    lua_State * L;
    int top;
    bool ok = false;
    template <class P>
    Call(int ref, const char * name, P && push_args, int nres) : L(t_L), top(lua_gettop(t_L)) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        lua_pushcfunction(L, do_get);
        lua_pushvalue(L, -2);
        lua_pushstring(L, name);
        if (lua_pcall(L, 2, 1, 0) != LUA_OK || !lua_isfunction(L, -1)) return;
        const int n = push_args(L);
        ok = lua_pcall(L, n, nres, 0) == LUA_OK;
    }
    ~Call() { lua_settop(L, top); }
    int idx(int i) const { return top + 1 + 1 + i; }   // 第 i 个结果（0 起）：栈上先是表，再是结果
};
const auto no_args = [](lua_State *) { return 0; };

logic::Cand cand_from_table(lua_State * L, int t, int src) {
    logic::Cand c;
    c.text = field_str(L, t, "text");
    c.type = field_str(L, t, "type");
    c.comment = field_str(L, t, "comment");
    c.preedit = field_str(L, t, "preedit");
    c.start = static_cast<size_t>(field_num(L, t, "start"));
    c.end = static_cast<size_t>(field_num(L, t, "_end"));
    c.quality = field_num(L, t, "quality");
    c.src = src;
    return c;
}

// ---------------------------------------------------------------- 会话：host 表
class LuaConfig : public ConfigReader {
public:
    explicit LuaConfig(const int & ref) : ref_(ref) {}
    std::optional<bool> get_bool(const std::string & k) const override {
        Call c(ref_, "cfg", [&](lua_State * L) { lua_pushstring(L, "b"); push_str(L, k); return 2; }, 1);
        if (!c.ok || !lua_isboolean(c.L, -1)) return std::nullopt;
        return lua_toboolean(c.L, -1) != 0;
    }
    std::optional<int> get_int(const std::string & k) const override {
        Call c(ref_, "cfg", [&](lua_State * L) { lua_pushstring(L, "i"); push_str(L, k); return 2; }, 1);
        if (!c.ok || !lua_isnumber(c.L, -1)) return std::nullopt;
        return static_cast<int>(lua_tointeger(c.L, -1));
    }
    std::optional<double> get_double(const std::string & k) const override {
        Call c(ref_, "cfg", [&](lua_State * L) { lua_pushstring(L, "d"); push_str(L, k); return 2; }, 1);
        if (!c.ok || !lua_isnumber(c.L, -1)) return std::nullopt;
        return lua_tonumber(c.L, -1);
    }
    std::optional<std::string> get_string(const std::string & k) const override {
        Call c(ref_, "cfg", [&](lua_State * L) { lua_pushstring(L, "s"); push_str(L, k); return 2; }, 1);
        if (!c.ok) return std::nullopt;
        return opt_str(c.L, -1);
    }

private:
    const int & ref_;
};

class LuaHost : public SessionHost {
public:
    explicit LuaHost(int ref) : ref_(ref), cfg_(ref_) {}
    int ref() const { return ref_; }
    std::string schema_id() const override { return str0("schema_id"); }
    const ConfigReader & config() const override { return cfg_; }
    bool get_option(const std::string & n) const override {
        Call c(ref_, "get_option", [&](lua_State * L) { push_str(L, n); return 1; }, 1);
        return c.ok && lua_toboolean(c.L, -1);
    }
    void set_option(const std::string & n, bool v) override {
        Call c(ref_, "set_option", [&](lua_State * L) { push_str(L, n); lua_pushboolean(L, v); return 2; }, 0);
    }
    void set_property(const std::string & n, const std::string & v) override {
        Call c(ref_, "set_property", [&](lua_State * L) { push_str(L, n); push_str(L, v); return 2; }, 0);
    }
    std::string input() const override { return str0("input"); }
    std::vector<CommitRecord> commit_history() const override {
        std::vector<CommitRecord> out;
        Call c(ref_, "history", no_args, 1);
        if (!c.ok || !lua_istable(c.L, -1)) return out;
        const int t = lua_gettop(c.L);
        const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(c.L, t));
        for (lua_Integer i = 1; i <= n; i++) {
            lua_rawgeti(c.L, t, i);
            if (lua_istable(c.L, -1)) {
                lua_rawgeti(c.L, -1, 1);
                lua_rawgeti(c.L, -2, 2);
                out.push_back({to_str(c.L, -2), to_str(c.L, -1)});
                lua_pop(c.L, 2);
            }
            lua_pop(c.L, 1);
        }
        return out;
    }
    std::optional<std::string> commit_text() const override {
        Call c(ref_, "commit_text", no_args, 1);
        if (!c.ok) return std::nullopt;
        return opt_str(c.L, -1);
    }
    std::string user_dir() const override { return str0("user_dir"); }
    std::string shared_dir() const override { return str0("shared_dir"); }
    bool is_weasel() const override {
        Call c(ref_, "is_weasel", no_args, 1);
        return c.ok && lua_toboolean(c.L, -1);
    }
    std::optional<std::string> reverse_lookup(const std::string & dict, const std::string & ch) override {
        Call c(ref_, "reverse", [&](lua_State * L) { push_str(L, dict); push_str(L, ch); return 2; }, 1);
        if (!c.ok) return std::nullopt;
        auto v = opt_str(c.L, -1);
        if (v && v->empty()) return std::nullopt;
        return v;
    }
    std::vector<Cand> query(const std::string & input, QuerySegment seg, int max_scan, bool & ok) override {
        ok = false;
        std::vector<Cand> out;
        Call c(ref_, "query", [&](lua_State * L) {
            push_str(L, input);
            lua_pushstring(L, seg == QuerySegment::Current ? "cur" : "abc");
            lua_pushinteger(L, max_scan);
            return 3;
        }, 1);
        if (!c.ok || !lua_istable(c.L, -1)) return out;
        ok = true;
        const int t = lua_gettop(c.L);
        const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(c.L, t));
        for (lua_Integer i = 1; i <= n; i++) {
            lua_rawgeti(c.L, t, i);
            if (lua_istable(c.L, -1)) out.push_back(cand_from_table(c.L, lua_gettop(c.L), -1));
            lua_pop(c.L, 1);
        }
        return out;
    }

private:
    std::string str0(const char * fn) const {
        Call c(ref_, fn, no_args, 1);
        return c.ok ? to_str(c.L, -1) : std::string();
    }
    int ref_;
    LuaConfig cfg_;
};

// ---------------------------------------------------------------- 推理后端：rime_llm 模块表
class LuaBackend : public AiBackend {
public:
    explicit LuaBackend(int ref) : ref_(ref) {
        auto has = [&](const char * k) {
            lua_State * L = t_L;
            const int top = lua_gettop(L);
            lua_pushcfunction(L, do_get);
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref_);
            lua_pushstring(L, k);
            bool r = lua_pcall(L, 2, 1, 0) == LUA_OK && lua_isfunction(L, -1);
            lua_settop(L, top);
            return r;
        };
        gen_ = has("generate");
        sg_ = has("score_gen");
        lat_ = has("lattice");
        mix_ = has("mixed");
        wf_ = has("word_freq");
        daemon_ = has("set_lexicon");
        fixnote_ = has("fix_note");
        lookup_ = has("lookup_take") && has("lookup_put");
        hostctx_ = has("llm_context");
        set_enabled_ = has("set_enabled");
        screen_off_ = has("screen_off");
        set_model_ = has("set_model");
        get_scores_ = has("get_scores");
        for (const char * k : {"kick_context", "edit_reset_context", "invalidate_context", "fg_changed", "click_happened"}) {
            if (has(k)) fns_.push_back(k);
        }
    }
    int ref() const { return ref_; }

    bool has_generate() const override { return gen_; }
    bool has_score_gen() const override { return sg_; }
    bool has_lattice() const override { return lat_; }
    bool has_mixed() const override { return mix_; }
    bool has_word_freq() const override { return wf_; }
    bool is_daemon() const override { return daemon_; }
    bool has_fix_note() const override { return fixnote_; }
    bool has_lookup() const override { return lookup_; }
    bool has_host_context() const override { return hostctx_; }
    bool has_set_enabled() const override { return set_enabled_; }
    bool has_screen_off() const override { return screen_off_; }

    ScoreOutcome score(const std::string & ctx, const std::vector<std::string> & cands, bool allow_sync) override {
        ScoreOutcome o;
        {
            Call c(ref_, "score", [&](lua_State * L) {
                push_str(L, ctx);
                push_list(L, cands);
                lua_pushboolean(L, allow_sync);
                return 3;
            }, 2);
            if (!c.ok) { o.why = "error"; return o; }
            if (!lua_istable(c.L, -2)) { o.why = to_str(c.L, -1); return o; }
            o.ok = true;
            o.rank = read_list(c.L, c.top + 2);
        }
        o.scores = last_scores();
        return o;
    }

    GenOutcome generate(const std::string & ctx, const std::string & in, int k, bool allow_sync) override {
        GenOutcome o;
        Call c(ref_, "generate", [&](lua_State * L) {
            push_str(L, ctx);
            push_str(L, in);
            lua_pushinteger(L, k);
            lua_pushboolean(L, allow_sync);
            return 4;
        }, 2);
        if (!c.ok) { o.why = "error"; return o; }
        if (!lua_istable(c.L, -2)) { o.why = to_str(c.L, -1); return o; }
        o.ok = true;
        o.words = read_gen(c.L, c.top + 2);
        return o;
    }

    ScoreGenOutcome score_gen(const std::string & ctx, const std::vector<std::string> & cands, const std::string & in,
                              int k, bool gen_first) override {
        ScoreGenOutcome o;
        bool score_ok = false;
        {
            Call c(ref_, "score_gen", [&](lua_State * L) {
                push_str(L, ctx);
                push_list(L, cands);
                push_str(L, in);
                lua_pushinteger(L, k);
                lua_pushstring(L, gen_first ? "gen_first" : "both");
                return 5;
            }, 1);
            if (!c.ok || !lua_istable(c.L, -1)) {
                o.score.why = "error";
                o.gen_why = "error";
                return o;
            }
            lua_State * L = c.L;
            const int t = lua_gettop(L);
            lua_getfield(L, t, "ok");
            score_ok = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (score_ok) {
                lua_getfield(L, t, "rank");
                if (lua_istable(L, -1)) o.score.rank = read_list(L, lua_gettop(L));
                lua_pop(L, 1);
                o.score.ok = true;
            } else {
                o.score.why = field_str(L, t, "why");
            }
            lua_getfield(L, t, "gen_ok");
            o.gen_ok = lua_toboolean(L, -1) != 0;
            lua_pop(L, 1);
            if (o.gen_ok) {
                lua_getfield(L, t, "gen");
                if (lua_istable(L, -1)) o.gen = read_gen(L, lua_gettop(L));
                lua_pop(L, 1);
            } else {
                o.gen_why = field_str(L, t, "gen_why");
            }
        }
        if (score_ok) o.score.scores = last_scores();
        return o;
    }

    std::optional<std::vector<PathScore>> lattice(const std::string & ctx, const std::string & in, int beam, int max_h,
                                                  double budget, int max_abbrev, bool async_refresh = false) override {
        Call c(ref_, "lattice", [&](lua_State * L) {
            push_str(L, ctx);
            push_str(L, in);
            lua_pushinteger(L, beam);
            lua_pushinteger(L, max_h);
            lua_pushnumber(L, budget);
            lua_pushinteger(L, max_abbrev);
            lua_pushboolean(L, async_refresh ? 1 : 0);
            return 7;
        }, 1);
        if (!c.ok || !lua_istable(c.L, -1)) return std::nullopt;
        return read_paths(c.L, lua_gettop(c.L));
    }

    MixedOutcome mixed(const std::string & ctx, const std::string & in, int beam, int max_h, double budget,
                       const MixedOptions & m, bool async_refresh = false) override {
        MixedOutcome o;
        Call c(ref_, "mixed", [&](lua_State * L) {
            push_str(L, ctx);
            push_str(L, in);
            lua_pushinteger(L, beam);
            lua_pushinteger(L, max_h);
            lua_pushnumber(L, budget);
            lua_createtable(L, 0, 9);
            auto num = [&](const char * k, const std::optional<double> & v) { if (v) set_num(L, k, *v); };
            num("dict_letter", m.dict_letter);
            num("unk_letter", m.unk_letter);
            num("edge", m.edge);
            num("cap_pinyin", m.cap_pinyin);
            num("case_variant", m.case_variant);
            num("lower_extra", m.lower_extra);
            if (m.ctx_mode) {
                lua_pushinteger(L, *m.ctx_mode);
                lua_setfield(L, -2, "ctx_mode");
            }
            lua_pushboolean(L, m.lower);
            lua_setfield(L, -2, "lower");
            lua_pushboolean(L, m.lower_ambiguous);
            lua_setfield(L, -2, "lower_ambiguous");
            lua_pushboolean(L, async_refresh ? 1 : 0);
            lua_setfield(L, -2, "async_refresh");
            return 6;
        }, 2);
        if (!c.ok) { o.why = "error"; return o; }
        if (!lua_istable(c.L, -2)) { o.why = to_str(c.L, -1); return o; }
        lua_State * L = c.L;
        const int t = c.top + 2;
        o.ok = true;
        lua_getfield(L, t, "paths");
        if (lua_istable(L, -1)) o.paths = read_paths(L, lua_gettop(L));
        lua_pop(L, 1);
        lua_getfield(L, t, "plain");
        if (lua_isnumber(L, -1)) o.plain = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return o;
    }

    std::optional<int> word_freq(const std::string & w) override {
        Call c(ref_, "word_freq", [&](lua_State * L) { push_str(L, w); return 1; }, 1);
        if (!c.ok || !lua_isnumber(c.L, -1)) return std::nullopt;
        return static_cast<int>(lua_tointeger(c.L, -1));
    }
    bool prepare(const std::string & ctx) override {
        Call c(ref_, "prepare", [&](lua_State * L) { push_str(L, ctx); return 1; }, 1);
        return c.ok && lua_toboolean(c.L, -1);
    }
    bool is_ready() override {
        Call c(ref_, "is_ready", no_args, 1);
        return c.ok && lua_toboolean(c.L, -1);
    }
    void touch() override { Call c(ref_, "touch", no_args, 0); }
    std::string status() override {
        Call c(ref_, "status", no_args, 1);
        return c.ok && lua_type(c.L, -1) == LUA_TSTRING ? to_str(c.L, -1) : std::string("{}");
    }

    double budget_ms() const override {
        auto v = get_num("budget_ms");
        return v ? *v : 40;
    }
    void set_budget_ms(double v) override { set_prop("budget_ms", [&](lua_State * L) { lua_pushnumber(L, v); }); }
    long long timeouts() const override {
        auto v = get_num("timeouts");
        return v ? static_cast<long long>(*v) : 0;
    }
    int n_seq_max() const override {
        auto v = get_num("n_seq_max");
        return v ? static_cast<int>(*v) : 0;
    }

    // 与原 Lua 的 apply_config 逐个写属性相同
    void apply_config(const BackendConfig & bc) override {
        if (bc.model_path && bc.vocab_path && set_model_) {
            Call c(ref_, "set_model", [&](lua_State * L) { push_str(L, *bc.model_path); push_str(L, *bc.vocab_path); return 2; }, 0);
        } else if (bc.model_path) {
            set_prop("model_path", [&](lua_State * L) { push_str(L, *bc.model_path); });
        }
        if (bc.n_threads) set_prop("n_threads", [&](lua_State * L) { lua_pushinteger(L, *bc.n_threads); });
        if (bc.min_n_seq_max && n_seq_max() < *bc.min_n_seq_max) {
            set_prop("n_seq_max", [&](lua_State * L) { lua_pushinteger(L, *bc.min_n_seq_max); });
        }
        if (bc.lexicon) {
            if (daemon_) {
                Call c(ref_, "set_lexicon", [&](lua_State * L) { push_str(L, *bc.lexicon); return 1; }, 0);
            } else {
                set_prop("lexicon_dir", [&](lua_State * L) { push_str(L, *bc.lexicon); });
            }
        }
        if (bc.gen_beam) set_prop("gen_beam", [&](lua_State * L) { lua_pushinteger(L, *bc.gen_beam); });
        set_prop("idle_unload_sec", [&](lua_State * L) { lua_pushinteger(L, bc.idle_unload_sec); });
    }

    std::optional<std::string> llm_context() override {
        Call c(ref_, "llm_context", no_args, 1);
        if (!c.ok) return std::nullopt;
        return opt_str(c.L, -1);
    }
    void kick_context() override { call0("kick_context"); }
    void edit_reset_context() override { call0("edit_reset_context"); }
    void invalidate_context() override { call0("invalidate_context"); }
    bool fg_changed() override { return bool0("fg_changed"); }
    bool click_happened() override { return bool0("click_happened"); }

    void set_enabled(bool v) override {
        Call c(ref_, "set_enabled", [&](lua_State * L) { lua_pushboolean(L, v); return 1; }, 0);
    }
    void screen_off(bool v) override {
        Call c(ref_, "screen_off", [&](lua_State * L) { lua_pushboolean(L, v); return 1; }, 0);
    }
    void fix_note(const std::string * text, const std::vector<std::string> & cands, bool aichg) override {
        Call c(ref_, "fix_note", [&](lua_State * L) {
            if (!text) return 0;
            push_str(L, *text);
            push_list(L, cands);
            lua_pushboolean(L, aichg);
            return 3;
        }, 0);
    }
    std::optional<LookupTask> lookup_take() override {
        Call c(ref_, "lookup_take", no_args, 3);
        if (!c.ok || !lua_isnumber(c.L, -3)) return std::nullopt;
        LookupTask t;
        t.id = static_cast<long long>(lua_tointeger(c.L, -3));
        t.text = to_str(c.L, -2);
        t.cur = static_cast<int>(lua_tointeger(c.L, -1));
        return t;
    }
    void lookup_put(long long id, std::optional<int> s, std::optional<int> e, const std::vector<std::string> & list) override {
        Call c(ref_, "lookup_put", [&](lua_State * L) {
            lua_pushinteger(L, id);
            if (!s) return 1;
            lua_pushinteger(L, *s);
            lua_pushinteger(L, e.value_or(0));
            push_list(L, list);
            return 4;
        }, 0);
    }

private:
    static void push_list(lua_State * L, const std::vector<std::string> & v) {
        lua_createtable(L, static_cast<int>(v.size()), 0);
        for (size_t i = 0; i < v.size(); i++) {
            push_str(L, v[i]);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
    }
    static std::vector<std::string> read_list(lua_State * L, int t) {
        std::vector<std::string> out;
        const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, t));
        for (lua_Integer i = 1; i <= n; i++) {
            lua_rawgeti(L, t, i);
            if (lua_type(L, -1) == LUA_TSTRING) out.push_back(to_str(L, -1));
            lua_pop(L, 1);
        }
        return out;
    }
    static std::vector<GenWord> read_gen(lua_State * L, int t) {
        std::vector<GenWord> out;
        const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, t));
        for (lua_Integer i = 1; i <= n; i++) {
            lua_rawgeti(L, t, i);
            if (lua_istable(L, -1)) {
                const int e = lua_gettop(L);
                out.push_back({field_str(L, e, "w"), field_num(L, e, "s"), static_cast<int>(field_num(L, e, "r"))});
            }
            lua_pop(L, 1);
        }
        return out;
    }
    static std::vector<PathScore> read_paths(lua_State * L, int t) {
        std::vector<PathScore> out;
        const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, t));
        for (lua_Integer i = 1; i <= n; i++) {
            lua_rawgeti(L, t, i);
            if (lua_istable(L, -1)) {
                const int e = lua_gettop(L);
                out.push_back({field_str(L, e, "w"), field_num(L, e, "s")});
            }
            lua_pop(L, 1);
        }
        return out;
    }
    std::unordered_map<std::string, double> last_scores() {
        std::unordered_map<std::string, double> m;
        if (!get_scores_) return m;
        Call c(ref_, "get_scores", no_args, 1);
        if (!c.ok || !lua_istable(c.L, -1)) return m;
        lua_State * L = c.L;
        const int t = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, t) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING && lua_isnumber(L, -1)) m[to_str(L, -2)] = lua_tonumber(L, -1);
            lua_pop(L, 1);
        }
        return m;
    }
    std::optional<double> get_num(const char * k) const {
        lua_State * L = t_L;
        const int top = lua_gettop(L);
        lua_pushcfunction(L, do_get);
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref_);
        lua_pushstring(L, k);
        std::optional<double> r;
        if (lua_pcall(L, 2, 1, 0) == LUA_OK) {
            if (lua_isnumber(L, -1)) r = lua_tonumber(L, -1);   // 守护进程客户端的数字属性可能是字符串，lua_isnumber 一并接受
        }
        lua_settop(L, top);
        return r;
    }
    template <class P>
    void set_prop(const char * k, P && push_value) {
        lua_State * L = t_L;
        const int top = lua_gettop(L);
        lua_pushcfunction(L, do_set);
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref_);
        lua_pushstring(L, k);
        push_value(L);
        lua_pcall(L, 3, 0, 0);
        lua_settop(L, top);
    }
    void call0(const char * k) {
        if (std::find(fns_.begin(), fns_.end(), std::string(k)) == fns_.end()) return;
        Call c(ref_, k, no_args, 0);
    }
    bool bool0(const char * k) {
        if (std::find(fns_.begin(), fns_.end(), std::string(k)) == fns_.end()) return false;
        Call c(ref_, k, no_args, 1);
        return c.ok && lua_toboolean(c.L, -1);
    }
    int ref_;
    bool gen_ = false, sg_ = false, lat_ = false, mix_ = false, wf_ = false, daemon_ = false, fixnote_ = false;
    bool lookup_ = false, hostctx_ = false, set_enabled_ = false, screen_off_ = false, set_model_ = false;
    bool get_scores_ = false;
    std::vector<std::string> fns_;
};

struct Binding {
    SessionState state;
    std::optional<LuaBackend> backend;

    AiBackend * ai() { return backend ? &*backend : nullptr; }
};

const char kBindingKey = 0;

Binding * binding(lua_State * L) {
    lua_rawgetp(L, LUA_REGISTRYINDEX, &kBindingKey);
    auto * value = static_cast<Binding *>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return value;
}

int binding_gc(lua_State * L) {
    static_cast<Binding *>(lua_touserdata(L, 1))->~Binding();
    return 0;
}

// ---------------------------------------------------------------- 暴露给 Lua 的对象
int new_ref(lua_State * L, int idx) {
    lua_pushvalue(L, idx);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

struct Proc {
    std::unique_ptr<LuaHost> host;
    std::unique_ptr<RerankProcessor> p;
    std::unique_ptr<AppContext> a;
};
struct Filt {
    std::unique_ptr<LuaHost> host;
};
struct Tail {
    std::shared_ptr<RerankFilter> f;
};
struct Recent {
    std::unique_ptr<LuaHost> host;
    std::string ns;
    uint64_t overrides_ver = 0;
    RecentWords rw;
};
struct Ab {
    std::unique_ptr<LuaHost> host;
    std::unique_ptr<AbQuestion> q;
};

template <class T>
const char * mt_name();
template <> const char * mt_name<Proc>() { return "suzu.logic.proc"; }
template <> const char * mt_name<Filt>() { return "suzu.logic.filter"; }
template <> const char * mt_name<Tail>() { return "suzu.logic.tail"; }
template <> const char * mt_name<Recent>() { return "suzu.logic.recent"; }
template <> const char * mt_name<Ab>() { return "suzu.logic.ab"; }

template <class T>
T * self(lua_State * L) {
    return static_cast<T *>(luaL_testudata(L, 1, mt_name<T>()));
}

template <class T>
void release_host(lua_State * L, T * o) {
    if constexpr (!std::is_same_v<T, Tail>) {
        if (o->host) luaL_unref(L, LUA_REGISTRYINDEX, o->host->ref());
    }
}

template <class T>
int gc(lua_State * L) {
    if (T * o = self<T>(L)) {
        Entry e(L);
        try {
            release_host(L, o);
            o->~T();
        } catch (...) {}
    }
    return 0;
}

template <class T>
T * make(lua_State * L, const luaL_Reg * methods) {
    void * mem = lua_newuserdatauv(L, sizeof(T), 0);
    T * o = new (mem) T();
    if (luaL_newmetatable(L, mt_name<T>())) {
        lua_newtable(L);
        luaL_setfuncs(L, methods, 0);
        lua_setfield(L, -2, "__index");
        lua_pushcfunction(L, gc<T>);
        lua_setfield(L, -2, "__gc");
    }
    lua_setmetatable(L, -2);
    return o;
}

int result_code(KeyResult r) { return r == KeyResult::Rejected ? 0 : r == KeyResult::Accepted ? 1 : 2; }

KeyInfo key_args(lua_State * L) {
    KeyInfo k;
    k.repr = to_str(L, 2);
    k.release = lua_toboolean(L, 3) != 0;
    k.ctrl = lua_toboolean(L, 4) != 0;
    k.alt = lua_toboolean(L, 5) != 0;
    k.keycode = static_cast<int>(lua_tointeger(L, 6));
    return k;
}

SelectQuery select_arg(lua_State * L, int t) {
    SelectQuery q;
    q.input = field_str(L, t, "input");
    q.selected_index = static_cast<int>(field_num(L, t, "sel"));
    lua_getfield(L, t, "text");
    const bool has_cand = lua_type(L, -1) == LUA_TSTRING;
    lua_pop(L, 1);
    if (has_cand) q.cand = cand_from_table(L, t, -1);
    lua_getfield(L, t, "last_text");
    const bool has_last = lua_type(L, -1) == LUA_TSTRING;
    lua_pop(L, 1);
    if (has_last) q.last_commit = CommitRecord{field_str(L, t, "last_text"), field_str(L, t, "last_type")};
    return q;
}

// --- 处理器（ai_rerank_processor）
int proc_init(lua_State * L) {
    return guarded(L, [&] { if (auto * o = self<Proc>(L); o && o->p) o->p->init(); return 0; });
}
int proc_fini(lua_State * L) {
    return guarded(L, [&] { if (auto * o = self<Proc>(L); o && o->p) o->p->fini(); return 0; });
}
int proc_key(lua_State * L) {
    return guarded(L, [&] {
        auto * o = self<Proc>(L);
        int r = 2;
        if (o && o->p) r = result_code(o->p->process_key(key_args(L)));
        else if (o && o->a) r = result_code(o->a->process_key(key_args(L)));
        lua_pushinteger(L, r);
        return 1;
    });
}
int proc_option(lua_State * L) {
    return guarded(L, [&] {
        auto * o = self<Proc>(L);
        const std::string n = to_str(L, 2);
        if (o && o->p) o->p->on_option(n);
        if (o && o->a) o->a->on_option(n);
        return 0;
    });
}
int proc_select(lua_State * L) {
    return guarded(L, [&] {
        auto * o = self<Proc>(L);
        if (o && o->p && lua_istable(L, 2)) o->p->on_select(select_arg(L, 2));
        return 0;
    });
}
int proc_commit(lua_State * L) {
    return guarded(L, [&] {
        auto * o = self<Proc>(L);
        if (o && o->p) o->p->on_commit();
        if (o && o->a) o->a->on_commit();
        return 0;
    });
}
const luaL_Reg kProcMethods[] = {{"init", proc_init}, {"fini", proc_fini}, {"key", proc_key}, {"option", proc_option},
                                 {"select", proc_select}, {"commit", proc_commit}, {nullptr, nullptr}};

// logic.processor(host)：原 ai_rerank_processor；需先 set_backend
int l_processor(lua_State * L) {
    if (!lua_istable(L, 1)) return 0;
    return guarded(L, [&] {
        auto * o = make<Proc>(L, kProcMethods);
        o->host = std::make_unique<LuaHost>(new_ref(L, 1));
        auto & b = *binding(L);
        o->p = std::make_unique<RerankProcessor>(*o->host, b.state, b.ai());
        return 1;
    });
}
// logic.app_ctx(host)：原 ai_rerank_app_ctx
int l_app_ctx(lua_State * L) {
    if (!lua_istable(L, 1)) return 0;
    return guarded(L, [&] {
        auto * o = make<Proc>(L, kProcMethods);
        o->host = std::make_unique<LuaHost>(new_ref(L, 1));
        auto & b = *binding(L);
        o->a = std::make_unique<AppContext>(*o->host, b.state, b.ai());
        o->a->init();
        return 1;
    });
}

// --- 过滤器（ai_rerank_filter）
int tail_keep(lua_State * L) {
    return guarded(L, [&] {
        auto * o = self<Tail>(L);
        bool keep = true;
        if (o && o->f) {
            Cand c;
            c.text = to_str(L, 2);
            c.type = to_str(L, 3);
            c.start = static_cast<size_t>(lua_tointeger(L, 4));
            c.end = static_cast<size_t>(lua_tointeger(L, 5));
            c.comment = to_str(L, 6);
            keep = o->f->keep_tail(c);
        }
        lua_pushboolean(L, keep);
        return 1;
    });
}
const luaL_Reg kTailMethods[] = {{"keep", tail_keep}, {nullptr, nullptr}};

// filter:run(pull)：pull() 返回下一个候选的 text, type, comment, preedit, start, _end, quality，没有了返回 nil。
// 返回输出表与 tail 对象。输出表的元素：整数 = 第几个原候选；{i =, comment =} = 换注释的原候选；
// 其余为新候选 {text, type, start, _end, comment, preedit, quality}
int filter_run(lua_State * L) {
    auto * o = self<Filt>(L);
    if (!o || !lua_isfunction(L, 2)) return 0;
    return guarded(L, [&] {
        auto & b = *binding(L);
        auto f = std::make_shared<RerankFilter>(*o->host, b.state, b.ai());
        int k = 0;
        auto head = f->begin([&]() -> std::optional<Cand> {
            const int top = lua_gettop(L);
            lua_pushvalue(L, 2);
            if (lua_pcall(L, 0, 7, 0) != LUA_OK || lua_type(L, top + 1) != LUA_TSTRING) {
                lua_settop(L, top);
                return std::nullopt;
            }
            Cand c;
            c.text = to_str(L, top + 1);
            c.type = to_str(L, top + 2);
            c.comment = to_str(L, top + 3);
            c.preedit = to_str(L, top + 4);
            c.start = static_cast<size_t>(lua_tointeger(L, top + 5));
            c.end = static_cast<size_t>(lua_tointeger(L, top + 6));
            c.quality = lua_tonumber(L, top + 7);
            c.src = k++;
            lua_settop(L, top);
            return c;
        });
        lua_createtable(L, static_cast<int>(head.size()), 0);
        for (size_t i = 0; i < head.size(); i++) {
            const Cand & c = head[i];
            if (c.src >= 0 && c.src < k && !c.shadow) {
                lua_pushinteger(L, c.src + 1);
            } else if (c.src >= 0 && c.src < k) {
                lua_createtable(L, 0, 2);
                lua_pushinteger(L, c.src + 1);
                lua_setfield(L, -2, "i");
                set_str(L, "comment", c.comment);
            } else {
                lua_createtable(L, 0, 7);
                set_str(L, "text", c.text);
                set_str(L, "type", c.type);
                set_str(L, "comment", c.comment);
                set_str(L, "preedit", c.preedit);
                set_num(L, "start", static_cast<double>(c.start));
                set_num(L, "_end", static_cast<double>(c.end));
                set_num(L, "quality", c.quality);
            }
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        auto * t = make<Tail>(L, kTailMethods);
        t->f = std::move(f);
        return 2;
    });
}
const luaL_Reg kFilterMethods[] = {{"run", filter_run}, {nullptr, nullptr}};

int l_filter(lua_State * L) {
    if (!lua_istable(L, 1)) return 0;
    return guarded(L, [&] {
        auto * o = make<Filt>(L, kFilterMethods);
        o->host = std::make_unique<LuaHost>(new_ref(L, 1));
        return 1;
    });
}

// --- 最近使用优先（recent_boost_filter）
RecentConfig read_recent_config(const ConfigReader & sc, const std::string & ns) {
    RecentConfig cfg;
    cfg.window_sec = static_cast<int64_t>(sc.get_int(ns + "/window_hours").value_or(72)) * 3600;
    cfg.idx = sc.get_int(ns + "/idx").value_or(2);
    cfg.max_boost = sc.get_int(ns + "/max_boost").value_or(2);
    cfg.scan = sc.get_int(ns + "/scan").value_or(40);
    cfg.min_count = sc.get_int(ns + "/min_count").value_or(1);
    cfg.max_records = sc.get_int(ns + "/max_records").value_or(3000);
    cfg.unified = sc.get_string("llm_rerank/ranker").value_or("") == "unified";
    cfg.pairs = sc.get_bool(ns + "/pairs").value_or(true);
    cfg.min_pair = sc.get_double(ns + "/min_pair").value_or(1.5);
    return cfg;
}

void refresh_recent_config(Recent & o) {
    Shared & sh = shared();
    const uint64_t ver = sh.overrides.refresh(o.host->user_dir());
    if (ver == o.overrides_ver) return;
    OverlayConfigReader overlay(o.host->config(), sh.overrides.snapshot());
    o.rw.update_config(read_recent_config(overlay, o.ns));
    o.overrides_ver = ver;
}

int recent_scan(lua_State * L) {
    return guarded(L, [&] {
        auto * o = self<Recent>(L);
        if (o) refresh_recent_config(*o);
        lua_pushinteger(L, o ? o->rw.config().scan : 40);
        return 1;
    });
}
// recent:commit(text, type, pairs_off, recent_off)
int recent_commit(lua_State * L) {
    return guarded(L, [&] {
        if (auto * o = self<Recent>(L)) {
            o->rw.on_commit({to_str(L, 2), to_str(L, 3)}, lua_toboolean(L, 4) != 0, lua_toboolean(L, 5) != 0);
        }
        return 0;
    });
}
// recent:filter(input, { {text, type}, … }, recent_off, pairs_off, corr_off)：返回输出顺序（1 起）；输入不是普通拼音时返回 nil
int recent_filter(lua_State * L) {
    auto * o = self<Recent>(L);
    if (!o || !lua_istable(L, 3)) return 0;
    return guarded(L, [&] {
        std::vector<Cand> buf;
        const lua_Integer n = static_cast<lua_Integer>(lua_rawlen(L, 3));
        for (lua_Integer i = 1; i <= n; i++) {
            lua_rawgeti(L, 3, i);
            Cand c;
            if (lua_istable(L, -1)) {
                lua_rawgeti(L, -1, 1);
                lua_rawgeti(L, -2, 2);
                c.text = to_str(L, -2);
                c.type = to_str(L, -1);
                lua_pop(L, 2);
            }
            lua_pop(L, 1);
            buf.push_back(c);
        }
        PersonalSwitches sw;
        sw.recent_off = lua_toboolean(L, 4) != 0;
        sw.pairs_off = lua_toboolean(L, 5) != 0;
        sw.corr_off = lua_toboolean(L, 6) != 0;
        refresh_recent_config(*o);
        RankHints hints;
        std::vector<int> order;
        if (!o->rw.filter(to_str(L, 2), buf, sw, hints, order)) return 0;
        hints.valid = true;
        binding(L)->state.rank_hints = std::move(hints);
        lua_createtable(L, static_cast<int>(order.size()), 0);
        for (size_t i = 0; i < order.size(); i++) {
            lua_pushinteger(L, order[i] + 1);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        return 1;
    });
}
const luaL_Reg kRecentMethods[] = {{"scan", recent_scan}, {"commit", recent_commit}, {"filter", recent_filter}, {nullptr, nullptr}};

// logic.recent(host, 配置节点名)
int l_recent(lua_State * L) {
    if (!lua_istable(L, 1)) return 0;
    return guarded(L, [&] {
        const std::string ns = to_str(L, 2);
        auto * o = make<Recent>(L, kRecentMethods);
        o->host = std::make_unique<LuaHost>(new_ref(L, 1));
        o->ns = ns;
        Shared & sh = shared();
        const std::string ud = o->host->user_dir();
        o->overrides_ver = sh.overrides.refresh(ud);
        OverlayConfigReader overlay(o->host->config(), sh.overrides.snapshot());
        const RecentConfig cfg = read_recent_config(overlay, ns);
        const std::string sep = o->host->is_weasel() ? "\\" : "/";
        PersonalPairs * pp = nullptr;
        if (cfg.pairs) {
            sh.pairs.init(ud + sep + "recent_pairs.tsv");
            pp = &sh.pairs;
        }
        o->rw.init(ud + sep + "recent_words.tsv", cfg, pp);
        return 1;
    });
}

// --- 正反问句（ab_question_translator）
// ab:translate(input, start, _end)：返回 { {text, quality}, … }
int ab_translate(lua_State * L) {
    auto * o = self<Ab>(L);
    if (!o) return 0;
    return guarded(L, [&] {
        auto out = o->q->translate(to_str(L, 2), static_cast<size_t>(lua_tointeger(L, 3)),
                                   static_cast<size_t>(lua_tointeger(L, 4)));
        lua_createtable(L, static_cast<int>(out.size()), 0);
        for (size_t i = 0; i < out.size(); i++) {
            lua_createtable(L, 2, 0);
            push_str(L, out[i].text);
            lua_rawseti(L, -2, 1);
            lua_pushnumber(L, out[i].quality);
            lua_rawseti(L, -2, 2);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        return 1;
    });
}
const luaL_Reg kAbMethods[] = {{"translate", ab_translate}, {nullptr, nullptr}};

int l_ab(lua_State * L) {
    if (!lua_istable(L, 1)) return 0;
    return guarded(L, [&] {
        auto * o = make<Ab>(L, kAbMethods);
        o->host = std::make_unique<LuaHost>(new_ref(L, 1));
        o->q = std::make_unique<AbQuestion>(*o->host);
        o->q->init();
        return 1;
    });
}

// logic.set_backend(rime_llm 模块表)：同一张表重复设置不重建
int l_set_backend(lua_State * L) {
    if (!lua_istable(L, 1)) return 0;
    return guarded(L, [&] {
        auto & backend = binding(L)->backend;
        if (backend) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, backend->ref());
            const bool same = lua_rawequal(L, -1, 1);
            lua_pop(L, 1);
            if (same) return 0;
        }
        const int old_ref = backend ? backend->ref() : LUA_NOREF;
        const int ref = new_ref(L, 1);
        try {
            // 已创建的组件持有后端地址，换模块表时在原处更新对象。
            backend = LuaBackend(ref);
        } catch (...) {
            luaL_unref(L, LUA_REGISTRYINDEX, ref);
            throw;
        }
        luaL_unref(L, LUA_REGISTRYINDEX, old_ref);
        RerankProcessor::reset_globals();
        shared().filter_cache.reset();
        return 0;
    });
}

}  // namespace

void push_logic(lua_State * L) {
    if (!binding(L)) {
        new (lua_newuserdatauv(L, sizeof(Binding), 0)) Binding();
        lua_newtable(L);
        lua_pushcfunction(L, binding_gc);
        lua_setfield(L, -2, "__gc");
        lua_setmetatable(L, -2);
        lua_rawsetp(L, LUA_REGISTRYINDEX, &kBindingKey);
    }
    static const luaL_Reg fns[] = {{"set_backend", l_set_backend}, {"processor", l_processor}, {"app_ctx", l_app_ctx},
                                   {"filter", l_filter},           {"recent", l_recent},       {"ab", l_ab},
                                   {nullptr, nullptr}};
    lua_newtable(L);
    luaL_setfuncs(L, fns, 0);
    lua_pushinteger(L, 1);
    lua_setfield(L, -2, "version");
}

}  // namespace suzu::lua
