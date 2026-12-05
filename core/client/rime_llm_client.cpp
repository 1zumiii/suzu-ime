// librime_llm.so — Trime 进程里的轻量客户端，对 Lua 暴露与进程内模块同名的接口，推理由守护进程 rimellmd 完成。
// 随 APK 打包，由 package.loadlib("librime_llm.so", "luaopen_rime_llm") 加载。
//
// 时间上限（输入法线程上每个调用最多等多久）：
//   score        第一阶段 budget_ms + 20 ms（默认 65 ms），第二阶段 sync_budget_ms + 20 ms（默认 90 ms）。
//                守护进程自己在 budget_ms 内应答，多出的 20 ms 只在守护进程整个卡住时才会用满。
//   prepare      50 ms；is_ready 50 ms 且结果缓存 300 ms；touch 40 ms 且 1.5 秒最多一次；其余配置类 100~150 ms。
//   连不上       立即返回（指数退避 0.5 s → 10 s 后才再试），候选保持原顺序。
#include <jni.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "client/connection.h"
#include "ipc/frame.h"
#include "ipc/protocol.h"
#include "lua/logic_binding.h"
#include "lua/lua_common.h"

namespace {

namespace sl = suzu::lua;
using suzu::client::Connection;
using suzu::client::RpcPeer;

constexpr int kMarginMs = 20;
constexpr int kMaxCandidates = 11;

Connection & conn() {
    static Connection * c = new Connection;   // 故意不析构：宿主退出时别的线程可能还在用
    return *c;
}

int g_budget_ms = 45;
int g_sync_budget_ms = 70;
std::string g_model_path;   // 只记录：模型由守护进程的启动参数决定
long long g_n_threads = 2, g_idle_unload_sec = 0, g_n_seq_max = 17;

long long g_ready_at = -100000;
bool g_ready = false;
long long g_touch_at = -100000;
long long g_report_at = 0;

// 客户端看到的计数（顺序与 ipc::kClientCounterNames 一致），定期上报给守护进程并入状态文件
struct ClientCounters {
    long long score_calls = 0, score_ok = 0, skipped = 0, timeouts = 0, down = 0, wait_max_ms = 0, over50 = 0, over100 = 0;
} g_cnt;

// 连续几次打分请求等到了时限还没有应答（守护进程整个卡住，而不是没在跑）。任何一次收到应答就清零。
// 应用自己的推理服务没有监督进程，由 Kotlin 侧的看门狗读它（nativeTimeoutStreak），超过阈值就杀掉推理进程
uint32_t g_counter_generation = 0;   // 计数由 Lua 线程写入
std::atomic<uint64_t> g_timeout_streak{0};   // 高 32 位为宿主代号，低 32 位为连续超时数

void select_generation(uint32_t generation) {
    if (generation == g_counter_generation) return;
    g_cnt = {};
    g_counter_generation = generation;
    g_timeout_streak.store(uint64_t(generation) << 32);
}

void score_reply(bool ok, bool timed_out) {
    if (ok) g_timeout_streak.store(uint64_t(g_counter_generation) << 32);
    else if (timed_out) g_timeout_streak.fetch_add(1);
}

void record_wait(long long ms) {
    if (ms > g_cnt.wait_max_ms) g_cnt.wait_max_ms = ms;
    if (ms > 50) g_cnt.over50++;
    if (ms > 100) g_cnt.over100++;
}

void report_counters() {
    std::vector<std::string> req = {"K"};
    const long long v[] = {g_cnt.score_calls, g_cnt.score_ok, g_cnt.skipped, g_cnt.timeouts, g_cnt.down,
                           g_cnt.wait_max_ms, g_cnt.over50, g_cnt.over100};
    for (long long x : v) req.push_back(std::to_string(x));
    req.push_back(std::to_string(getpid()));
    std::vector<std::string> rep;
    RpcPeer peer;
    conn().rpc(req, 40, &rep, &peer, &g_counter_generation);
    select_generation(peer.generation);
}

// 打分请求（Q），含客户端计数。失败时 why 为原因（空串表示守护进程没给原因）
bool do_score(const std::string & ctx, const std::vector<std::string> & cands, int budget, std::string * why,
              std::vector<std::string> * ranked, std::vector<double> * scores) {
    if (cands.size() < 2) { g_cnt.score_calls++; *why = "few_candidates"; return false; }
    std::vector<std::string> req = {"Q", std::to_string(budget), ctx};
    req.insert(req.end(), cands.begin(), cands.end());
    std::vector<std::string> rep;
    long long t0 = suzu::ipc::mono_ms();
    RpcPeer peer;
    bool ok = conn().rpc(req, budget + kMarginMs, &rep, &peer);
    long long waited = suzu::ipc::mono_ms() - t0;
    select_generation(peer.generation);
    score_reply(ok, peer.sent && !ok && waited >= budget);
    g_cnt.score_calls++;
    record_wait(waited);
    if (!ok) {
        bool timed_out = waited >= budget;
        if (timed_out) g_cnt.timeouts++; else g_cnt.down++;
        *why = timed_out ? "timeout" : "down";
        return false;
    }
    if (rep.empty() || rep[0] != "R") {
        *why = rep.size() >= 2 ? rep[1] : "";
        if (*why != "no_context" && *why != "few_candidates") g_cnt.skipped++;
        return false;
    }
    g_cnt.score_ok++;
    for (size_t i = 1; i + 1 < rep.size(); i += 2) {
        ranked->push_back(rep[i]);
        scores->push_back(atof(rep[i + 1].c_str()));
    }
    return true;
}

// 生成请求（W，守护进程版本 3 起）
bool do_generate(const std::string & ctx, const std::string & input, long long k, int budget, std::string * why,
                 std::vector<std::string> * words, std::vector<double> * scores, std::vector<int> * ranks) {
    std::vector<std::string> rep;
    bool ok = conn().rpc({"W", std::to_string(budget), std::to_string(k), ctx, input}, budget + kMarginMs, &rep);
    if (!ok) { *why = "down"; return false; }
    if (rep.empty() || rep[0] != "R") {
        // 旧版守护进程不认识 W：应答 ERR op
        *why = (!rep.empty() && rep[0] == "ERR") ? "unsupported" : (rep.size() >= 2 ? rep[1] : "");
        return false;
    }
    for (size_t i = 1; i + 2 < rep.size(); i += 3) {
        words->push_back(rep[i]);
        scores->push_back(atof(rep[i + 1].c_str()));
        ranks->push_back(atoi(rep[i + 2].c_str()));
    }
    return true;
}

// 词图神经束搜索请求（L）
bool do_lattice(const std::string & ctx, const std::string & input, long long beam, long long max_h, int budget,
                long long max_abbrev, std::string * why, std::vector<std::string> * texts, std::vector<double> * scores) {
    std::vector<std::string> rep;
    std::vector<std::string> req = {"L", std::to_string(budget), std::to_string(beam), std::to_string(max_h), ctx, input};
    if (max_abbrev > 0) req.push_back(std::to_string(max_abbrev));   // 旧守护进程忽略多出来的一段
    bool ok = conn().rpc(req, budget + kMarginMs, &rep);
    if (!ok) { *why = "down"; return false; }
    if (rep.empty() || rep[0] != "R") {
        *why = (!rep.empty() && rep[0] == "ERR") ? "unsupported" : (rep.size() >= 2 ? rep[1] : "");
        return false;
    }
    for (size_t i = 1; i + 1 < rep.size(); i += 2) {
        texts->push_back(rep[i]);
        scores->push_back(atof(rep[i + 1].c_str()));
    }
    return true;
}

int l_score(lua_State * L) {
    size_t cl = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    luaL_checktype(L, 2, LUA_TTABLE);
    bool allow_sync = sl::read_allow_sync(L, 3);
    std::vector<std::string> cands = sl::read_candidates(L, 2, kMaxCandidates);
    std::string why;
    std::vector<std::string> ranked;
    std::vector<double> scores;
    if (!do_score(std::string(ctx, cl), cands, allow_sync ? g_sync_budget_ms : g_budget_ms, &why, &ranked, &scores))
        return sl::push_skip(L, why.c_str());
    sl::remember_scores(ranked, scores);
    sl::push_ranking(L, ranked, scores);   // 应答已按分数降序，这里稳定排序不改变顺序
    return 1;
}

// generate(上文, 输入串, k = 10, allow_sync = true)：候选生成（守护进程版本 3 起）。与进程内模块同一接口
int l_generate(lua_State * L) {
    size_t cl = 0, il = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    const char * in = luaL_checklstring(L, 2, &il);
    lua_Integer k = luaL_optinteger(L, 3, 10);
    bool allow_sync = sl::read_allow_sync(L, 4);
    std::string why;
    std::vector<std::string> words;
    std::vector<double> scores;
    std::vector<int> ranks;
    if (!do_generate(std::string(ctx, cl), std::string(in, il), k, allow_sync ? g_sync_budget_ms : g_budget_ms, &why,
                     &words, &scores, &ranks))
        return sl::push_skip(L, why.c_str());
    return sl::push_generated(L, words, scores, ranks, (int)words.size());
}

// lattice(上文, 输入串, beam = 1, max_h = 7, budget_ms = g_budget_ms, max_abbrev = 0)：词图神经束搜索，与进程内模块同一接口
int l_lattice(lua_State * L) {
    size_t cl = 0, il = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    const char * in = luaL_checklstring(L, 2, &il);
    lua_Integer beam = luaL_optinteger(L, 3, 1);
    lua_Integer max_h = luaL_optinteger(L, 4, 7);
    int budget = lua_isnumber(L, 5) ? (int)lua_tointeger(L, 5) : g_budget_ms;
    lua_Integer max_abbrev = luaL_optinteger(L, 6, 0);
    std::string why;
    std::vector<std::string> texts;
    std::vector<double> scores;
    if (!do_lattice(std::string(ctx, cl), std::string(in, il), beam, max_h, budget, max_abbrev, &why, &texts, &scores))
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

// mixed(上文, 输入串, beam = 1, max_h = 7, budget_ms = g_budget_ms, 选项表)：中英混输（M），与进程内模块同一接口。
// 旧守护进程不认识 M，应答 ERR，返回 nil, "unsupported"
int l_mixed(lua_State * L) {
    size_t cl = 0, il = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    const char * in = luaL_checklstring(L, 2, &il);
    lua_Integer beam = luaL_optinteger(L, 3, 1);
    lua_Integer max_h = luaL_optinteger(L, 4, 7);
    int budget = lua_isnumber(L, 5) ? (int)lua_tointeger(L, 5) : g_budget_ms;
    std::vector<std::string> req = {"M", std::to_string(budget), std::to_string(beam), std::to_string(max_h),
                                    std::string(ctx, cl), std::string(in, il)};
    static const char * const keys[] = {"dict_letter", "unk_letter", "edge", "cap_pinyin", "case_variant", "ctx_mode"};
    for (const char * k : keys) {
        std::string v;
        if (lua_istable(L, 6)) {
            lua_getfield(L, 6, k);
            if (lua_isnumber(L, -1)) {
                char buf[40];
                snprintf(buf, sizeof buf, "%.9g", (double)lua_tonumber(L, -1));
                v = buf;
            }
            lua_pop(L, 1);
        }
        req.push_back(v);
    }
    bool lower = false, ambiguous = false;
    std::string lower_extra;
    if (lua_istable(L, 6)) {
        lua_getfield(L, 6, "lower");
        lower = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 6, "lower_ambiguous");
        ambiguous = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_getfield(L, 6, "lower_extra");
        if (lua_isnumber(L, -1)) {
            char buf[40];
            snprintf(buf, sizeof buf, "%.9g", (double)lua_tonumber(L, -1));
            lower_extra = buf;
        }
        lua_pop(L, 1);
    }
    req.push_back(lower ? "1" : "0");
    req.push_back(lower_extra);
    req.push_back(ambiguous ? "1" : "0");
    std::vector<std::string> rep;
    if (!conn().rpc(req, budget + kMarginMs, &rep)) return sl::push_skip(L, "down");
    if (rep.size() < 2 || rep[0] != "R") {
        return sl::push_skip(L, (!rep.empty() && rep[0] == "ERR") ? "unsupported" : (rep.size() >= 2 ? rep[1].c_str() : ""));
    }
    lua_createtable(L, 0, 2);
    lua_createtable(L, (int)(rep.size() / 2), 0);
    int n = 0;
    for (size_t i = 2; i + 1 < rep.size(); i += 2) {
        lua_createtable(L, 0, 2);
        lua_pushlstring(L, rep[i].data(), rep[i].size());
        lua_setfield(L, -2, "w");
        lua_pushnumber(L, atof(rep[i + 1].c_str()));
        lua_setfield(L, -2, "s");
        lua_rawseti(L, -2, ++n);
    }
    lua_setfield(L, -2, "paths");
    if (rep[1] != "-") {
        lua_pushnumber(L, atof(rep[1].c_str()));
        lua_setfield(L, -2, "plain");
    }
    return 1;
}

// 合并请求（U，守护进程版本 4 起）。返回 false 表示守护进程不认识 U（应答 ERR op），由调用方改走 Q 与 W
bool score_gen_u(const std::string & ctx, const std::vector<std::string> & cands, const std::string & input, long long k,
                 bool gen_first, int budget, sl::ScoreGenOut * o) {
    std::vector<std::string> req = {"U", std::to_string(budget), gen_first ? "g" : "b", std::to_string(k), ctx, input};
    req.insert(req.end(), cands.begin(), cands.end());
    std::vector<std::string> rep;
    long long t0 = suzu::ipc::mono_ms();
    RpcPeer peer;
    bool ok = conn().rpc(req, budget + kMarginMs, &rep, &peer);
    long long waited = suzu::ipc::mono_ms() - t0;
    select_generation(peer.generation);
    score_reply(ok, peer.sent && !ok && waited >= budget);
    if (ok && !rep.empty() && rep[0] == "ERR") return false;
    record_wait(waited);
    o->score_tried = o->gen_tried = true;
    if (!ok || rep.size() < 5 || rep[0] != "U") {
        bool timed_out = !ok && waited >= budget;
        g_cnt.score_calls++;
        if (timed_out) g_cnt.timeouts++; else g_cnt.down++;
        o->why = o->gen_why = timed_out ? "timeout" : "down";
        return true;
    }
    const std::string & ss = rep[1];
    const std::string & gs = rep[2];
    o->score_tried = ss != "not_tried";
    o->gen_tried = gs != "not_tried";
    if (o->score_tried) {
        g_cnt.score_calls++;
        if (ss == "ok") g_cnt.score_ok++;
        else if (ss != "no_context" && ss != "few_candidates") g_cnt.skipped++;
    }
    o->score_ok = ss == "ok";
    o->why = ss;
    o->gen_ok = gs == "ok";
    o->gen_why = gs;
    o->matched = atoi(rep[3].c_str());
    size_t n = (size_t)std::max(0, atoi(rep[4].c_str()));
    size_t i = 5;
    for (size_t j = 0; j < n && i + 1 < rep.size(); j++, i += 2) {
        o->cands.push_back(rep[i]);
        o->scores.push_back(atof(rep[i + 1].c_str()));
    }
    if (o->gen_ok)
        for (; i + 2 < rep.size(); i += 3) {
            o->words.push_back(rep[i]);
            o->gen_scores.push_back(atof(rep[i + 1].c_str()));
            o->ranks.push_back(atoi(rep[i + 2].c_str()));
        }
    if (o->score_ok && o->cands.empty()) { o->score_ok = false; o->why = "error"; }
    return true;
}

// score_gen(上文, 候选表, 输入串, k = 10, 模式 = "both" | "gen_first")：与进程内模块同一接口，共用第一阶段时限。
// 守护进程版本 4 起发一个 U 请求；旧守护进程改发 Q 与 W（行为与分别调用 score、generate 相同）
int l_score_gen(lua_State * L) {
    size_t cl = 0, il = 0;
    const char * cp = luaL_checklstring(L, 1, &cl);
    luaL_checktype(L, 2, LUA_TTABLE);
    const char * ip = luaL_checklstring(L, 3, &il);
    lua_Integer k = luaL_optinteger(L, 4, 10);
    bool gen_first = strcmp(luaL_optstring(L, 5, "both"), "gen_first") == 0;
    std::vector<std::string> cands = sl::read_candidates(L, 2, kMaxCandidates);
    std::string ctx(cp, cl), input(ip, il);
    sl::ScoreGenOut o;
    int v = conn().peer_version();
    if ((v == 0 || v >= 4) && score_gen_u(ctx, cands, input, k, gen_first, g_budget_ms, &o)) return sl::push_score_gen(L, o);
    o = sl::ScoreGenOut();
    auto run_score = [&] {
        o.score_tried = true;
        o.score_ok = do_score(ctx, cands, g_budget_ms, &o.why, &o.cands, &o.scores);
    };
    auto run_gen = [&] {
        o.gen_tried = true;
        o.gen_ok = do_generate(ctx, input, k, g_budget_ms, &o.gen_why, &o.words, &o.gen_scores, &o.ranks);
        o.matched = (int)o.words.size();
    };
    if (gen_first) {
        run_gen();
        if (o.gen_ok) run_score();
    } else {
        run_score();
        if (o.score_ok) run_gen();
    }
    return sl::push_score_gen(L, o);
}

int l_get_scores(lua_State * L) { sl::push_last_scores(L); return 1; }

int l_prepare(lua_State * L) {
    size_t cl = 0;
    const char * ctx = luaL_checklstring(L, 1, &cl);
    std::vector<std::string> rep;
    bool ok = conn().rpc({"P", std::string(ctx, cl)}, 50, &rep);
    lua_pushboolean(L, ok && !rep.empty() && rep[0] == "1");
    return 1;
}

int l_is_ready(lua_State * L) {
    long long now = suzu::ipc::mono_ms();
    if (now - g_ready_at >= 300) {   // 短缓存：每次按键都会问
        std::vector<std::string> rep;
        bool ok = conn().rpc({"I"}, 50, &rep);
        g_ready = ok && !rep.empty() && rep[0] == "1";
        g_ready_at = suzu::ipc::mono_ms();
    }
    lua_pushboolean(L, g_ready);
    return 1;
}

int l_touch(lua_State *) {
    long long now = suzu::ipc::mono_ms();
    if (now - g_touch_at < 1500) return 0;   // 合并：守护进程的空闲时限是分钟级
    g_touch_at = now;
    std::vector<std::string> rep;
    RpcPeer peer;
    conn().rpc({"T"}, 40, &rep, &peer);
    select_generation(peer.generation);
    if (now - g_report_at >= 5000) { g_report_at = now; report_counters(); }
    return 0;
}

int l_screen_off(lua_State * L) {
    bool off = lua_toboolean(L, 1) != 0;
    std::vector<std::string> rep;
    lua_pushboolean(L, conn().rpc({"Z", off ? "1" : "0"}, 100, &rep));
    return 1;
}

int l_status(lua_State * L) {
    std::vector<std::string> rep;
    if (!conn().rpc({"G"}, 150, &rep) || rep.empty()) { lua_pushnil(L); return 1; }
    lua_pushlstring(L, rep[0].data(), rep[0].size());
    return 1;
}

// 手动启停：关 = 守护进程立刻卸载模型并拒绝推理；开 = 立刻开始加载。守护进程重启后自动重新同步。
int l_set_enabled(lua_State * L) {
    long long v = lua_toboolean(L, 1) ? 1 : 0;
    conn().remember_config("enabled", v, 150);
    g_ready_at = -100000;   // is_ready 缓存失效
    lua_pushboolean(L, conn().connected());
    return 1;
}

// 切换候选生成的词典（rime 目录下的子目录名）：不同方案用各自的词库。守护进程重启后自动重新同步。
int l_set_lexicon(lua_State * L) {
    conn().remember_lexicon(luaL_checkstring(L, 1), 300);
    lua_pushboolean(L, conn().connected());
    return 1;
}

int l_connected(lua_State * L) { lua_pushboolean(L, conn().connected()); return 1; }

// 以下与进程内模块保持接口一致（Android 上没有对应能力）
int l_nil(lua_State * L) { lua_pushnil(L); return 1; }

// 光标上文：改版 Trime 读输入框里光标前的文字（getTextBeforeCursor），经下面的 JNI 入口写进来，Lua 用 llm_context 读。
// 只在内存里，不写文件。Trime 在密码框、无痕模式里写空串；空串时返回 nil，Lua 退回上屏历史。
std::mutex g_app_ctx_mu;
std::string g_app_ctx;

int l_llm_context(lua_State * L) {
    std::string t;
    {
        std::lock_guard<std::mutex> lk(g_app_ctx_mu);
        t = g_app_ctx;
    }
    if (t.empty()) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L, t.data(), t.size());
    lua_pushstring(L, "app");
    return 2;
}

// 选错修正建议（改版 Trime 的 SuzuFix）：Lua 在选词时登记“所选词与同页候选”，Trime 上屏时按所选词领取。
// 只在内存里，一次只留一条；不登记时 Lua 清空，避免领到别的词的候选。
std::mutex g_fix_mu;
std::string g_fix_word;
std::vector<std::string> g_fix_cands;
bool g_fix_aichg = false;

// fix_note(所选词, 候选表, 是否选了 AI 改过的首位)：登记；fix_note() 或参数不是表：清空
int l_fix_note(lua_State * L) {
    std::vector<std::string> cands;
    size_t wl = 0;
    const char * w = lua_isstring(L, 1) ? lua_tolstring(L, 1, &wl) : nullptr;
    if (w && lua_istable(L, 2)) cands = sl::read_candidates(L, 2, 8);
    std::string word = w ? std::string(w, wl) : std::string();
    bool aichg = lua_toboolean(L, 3) != 0;
    std::lock_guard<std::mutex> lk(g_fix_mu);
    g_fix_aichg = aichg;
    g_fix_word.swap(word);
    g_fix_cands.swap(cands);
    if (g_fix_cands.empty()) g_fix_word.clear();
    return 0;
}

// 光标换词的词库查询（改版 Trime 的 SuzuFix → Lua）：光标点到没有选词记录的文字上时，Trime 放入光标附近的文字和
// 光标位置，再用运行时开关 suzu_fix_lookup 通知 Lua；Lua 在输入法线程上找出光标处的词和它的同音词，写回这里。
// 只在内存里，一次只留一条；编号不符的结果（Trime 已经发了新请求）丢弃。
std::mutex g_lk_mu;
std::condition_variable g_lk_cv;
long long g_lk_id = 0;
std::string g_lk_text;
long long g_lk_cursor = 0;
bool g_lk_pending = false;   // Lua 还没取走
bool g_lk_done = false;      // Lua 已写回
std::vector<std::string> g_lk_res;

// lookup_take()：有待处理的请求时返回 编号、文字、光标位置（字数，从 0 起），否则返回 nil
int l_lookup_take(lua_State * L) {
    std::lock_guard<std::mutex> lk(g_lk_mu);
    if (!g_lk_pending) {
        lua_pushnil(L);
        return 1;
    }
    g_lk_pending = false;
    lua_pushinteger(L, g_lk_id);
    lua_pushlstring(L, g_lk_text.data(), g_lk_text.size());
    lua_pushinteger(L, g_lk_cursor);
    return 3;
}

// lookup_put(编号, 起点, 终点, 词表)：起点、终点为字数（从 0 起，不含终点），词表第一个是原词，其后是同音词，
// 其他长度的候选带前缀 \x01起点:终点:（混排用）；
// 只传编号表示没找到
int l_lookup_put(lua_State * L) {
    long long id = (long long)luaL_checkinteger(L, 1);
    std::vector<std::string> res;
    if (lua_isinteger(L, 2) && lua_isinteger(L, 3) && lua_istable(L, 4)) {
        res.push_back(std::to_string((long long)lua_tointeger(L, 2)));
        res.push_back(std::to_string((long long)lua_tointeger(L, 3)));
        std::vector<std::string> ws = sl::read_candidates(L, 4, 32);
        res.insert(res.end(), ws.begin(), ws.end());
    }
    std::lock_guard<std::mutex> lk(g_lk_mu);
    if (id != g_lk_id) return 0;
    g_lk_res.swap(res);
    g_lk_done = true;
    g_lk_cv.notify_all();
    return 0;
}

int l_noop(lua_State *) { return 0; }
int l_false(lua_State * L) { lua_pushboolean(L, 0); return 1; }

int l_index(lua_State * L) {
    const char * k = luaL_checkstring(L, 2);
    if (!strcmp(k, "model_path")) lua_pushstring(L, g_model_path.c_str());
    else if (!strcmp(k, "n_threads")) lua_pushinteger(L, g_n_threads);
    else if (!strcmp(k, "n_seq_max")) lua_pushinteger(L, g_n_seq_max);
    else if (!strcmp(k, "idle_unload_sec")) lua_pushinteger(L, g_idle_unload_sec);
    else if (!strcmp(k, "log_dir")) lua_pushstring(L, conn().token_dir().c_str());
    else if (!strcmp(k, "port")) lua_pushinteger(L, conn().port());
    else if (!strcmp(k, "budget_ms")) lua_pushinteger(L, g_budget_ms);
    else if (!strcmp(k, "timeouts")) lua_pushinteger(L, (lua_Integer)sl::timeouts());
    else if (!strcmp(k, "sync_budget_ms")) lua_pushinteger(L, g_sync_budget_ms);
    else if (!strcmp(k, "use_repack")) lua_pushboolean(L, 0);
    else lua_pushnil(L);
    return 1;
}

// 先按类型取出参数再动 C++ 对象：Lua 报错用 longjmp，不能发生在构造了带析构的对象之后
int l_newindex(lua_State * L) {
    const char * k = luaL_checkstring(L, 2);
    if (!strcmp(k, "model_path")) { const char * v = luaL_checkstring(L, 3); g_model_path = v; return 0; }
    if (!strcmp(k, "log_dir")) { const char * v = luaL_checkstring(L, 3); conn().set_token_dir(v); return 0; }
    if (!strcmp(k, "student_vocab") || !strcmp(k, "use_repack")) return 0;   // 由守护进程的启动参数决定
    lua_Integer v = luaL_checkinteger(L, 3);
    if (!strcmp(k, "port")) conn().set_port((int)v);
    else if (!strcmp(k, "budget_ms")) g_budget_ms = v > 0 ? (int)v : 1;
    else if (!strcmp(k, "sync_budget_ms")) g_sync_budget_ms = v > 0 ? (int)v : 1;
    else if (!strcmp(k, "n_threads")) { g_n_threads = v; conn().remember_config("n_threads", v, 100); }
    else if (!strcmp(k, "idle_unload_sec")) { g_idle_unload_sec = v; conn().remember_config("idle_unload_sec", v, 100); }
    else if (!strcmp(k, "n_seq_max")) g_n_seq_max = v;
    // 其余属性（旧脚本会设置 max_ctx、min_tokens、n_ctx）：接受并忽略，不下发给守护进程
    return 0;
}

int l_gc(lua_State *) { conn().close(); return 0; }

}  // namespace

extern "C" __attribute__((visibility("default"))) int luaopen_rime_llm(lua_State * L) {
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

// 应用自己的推理服务的看门狗（com.osfans.trime.suzu.ai.AppAiConnection）：连续超时的次数
extern "C" JNIEXPORT jint JNICALL Java_com_osfans_trime_suzu_ai_AppAiConnection_nativeTimeoutStreak(JNIEnv * env, jclass, jstring token) {
    const char * value = env->GetStringUTFChars(token, nullptr);
    if (!value) return 0;
    uint32_t generation = conn().generation_for(value);
    env->ReleaseStringUTFChars(token, value);
    uint64_t sample = g_timeout_streak.load();
    return generation && generation == uint32_t(sample >> 32) ? jint(uint32_t(sample)) : 0;
}

// Trime 的 com.osfans.trime.suzu.SuzuAppContext.nativeSet(ByteArray)：参数是 UTF-8 字节
extern "C" JNIEXPORT void JNICALL Java_com_osfans_trime_suzu_SuzuAppContext_nativeSet(JNIEnv * env, jclass, jbyteArray utf8) {
    std::string t;
    if (utf8) {
        jsize n = env->GetArrayLength(utf8);
        t.resize((size_t)n);
        if (n > 0) env->GetByteArrayRegion(utf8, 0, n, reinterpret_cast<jbyte *>(&t[0]));
    }
    std::lock_guard<std::mutex> lk(g_app_ctx_mu);
    g_app_ctx.swap(t);
}

namespace {

std::string bytes_of(JNIEnv * env, jbyteArray a) {
    std::string t;
    if (!a) return t;
    jsize n = env->GetArrayLength(a);
    t.resize((size_t)n);
    if (n > 0) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte *>(&t[0]));
    return t;
}

jbyteArray to_bytes(JNIEnv * env, const std::string & s) {
    jbyteArray a = env->NewByteArray((jsize)s.size());
    if (a && !s.empty()) env->SetByteArrayRegion(a, 0, (jsize)s.size(), reinterpret_cast<const jbyte *>(s.data()));
    return a;
}

// 修正建议的打分走单独的连接：停顿后才打分，不与输入法线程上 Lua 的打分抢同一把锁
Connection & fix_conn() {
    static Connection * c = new Connection;
    return *c;
}

}  // namespace

// SuzuFix.nativeTake(所选词 UTF-8)：登记的词与之相同时返回 [类别, 候选…]（UTF-8 字节数组的数组；类别 "1" 为选了
// AI 改过的首位，"0" 为其他）并清空，否则返回 null
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_osfans_trime_suzu_SuzuFix_nativeTake(JNIEnv * env, jclass, jbyteArray word) {
    std::string w = bytes_of(env, word);
    std::vector<std::string> cands;
    {
        std::lock_guard<std::mutex> lk(g_fix_mu);
        if (w.empty() || w != g_fix_word) return nullptr;
        cands.push_back(g_fix_aichg ? "1" : "0");
        cands.insert(cands.end(), g_fix_cands.begin(), g_fix_cands.end());
        g_fix_cands.clear();
        g_fix_word.clear();
    }
    jclass bc = env->FindClass("[B");
    jobjectArray out = env->NewObjectArray((jsize)cands.size(), bc, nullptr);
    for (size_t i = 0; i < cands.size(); i++) {
        jbyteArray b = to_bytes(env, cands[i]);
        env->SetObjectArrayElement(out, (jsize)i, b);
        env->DeleteLocalRef(b);
    }
    return out;
}

// SuzuFix.nativeScore(上文, 候选[], 时限毫秒)：各候选在上文之后的分数（各字对数概率之和），与输入同序；
// 不打分（上文不足、守护进程不在、超时、AI 关）时返回 null
extern "C" JNIEXPORT jdoubleArray JNICALL Java_com_osfans_trime_suzu_SuzuFix_nativeScore(JNIEnv * env, jclass, jbyteArray ctx,
                                                                                            jobjectArray cands, jint budget) {
    Connection & c = fix_conn();
    if (c.token_dir().empty()) {
        c.set_token_dir(conn().token_dir());
        c.set_port(conn().port());
    }
    if (c.token_dir().empty()) return nullptr;   // Lua 还没初始化客户端
    std::vector<std::string> req = {"Q", std::to_string(budget), bytes_of(env, ctx)};
    jsize n = cands ? env->GetArrayLength(cands) : 0;
    std::vector<std::string> cs;
    for (jsize i = 0; i < n; i++) {
        auto b = (jbyteArray)env->GetObjectArrayElement(cands, i);
        cs.push_back(bytes_of(env, b));
        env->DeleteLocalRef(b);
    }
    if (cs.size() < 2 || (int)cs.size() > kMaxCandidates) return nullptr;
    req.insert(req.end(), cs.begin(), cs.end());
    std::vector<std::string> rep;
    if (!c.rpc(req, budget + kMarginMs, &rep) || rep.empty() || rep[0] != "R") return nullptr;
    std::vector<double> v(cs.size(), 0.0);
    std::vector<bool> got(cs.size(), false);
    for (size_t i = 1; i + 1 < rep.size(); i += 2) {
        for (size_t k = 0; k < cs.size(); k++) {
            if (!got[k] && cs[k] == rep[i]) { v[k] = atof(rep[i + 1].c_str()); got[k] = true; }
        }
    }
    for (bool g : got) if (!g) return nullptr;
    jdoubleArray out = env->NewDoubleArray((jsize)v.size());
    if (out) env->SetDoubleArrayRegion(out, 0, (jsize)v.size(), v.data());
    return out;
}

// SuzuFix.nativeLookupPut(文字 UTF-8, 光标位置)：放入一条词库查询，返回编号（之前没取走的请求作废）
extern "C" JNIEXPORT jlong JNICALL Java_com_osfans_trime_suzu_SuzuFix_nativeLookupPut(JNIEnv * env, jclass, jbyteArray text,
                                                                                          jint cursor) {
    std::string t = bytes_of(env, text);
    std::lock_guard<std::mutex> lk(g_lk_mu);
    g_lk_id++;
    g_lk_text.swap(t);
    g_lk_cursor = cursor;
    g_lk_pending = true;
    g_lk_done = false;
    g_lk_res.clear();
    return (jlong)g_lk_id;
}

// SuzuFix.nativeLookupWait(编号, 时限毫秒)：等 Lua 写回。返回 [起点, 终点, 原词, 同音词…]（UTF-8 字节数组的数组），
// 没找到时返回空数组，超时或编号已过时返回 null
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_osfans_trime_suzu_SuzuFix_nativeLookupWait(JNIEnv * env, jclass, jlong id,
                                                                                                  jint timeoutMs) {
    std::vector<std::string> res;
    {
        std::unique_lock<std::mutex> lk(g_lk_mu);
        bool ok = g_lk_cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return g_lk_id != id || g_lk_done; });
        if (!ok || g_lk_id != id) return nullptr;
        res = g_lk_res;
    }
    jclass bc = env->FindClass("[B");
    jobjectArray out = env->NewObjectArray((jsize)res.size(), bc, nullptr);
    for (size_t i = 0; i < res.size(); i++) {
        jbyteArray b = to_bytes(env, res[i]);
        env->SetObjectArrayElement(out, (jsize)i, b);
        env->DeleteLocalRef(b);
    }
    return out;
}
