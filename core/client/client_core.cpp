#include "client/client_core.h"

#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "ipc/frame.h"
#include "ipc/protocol.h"

namespace suzu::client {

namespace {

int g_budget_ms = 45;
int g_sync_budget_ms = 70;
std::string g_model_path;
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
uint32_t g_counter_generation = 0;   // 计数由输入法线程写入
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

// 精排用的可见文字，只由输入法线程读写
std::string g_seen;
long long g_seen_at = 0;
bool g_forget_pending = false;

// 打分与预解码走这里：有可见文字时一起带上
bool seen_rpc(const std::vector<std::string> & req, int timeout_ms, std::vector<std::string> * rep, RpcPeer * peer = nullptr) {
    if (g_seen.empty()) return conn().rpc(req, timeout_ms, rep, peer);
    const std::vector<std::string> memo = {"V", g_forget_pending ? "1" : "0", std::to_string(g_seen_at), g_seen};
    const bool ok = conn().rpc(req, timeout_ms, rep, peer, nullptr, 0, nullptr, 0, &memo);
    if (ok) g_forget_pending = false;
    return ok;
}

std::vector<std::string> head(const std::vector<std::string> & v, size_t n) {
    return v.size() <= n ? v : std::vector<std::string>(v.begin(), v.begin() + n);
}

// 打分请求（Q），含客户端计数。cands 已截到 kMaxCandidates 个
bool do_score(const std::string & ctx, const std::vector<std::string> & cands, int budget, std::string * why,
              std::vector<std::string> * ranked, std::vector<double> * scores) {
    if (cands.size() < 2) { g_cnt.score_calls++; *why = "few_candidates"; return false; }
    std::vector<std::string> req = {"Q", std::to_string(budget), ctx};
    req.insert(req.end(), cands.begin(), cands.end());
    std::vector<std::string> rep;
    long long t0 = suzu::ipc::mono_ms();
    RpcPeer peer;
    bool ok = seen_rpc(req, budget + kMarginMs, &rep, &peer);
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

// 合并请求（U，守护进程版本 4 起）。返回 false 表示守护进程不认识 U（应答 ERR op），由调用方改走 Q 与 W
bool score_gen_u(const std::string & ctx, const std::vector<std::string> & cands, const std::string & input, long long k,
                 bool gen_first, int budget, ScoreGenResult * o) {
    std::vector<std::string> req = {"U", std::to_string(budget), gen_first ? "g" : "b", std::to_string(k), ctx, input};
    req.insert(req.end(), cands.begin(), cands.end());
    std::vector<std::string> rep;
    long long t0 = suzu::ipc::mono_ms();
    RpcPeer peer;
    bool ok = seen_rpc(req, budget + kMarginMs, &rep, &peer);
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

// 宿主上文
std::mutex g_app_ctx_mu;
std::string g_app_ctx;

// 选错修正：只在内存里，一次只留一条；不登记时清空，避免领到别的词的候选
std::mutex g_fix_mu;
std::string g_fix_word;
std::vector<std::string> g_fix_cands;
bool g_fix_aichg = false;

// 光标换词的词库查询：一次只留一条；编号不符的结果（Trime 已经发了新请求）丢弃
std::mutex g_lk_mu;
std::condition_variable g_lk_cv;
long long g_lk_id = 0;
std::string g_lk_text;
long long g_lk_cursor = 0;
bool g_lk_pending = false;   // 输入法线程还没取走
bool g_lk_done = false;      // 已写回
std::vector<std::string> g_lk_res;

// 修正建议的打分走单独的连接：停顿后才打分，不与输入法线程上的打分抢同一把锁
Connection & fix_conn() {
    static Connection * c = new Connection;
    return *c;
}

// 造词工坊非阻塞异步打分：独立缓存 + 去重队列 + 单后台线程（复用独立连接，不阻塞输入法首屏）
struct FormulaAsyncState {
    std::mutex mu;
    std::condition_variable cv;
    struct CacheEntry {
        std::string key;
        std::vector<std::string> rank;
        std::unordered_map<std::string, double> scores;
    };
    struct Job {
        std::string key;
        std::string ctx;
        std::vector<std::string> cands;
        int budget;
        std::string dir;
        int port;
    };
    std::vector<CacheEntry> cache;
    std::vector<Job> queue;
    std::unordered_set<std::string> inflight;
    bool worker_started = false;
    static constexpr size_t kMaxCache = 64;
    static constexpr size_t kMaxQueue = 8;

    static std::string make_key(const std::string & ctx, const std::vector<std::string> & cands) {
        std::string k = ctx;
        k.push_back('\x1f');
        for (const auto & c : cands) {
            k += c;
            k.push_back('\x1e');
        }
        return k;
    }

    void worker_loop() {
        Connection c;
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [&] { return !queue.empty(); });
                job = std::move(queue.front());
                queue.erase(queue.begin());
            }
            std::vector<std::string> cs = head(job.cands, kMaxCandidates);
            const int budget = job.budget;
            std::vector<std::string> req = {"Q", std::to_string(budget), job.ctx};
            req.insert(req.end(), cs.begin(), cs.end());
            std::vector<std::string> rep;
            if (c.token_dir() != job.dir || c.port() != job.port) {
                c.set_token_dir(job.dir);
                c.set_port(job.port);
            }
            bool ok = c.rpc(req, budget + kMarginMs, &rep) && !rep.empty() && rep[0] == "R";
            std::vector<std::string> rank;
            std::unordered_map<std::string, double> scores;
            if (ok) {
                for (size_t i = 1; i + 1 < rep.size(); i += 2) {
                    double sc = std::strtod(rep[i + 1].c_str(), nullptr);
                    rank.push_back(rep[i]);
                    scores[rep[i]] = sc;
                }
            }
            std::lock_guard<std::mutex> lk(mu);
            inflight.erase(job.key);
            if (ok && !scores.empty()) {
                if (cache.size() >= kMaxCache) cache.erase(cache.begin());
                cache.push_back({job.key, std::move(rank), std::move(scores)});
            }
        }
    }
};

FormulaAsyncState & formula_async_state() {
    static FormulaAsyncState * s = new FormulaAsyncState;
    return *s;
}

}  // namespace

Connection & conn() {
    static Connection * c = new Connection;   // 故意不析构：宿主退出时别的线程可能还在用
    return *c;
}

// ---------------------------------------------------------------- 属性
int budget_ms() { return g_budget_ms; }
void set_budget_ms(long long v) { g_budget_ms = v > 0 ? (int)v : 1; }
int sync_budget_ms() { return g_sync_budget_ms; }
void set_sync_budget_ms(long long v) { g_sync_budget_ms = v > 0 ? (int)v : 1; }
const std::string & model_path() { return g_model_path; }
void set_model_path(const std::string & v) { g_model_path = v; }
long long n_threads() { return g_n_threads; }
void set_n_threads(long long v) { g_n_threads = v; conn().remember_config("n_threads", v, 100); }
long long idle_unload_sec() { return g_idle_unload_sec; }
void set_idle_unload_sec(long long v) { g_idle_unload_sec = v; conn().remember_config("idle_unload_sec", v, 100); }
long long n_seq_max() { return g_n_seq_max; }
void set_n_seq_max(long long v) { g_n_seq_max = v; }

// ---------------------------------------------------------------- RPC
bool score(const std::string & ctx, const std::vector<std::string> & cands, int budget, std::string * why,
           std::vector<std::string> * ranked, std::vector<double> * scores) {
    return do_score(ctx, head(cands, kMaxCandidates), budget, why, ranked, scores);
}

bool has_memo() { return conn().peer_memo(); }

void set_seen(const std::string & text, long long now_sec) {
    g_seen = text;
    g_seen_at = now_sec;
}

void forget_memo() {
    g_seen.clear();
    if (!has_memo()) return;
    std::vector<std::string> rep;
    g_forget_pending = !conn().rpc({"O"}, 50, &rep);
}

logic::AsyncScoreOutcome formula_score_async(const std::string & ctx, const std::vector<std::string> & cands,
                                             const std::string & scope, bool submit) {
    logic::AsyncScoreOutcome o;
    if (cands.size() < 2) {
        o.state = logic::AsyncScoreOutcome::State::Unavailable;
        o.why = "few_candidates";
        return o;
    }
    if (!connected()) {
        o.state = logic::AsyncScoreOutcome::State::Unavailable;
        o.why = "down";
        return o;
    }
    FormulaAsyncState & st = formula_async_state();
    const auto generation = conn().connected_generation();
    std::string key = std::to_string(generation) + "|" + model_path() + "|" + scope + "|" +
                      FormulaAsyncState::make_key(ctx, cands);
    std::lock_guard<std::mutex> lk(st.mu);
    for (const auto & e : st.cache) {
        if (e.key == key) {
            o.state = logic::AsyncScoreOutcome::State::Ready;
            o.rank = e.rank;
            o.scores = e.scores;
            return o;
        }
    }
    if (!submit && !st.inflight.count(key)) {
        o.state = logic::AsyncScoreOutcome::State::Unavailable;
        o.why = "expired";
        return o;
    }
    if (st.inflight.insert(key).second) {
        if (st.queue.size() >= FormulaAsyncState::kMaxQueue) {
            st.inflight.erase(st.queue.front().key);
            st.queue.erase(st.queue.begin());
        }
        st.queue.push_back({key, ctx, cands, std::max(sync_budget_ms(), budget_ms()), conn().token_dir(), conn().port()});
        if (!st.worker_started) {
            st.worker_started = true;
            std::thread([&st] { st.worker_loop(); }).detach();
        }
        st.cv.notify_one();
    }
    o.state = logic::AsyncScoreOutcome::State::Pending;
    o.why = "queued";
    return o;
}

bool generate(const std::string & ctx, const std::string & input, long long k, int budget, std::string * why,
              std::vector<std::string> * words, std::vector<double> * scores, std::vector<int> * ranks) {
    return do_generate(ctx, input, k, budget, why, words, scores, ranks);
}

logic::TypoOutcome typo(const std::string & ctx, const std::string & input, int beam, int beam_corr,
                        int max_h, int budget, int keep, const std::string & head) {
    logic::TypoOutcome out;
    std::vector<std::string> rep;
    budget = std::clamp(budget, 1, 1000);
    const std::vector<std::string> req = {"Y", std::to_string(budget), std::to_string(beam), std::to_string(beam_corr),
                                          std::to_string(max_h), std::to_string(keep), ctx, input};
    RpcPeer peer;
    const auto start = ipc::mono_ms();
    // 首位作为第 9 段，只发给版本 6 起的守护进程（按这次连上的版本判断）
    if (!conn().rpc(req, budget + kMarginMs, &rep, &peer, nullptr, ipc::kTypoVersion, head.empty() ? nullptr : &head,
                    ipc::kTypoHeadVersion)) {
        const int v = conn().peer_version();
        if (v && v < ipc::kTypoVersion) out.why = "unsupported";
        else out.why = peer.sent && ipc::mono_ms() - start >= budget ? "timeout" : "down";
        return out;
    }
    // 只有显式的 "-" 才表示没有精确路径。截断或损坏的分差不能绕过首选保护。
    auto number = [](const std::string & s, double & value) {
        char * end = nullptr;
        value = std::strtod(s.c_str(), &end);
        return !s.empty() && end == s.data() + s.size() && std::isfinite(value);
    };
    if (rep.size() == 1 && rep[0] == "Y") {
        out.ok = true;
    } else if ((rep.size() == 4 || rep.size() == 5) && rep[0] == "Y" && !rep[1].empty() &&
               number(rep[2], out.cost) && out.cost > 0 &&
               (rep[3] == "-" || number(rep[3], out.margin.emplace())) &&
               (rep.size() == 4 || rep[4] == "-" || number(rep[4], out.head_margin.emplace()))) {
        out.ok = true;
        out.text = rep[1];
    } else {
        out.why = rep.size() == 2 && rep[0] == "N" ? rep[1] : "protocol";
    }
    return out;
}

bool lattice(const std::string & ctx, const std::string & input, long long beam, long long max_h, int budget,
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

std::string format_number(double v) {
    char buf[40];
    snprintf(buf, sizeof buf, "%.9g", v);
    return buf;
}

bool mixed(const std::string & ctx, const std::string & input, long long beam, long long max_h, int budget,
           const MixedParams & p, std::string * why, MixedReply * out) {
    std::vector<std::string> req = {"M", std::to_string(budget), std::to_string(beam), std::to_string(max_h), ctx, input,
                                    p.dict_letter, p.unk_letter, p.edge, p.cap_pinyin, p.case_variant, p.ctx_mode,
                                    p.lower ? "1" : "0", p.lower_extra, p.lower_ambiguous ? "1" : "0"};
    std::vector<std::string> rep;
    if (!conn().rpc(req, budget + kMarginMs, &rep)) { *why = "down"; return false; }
    if (rep.size() < 2 || rep[0] != "R") {
        *why = (!rep.empty() && rep[0] == "ERR") ? "unsupported" : (rep.size() >= 2 ? rep[1] : "");
        return false;
    }
    for (size_t i = 2; i + 1 < rep.size(); i += 2) {
        out->texts.push_back(rep[i]);
        out->scores.push_back(atof(rep[i + 1].c_str()));
    }
    out->latin_scored = rep.size() % 2 == 1 && rep.back() == "S";
    if (rep[1] != "-") {
        out->has_plain = true;
        out->plain = atof(rep[1].c_str());
    }
    return true;
}

void score_gen(const std::string & ctx, const std::vector<std::string> & cands0, const std::string & input, long long k,
               bool gen_first, ScoreGenResult * out) {
    std::vector<std::string> cands = head(cands0, kMaxCandidates);
    ScoreGenResult & o = *out;
    o = ScoreGenResult();
    int v = conn().peer_version();
    if ((v == 0 || v >= 4) && score_gen_u(ctx, cands, input, k, gen_first, g_budget_ms, &o)) return;
    o = ScoreGenResult();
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
}

bool prepare(const std::string & ctx) {
    std::vector<std::string> rep;
    bool ok = seen_rpc({"P", ctx}, 50, &rep);
    return ok && !rep.empty() && rep[0] == "1";
}

bool is_ready() {
    long long now = suzu::ipc::mono_ms();
    if (now - g_ready_at >= 300) {   // 短缓存：每次按键都会问
        std::vector<std::string> rep;
        bool ok = conn().rpc({"I"}, 50, &rep);
        g_ready = ok && !rep.empty() && rep[0] == "1";
        g_ready_at = suzu::ipc::mono_ms();
    }
    return g_ready;
}

void invalidate_ready() { g_ready_at = -100000; }

void touch() {
    long long now = suzu::ipc::mono_ms();
    if (now - g_touch_at < 1500) return;   // 合并：守护进程的空闲时限是分钟级
    g_touch_at = now;
    std::vector<std::string> rep;
    RpcPeer peer;
    conn().rpc({"T"}, 40, &rep, &peer);
    select_generation(peer.generation);
    if (now - g_report_at >= 5000) { g_report_at = now; report_counters(); }
}

bool screen_off(bool off) {
    std::vector<std::string> rep;
    return conn().rpc({"Z", off ? "1" : "0"}, 100, &rep);
}

std::optional<std::string> status() {
    std::vector<std::string> rep;
    if (!conn().rpc({"G"}, 150, &rep) || rep.empty()) return std::nullopt;
    return rep[0];
}

// 手动启停：关 = 守护进程立刻卸载模型并拒绝推理；开 = 立刻开始加载。守护进程重启后自动重新同步。
bool set_enabled(bool on) {
    conn().remember_config("enabled", on ? 1 : 0, 150);
    invalidate_ready();
    return conn().connected();
}

// 切换候选生成的词典（rime 目录下的子目录名）：不同方案用各自的词库。守护进程重启后自动重新同步。
bool set_lexicon(const std::string & name) {
    conn().remember_lexicon(name, 300);
    return conn().connected();
}

bool connected() { return conn().connected(); }

// ---------------------------------------------------------------- 宿主上文
void set_app_context(const std::string & utf8) {
    std::string t = utf8;
    std::lock_guard<std::mutex> lk(g_app_ctx_mu);
    g_app_ctx.swap(t);
}

std::string app_context() {
    std::lock_guard<std::mutex> lk(g_app_ctx_mu);
    return g_app_ctx;
}

// ---------------------------------------------------------------- 选错修正
void fix_note(const std::string * word, const std::vector<std::string> & cands, bool aichg) {
    std::vector<std::string> cs = word ? head(cands, 8) : std::vector<std::string>();
    std::string w = word ? *word : std::string();
    std::lock_guard<std::mutex> lk(g_fix_mu);
    g_fix_aichg = aichg;
    g_fix_word.swap(w);
    g_fix_cands.swap(cs);
    if (g_fix_cands.empty()) g_fix_word.clear();
}

bool fix_take(const std::string & word, std::vector<std::string> * out) {
    std::lock_guard<std::mutex> lk(g_fix_mu);
    if (word.empty() || word != g_fix_word) return false;
    out->clear();
    out->push_back(g_fix_aichg ? "1" : "0");
    out->insert(out->end(), g_fix_cands.begin(), g_fix_cands.end());
    g_fix_cands.clear();
    g_fix_word.clear();
    return true;
}

std::optional<std::vector<double>> fix_score(const std::string & ctx, const std::vector<std::string> & cs, int budget) {
    Connection & c = fix_conn();
    if (c.token_dir().empty()) {
        c.set_token_dir(conn().token_dir());
        c.set_port(conn().port());
    }
    if (c.token_dir().empty()) return std::nullopt;   // 客户端还没初始化
    if (cs.size() < 2 || (int)cs.size() > kMaxCandidates) return std::nullopt;
    std::vector<std::string> req = {"Q", std::to_string(budget), ctx};
    req.insert(req.end(), cs.begin(), cs.end());
    std::vector<std::string> rep;
    if (!c.rpc(req, budget + kMarginMs, &rep) || rep.empty() || rep[0] != "R") return std::nullopt;
    std::vector<double> v(cs.size(), 0.0);
    std::vector<bool> got(cs.size(), false);
    for (size_t i = 1; i + 1 < rep.size(); i += 2) {
        for (size_t k = 0; k < cs.size(); k++) {
            if (!got[k] && cs[k] == rep[i]) { v[k] = atof(rep[i + 1].c_str()); got[k] = true; }
        }
    }
    for (bool g : got) if (!g) return std::nullopt;
    return v;
}

// ---------------------------------------------------------------- 联想
std::optional<std::vector<std::pair<std::string, double>>> predict(const std::string & ctx, int k, int budget) {
    Connection & c = fix_conn();
    if (c.token_dir().empty()) {
        c.set_token_dir(conn().token_dir());
        c.set_port(conn().port());
    }
    if (c.token_dir().empty() || k <= 0) return std::nullopt;
    std::vector<std::string> rep;
    if (!c.rpc({"F", std::to_string(budget), std::to_string(k), ctx}, budget + kMarginMs, &rep) || rep.empty() || rep[0] != "R")
        return std::nullopt;
    std::vector<std::pair<std::string, double>> out;
    for (size_t i = 1; i + 1 < rep.size(); i += 2) out.emplace_back(rep[i], atof(rep[i + 1].c_str()));
    return out;
}

// ---------------------------------------------------------------- 光标换词
long long lookup_request(const std::string & text, long long cursor) {
    std::string t = text;
    std::lock_guard<std::mutex> lk(g_lk_mu);
    g_lk_id++;
    g_lk_text.swap(t);
    g_lk_cursor = cursor;
    g_lk_pending = true;
    g_lk_done = false;
    g_lk_res.clear();
    return g_lk_id;
}

bool lookup_wait(long long id, int timeout_ms, std::vector<std::string> * res) {
    std::unique_lock<std::mutex> lk(g_lk_mu);
    bool ok = g_lk_cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return g_lk_id != id || g_lk_done; });
    if (!ok || g_lk_id != id) return false;
    *res = g_lk_res;
    return true;
}

std::optional<LookupTask> lookup_take() {
    std::lock_guard<std::mutex> lk(g_lk_mu);
    if (!g_lk_pending) return std::nullopt;
    g_lk_pending = false;
    LookupTask t;
    t.id = g_lk_id;
    t.text = g_lk_text;
    t.cur = (int)g_lk_cursor;
    return t;
}

void lookup_put(long long id, bool found, long long start, long long end, const std::vector<std::string> & words) {
    std::vector<std::string> res;
    if (found) {
        res.push_back(std::to_string(start));
        res.push_back(std::to_string(end));
        std::vector<std::string> ws = head(words, 32);
        res.insert(res.end(), ws.begin(), ws.end());
    }
    std::lock_guard<std::mutex> lk(g_lk_mu);
    if (id != g_lk_id) return;
    g_lk_res.swap(res);
    g_lk_done = true;
    g_lk_cv.notify_all();
}

#ifdef SUZU_CLIENT_NO_JNI
void jni_link_anchor() {}   // 没有 jni.h 的主机构建：没有 JNI 导出，锚点定义在这里
#endif

// ---------------------------------------------------------------- 看门狗
uint32_t timeout_streak(const std::string & token) {
    uint32_t generation = conn().generation_for(token);
    uint64_t sample = g_timeout_streak.load();
    return generation && generation == uint32_t(sample >> 32) ? uint32_t(sample) : 0;
}

}  // namespace suzu::client
