#include "daemon/server.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "daemon/status.h"
#include "ipc/frame.h"
#include "ipc/protocol.h"
#include "runtime/engine.h"
#include "runtime/log.h"

namespace suzu::daemon {

namespace {

constexpr int kMaxClients = 8;              // 客户端通常只有 1 个
constexpr int kConnIdleMs = 120000;         // 空闲 120 秒没有请求就断开，客户端按需重连
constexpr int kPreAuthIdleMs = 3000;        // 认证之前只等 3 秒：没有令牌的连接不能长时间占着连接名额（心跳一问一答就走，不受影响）
constexpr int kMaxBudgetMs = 1000;

std::atomic<bool> g_stop{false};
std::atomic<bool> g_orphan{false};
void on_term(int) { g_stop.store(true); }

struct Worker {
    const Options & opt;
    Engine & engine;
    DaemonState st;
    std::string token;
    int idle_normal = 0;

    Worker(const Options & o, Engine & e) : opt(o), engine(e) {}

    int effective_idle() const {
        return (st.screen_off.load() && opt.screen_off_sec > 0) ? opt.screen_off_sec : idle_normal;
    }
    void apply_idle() {
        EngineConfig c = engine.config();
        c.idle_unload_sec = effective_idle();
        engine.set_config(c);
    }
    bool token_ok(const std::string & t) const {
        if (t.size() != token.size()) return false;
        unsigned char d = 0;
        for (size_t i = 0; i < t.size(); i++) d |= (unsigned char)(t[i] ^ token[i]);
        return d == 0;
    }

    std::vector<std::string> score(const std::string & ctx, std::vector<std::string> cands, int budget) {
        long long t0 = ipc::mono_ms();
        ScoreResult r = engine.score(ctx, cands, budget);
        st.last_score_ms.store((int)(ipc::mono_ms() - t0));
        if (r.status != ScoreStatus::Ok) return {"N", score_reason(r.status)};
        std::vector<int> order(r.cands.size());
        for (size_t i = 0; i < order.size(); i++) order[i] = (int)i;
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return r.scores[a] > r.scores[b]; });
        std::vector<std::string> out = {"R"};
        for (int i : order) {
            char buf[40];
            snprintf(buf, sizeof buf, "%.9g", r.scores[i]);
            out.push_back(r.cands[i]);
            out.push_back(buf);
        }
        return out;
    }

    std::vector<std::string> score_gen(const std::string & ctx, const std::string & input, int k, bool gen_first,
                                       std::vector<std::string> cands, int budget) {
        long long t0 = ipc::mono_ms();
        ScoreGenResult r = engine.score_gen(ctx, cands, input, k, gen_first ? ScoreGenMode::GenFirst : ScoreGenMode::Both,
                                            budget);
        st.last_score_ms.store((int)(ipc::mono_ms() - t0));
        auto status = [](bool tried, ScoreStatus s) -> std::string {
            if (!tried) return "not_tried";
            return s == ScoreStatus::Ok ? "ok" : score_reason(s);
        };
        bool sok = r.score_tried && r.score.status == ScoreStatus::Ok;
        bool gok = r.gen_tried && r.gen.status == ScoreStatus::Ok;
        std::vector<std::string> out = {"U", status(r.score_tried, r.score.status), status(r.gen_tried, r.gen.status),
                                        std::to_string(gok ? r.gen.matched : 0)};
        char buf[40];
        if (sok) {
            std::vector<int> order(r.score.cands.size());
            for (size_t i = 0; i < order.size(); i++) order[i] = (int)i;
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return r.score.scores[a] > r.score.scores[b]; });
            out.push_back(std::to_string(order.size()));
            for (int i : order) {
                snprintf(buf, sizeof buf, "%.9g", r.score.scores[i]);
                out.push_back(r.score.cands[i]);
                out.push_back(buf);
            }
        } else {
            out.push_back("0");
        }
        if (gok) {
            for (size_t i = 0; i < r.gen.words.size(); i++) {
                snprintf(buf, sizeof buf, "%.9g", r.gen.scores[i]);
                out.push_back(r.gen.words[i]);
                out.push_back(buf);
                out.push_back(std::to_string(r.gen.ranks[i]));
            }
        }
        return out;
    }

    std::vector<std::string> generate(const std::string & ctx, const std::string & input, int k, int budget) {
        GenResult r = engine.generate(ctx, input, k, budget);
        if (r.status != ScoreStatus::Ok) return {"N", score_reason(r.status)};
        std::vector<std::string> out = {"R"};
        for (size_t i = 0; i < r.words.size(); i++) {
            char buf[40];
            snprintf(buf, sizeof buf, "%.9g", r.scores[i]);
            out.push_back(r.words[i]);
            out.push_back(buf);
            out.push_back(std::to_string(r.ranks[i]));
        }
        return out;
    }

    std::vector<std::string> predict(const std::string & ctx, int k, int budget) {
        GenResult r = engine.predict(ctx, k, budget);
        if (r.status != ScoreStatus::Ok) return {"N", score_reason(r.status)};
        std::vector<std::string> out = {"R"};
        for (size_t i = 0; i < r.words.size(); i++) {
            char buf[40];
            snprintf(buf, sizeof buf, "%.9g", r.scores[i]);
            out.push_back(r.words[i]);
            out.push_back(buf);
        }
        return out;
    }

    std::vector<std::string> lattice(const std::string & ctx, const std::string & input, int beam, int max_h,
                                     int budget, int max_abbrev) {
        LatticeResult r = engine.lattice_decode(ctx, input, beam, max_h, budget, max_abbrev);
        if (r.status != ScoreStatus::Ok) return {"N", score_reason(r.status)};
        std::vector<std::string> out = {"R"};
        for (size_t i = 0; i < r.texts.size(); i++) {
            char buf[40];
            snprintf(buf, sizeof buf, "%.9g", r.scores[i]);
            out.push_back(r.texts[i]);
            out.push_back(buf);
        }
        return out;
    }

    // 中英混输（M）：应答 R、纯拼音最好的分数（没有时为 -）、再接 {整句, 分数}…
    std::vector<std::string> mixed(const std::string & ctx, const std::string & input, int beam, int max_h, int budget,
                                   const MixedOptions & mo) {
        MixedResult r = engine.mixed_decode(ctx, input, beam, max_h, budget, mo);
        if (r.status != ScoreStatus::Ok) return {"N", score_reason(r.status)};
        char buf[40];
        std::vector<std::string> out = {"R"};
        if (r.has_plain) { snprintf(buf, sizeof buf, "%.9g", r.plain); out.push_back(buf); }
        else out.push_back("-");
        for (size_t i = 0; i < r.texts.size(); i++) {
            snprintf(buf, sizeof buf, "%.9g", r.scores[i]);
            out.push_back(r.texts[i]);
            out.push_back(buf);
        }
        if (r.latin_scored) out.push_back("S");   // 末尾单独一段：英文按替身打过分。旧客户端两段两段地读，会略过它
        return out;
    }

    void configure(const std::string & key, long long v) {
        EngineConfig c = engine.config();
        if (key == "enabled") {
            engine.set_enabled(v != 0);
            st.fast_status_until_ms.store(ipc::mono_ms() + 15000);
            log_event("AI %s (manual)", v ? "enabled" : "disabled");
            std::string ep = enabled_path(opt);   // 记住最后一次手动选择，守护进程重启后恢复
            if (!ep.empty()) write_file_atomic(ep, v ? "1" : "0", 0664);
            return;
        }
        if (key == "idle_unload_sec" && v >= 0 && v <= 86400) { idle_normal = (int)v; apply_idle(); return; }
        if (key == "n_threads" && v >= 1 && v <= 8) { c.n_threads = (int)v; engine.set_config(c); return; }
        if (key == "gen_beam" && v >= 0 && v <= 64) { c.gen_beam = (int)v; engine.set_config(c); return; }
        // 其余的键（旧客户端还会下发 max_ctx、min_tokens）：应答 OK，不做任何事
    }

    // 候选生成的词典：rime 目录下的子目录名（如 cn_dicts、cn_dicts_frost），只接受单层的安全名字
    bool set_lexicon(const std::string & name) {
        if (opt.rime_dir.empty() || opt.gen_beam <= 0 || name.empty() || name.size() > 64) return false;
        for (char ch : name)
            if (!(isalnum((unsigned char)ch) || ch == '_' || ch == '-')) return false;
        std::string dir = opt.rime_dir + "/" + name;
        if (access((dir + "/base.dict.yaml").c_str(), R_OK) != 0) { log_event("WARN: lexicon dir has no base.dict.yaml: %s", name.c_str()); return false; }
        engine.set_lexicon_dir(dir);
        log_event("lexicon dir: %s", name.c_str());
        return true;
    }

    void handle(int fd) {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        bool authed = false;
        std::vector<std::string> f;
        struct SeenGuard {   // 可见文字只管包着的那一个请求
            Engine * engine = nullptr;
            ~SeenGuard() { if (engine) engine->set_seen("", 0); }
        };
        while (!g_stop.load() && ipc::recv_frame(fd, f, authed ? kConnIdleMs : kPreAuthIdleMs, 3000) && !f.empty() && !f[0].empty()) {
            st.requests++;
            st.last_request_s.store((long long)time(nullptr));
            char op = f[0][0];
            std::vector<std::string> reply;
            SeenGuard seen;
            if (op == 'V' && authed && f.size() >= 5 && (f[4] == "P" || f[4] == "Q" || f[4] == "U")) {
                if (f[1] == "1") engine.forget_memo();
                engine.set_seen(f[3], atoll(f[2].c_str()));
                seen.engine = &engine;
                f.erase(f.begin(), f.begin() + 4);
                op = f[0][0];
            }
            if (op == 'B') {
                reply = {"PONG"};
            } else if (op == 'H') {
                if (f.size() >= 2 && token_ok(f[1])) {
                    authed = true;
                    reply = {"OK", std::to_string((int)getpid()), ipc::kVersion, opt.embedded ? "app" : "shell"};
                    if (!engine.config().refiner_path.empty()) reply.push_back("memo");
                } else {
                    ipc::send_frame(fd, {"ERR", "auth"}, 1000);
                    break;
                }
            } else if (!authed) {
                break;
            } else if (op == 'P' && f.size() >= 2) {
                reply = {engine.prepare(f[1]) ? "1" : "0"};
            } else if (op == 'S' && f.size() >= 3) {
                std::vector<std::string> cands(f.begin() + 3, f.end());
                reply = score(f[2], cands, f[1] == "1" ? opt.sync_budget_ms : opt.budget_ms);
            } else if (op == 'Q' && f.size() >= 3) {
                int budget = atoi(f[1].c_str());
                if (budget <= 0 || budget > kMaxBudgetMs) budget = opt.budget_ms;
                std::vector<std::string> cands(f.begin() + 3, f.end());
                reply = score(f[2], cands, budget);
            } else if (op == 'W' && f.size() >= 5) {
                int budget = atoi(f[1].c_str());
                if (budget <= 0 || budget > kMaxBudgetMs) budget = opt.budget_ms;
                reply = generate(f[3], f[4], atoi(f[2].c_str()), budget);
            } else if (op == 'F' && f.size() >= 4) {
                int budget = atoi(f[1].c_str());
                if (budget <= 0 || budget > kMaxBudgetMs) budget = opt.budget_ms;
                reply = predict(f[3], std::clamp(atoi(f[2].c_str()), 1, 10), budget);
            } else if (op == 'Y' && (f.size() == 8 || f.size() == 9)) {
                int budget = atoi(f[1].c_str());
                if (budget <= 0 || budget > kMaxBudgetMs) budget = opt.budget_ms;
                TypoOptions options;
                options.mode = TypoMode::Cost;
                options.keep_typo = std::clamp(atoi(f[5].c_str()), 0, 30);
                auto r = engine.typo_decode(f[6], f[7], atoi(f[2].c_str()), atoi(f[3].c_str()),
                                            atoi(f[4].c_str()), budget, options, WaitPolicy::Sync,
                                            f.size() == 9 ? f[8] : std::string());
                if (r.status != ScoreStatus::Ok && r.status != ScoreStatus::NotApplicable) {
                    reply = {"N", score_reason(r.status)};
                } else if (r.corr_text.empty()) {
                    reply = {"Y"};
                } else {
                    char cost[32], margin[32], head_margin[32];
                    snprintf(cost, sizeof cost, "%.17g", (double)r.cost);
                    snprintf(margin, sizeof margin, "%.17g", r.margin);
                    snprintf(head_margin, sizeof head_margin, "%.17g", r.head_margin);
                    reply = {"Y", r.corr_text, cost, r.has_margin ? margin : "-"};
                    if (f.size() == 9) reply.push_back(r.has_head_margin ? head_margin : "-");
                }
            } else if (op == 'L' && f.size() >= 6) {
                int budget = atoi(f[1].c_str());
                if (budget <= 0 || budget > kMaxBudgetMs) budget = opt.budget_ms;
                reply = lattice(f[4], f[5], atoi(f[2].c_str()), atoi(f[3].c_str()), budget,
                                f.size() >= 7 ? atoi(f[6].c_str()) : 0);   // 第 7 段：含简拼词边的保留数（可省）
            } else if (op == 'M' && f.size() >= 12) {
                // M 时限 beam max_h 上文 输入串 dict_letter unk_letter edge cap_pinyin case_variant ctx_mode（空段用默认值）
                int budget = atoi(f[1].c_str());
                if (budget <= 0 || budget > kMaxBudgetMs) budget = opt.budget_ms;
                MixedOptions mo;
                float * fields[] = {&mo.dict_letter, &mo.unk_letter, &mo.edge, &mo.cap_pinyin, &mo.case_variant};
                for (int k = 0; k < 5; k++) if (!f[6 + k].empty()) *fields[k] = (float)atof(f[6 + k].c_str());
                if (!f[11].empty()) mo.ctx_mode = atoi(f[11].c_str());
                if (f.size() >= 13) mo.lower = f[12] == "1";                                     // 第 13～15 段可省
                if (f.size() >= 14 && !f[13].empty()) mo.lower_extra = (float)atof(f[13].c_str());
                if (f.size() >= 15) mo.lower_ambiguous = f[14] == "1";                              // 第 15 段可省：高歧义英文识别
                reply = mixed(f[4], f[5], atoi(f[2].c_str()), atoi(f[3].c_str()), budget, mo);
            } else if (op == 'U' && f.size() >= 6) {
                int budget = atoi(f[1].c_str());
                if (budget <= 0 || budget > kMaxBudgetMs) budget = opt.budget_ms;
                std::vector<std::string> cands(f.begin() + 6, f.end());
                reply = score_gen(f[4], f[5], atoi(f[3].c_str()), f[2] == "g", cands, budget);
            } else if (op == 'I') {
                reply = {engine.is_ready() ? "1" : "0"};
            } else if (op == 'T') {
                engine.touch();
                reply = {"OK"};
            } else if (op == 'O') {
                engine.forget_memo();
                reply = {"OK"};
            } else if (op == 'C' && f.size() >= 3) {
                configure(f[1], atoll(f[2].c_str()));
                reply = {"OK"};
            } else if (op == 'X' && f.size() >= 2) {
                reply = {set_lexicon(f[1]) ? "OK" : "ERR"};
            } else if (op == 'Z' && f.size() >= 2) {
                st.screen_off.store(f[1] == "1");
                apply_idle();
                reply = {"OK"};
            } else if (op == 'G') {
                reply = {build_daemon_status(opt, st, engine, "running")};
            } else if (op == 'K') {
                std::string j = "{";
                for (int i = 0; i < ipc::kClientCounterCount && i + 1 < (int)f.size(); i++) {
                    if (i) j += ",";
                    j += "\"" + std::string(ipc::kClientCounterNames[i]) + "\":" + std::to_string(atoll(f[i + 1].c_str()));
                }
                if (f.size() > ipc::kClientCounterCount + 1)
                    j += ",\"pid\":" + std::to_string(atoll(f[ipc::kClientCounterCount + 1].c_str()));
                j += "}";
                std::lock_guard<std::mutex> lk(st.client_mu);
                st.client_report = j;
                reply = {"OK"};
            } else {
                reply = {"ERR", "op"};
            }
            if (!ipc::send_frame(fd, reply, 2000)) break;
        }
        close(fd);
        st.clients--;
    }

    void status_loop() {
        long long last = -100000, missing_since = 0;
        while (!g_stop.load()) {
            long long now = ipc::mono_ms();
            // 孤儿保护：Trime 被卸载后它的数据目录会消失，没人能再关掉这个进程
            if (opt.orphan_sec > 0 && !opt.rime_dir.empty()) {
                if (access(opt.rime_dir.c_str(), F_OK) == 0) missing_since = 0;
                else if (missing_since == 0) {
                    missing_since = now;
                    log_event("rime dir is gone; will exit in %ds unless it comes back", opt.orphan_sec);
                } else if (now - missing_since >= (long long)opt.orphan_sec * 1000) {
                    log_event("rime dir gone for %ds: orphaned, exiting", opt.orphan_sec);
                    g_orphan.store(true);
                    g_stop.store(true);
                    break;
                }
            }
            // 平时 5 秒一次（/sdcard 是 fuse，写得越少越省）；手动切换后的 15 秒内 0.3 秒一次。
            // 间隔每一圈都按当前是否在快速期重算：切换发生在两次写入之间时，不必等满原先排好的 5 秒
            if (now >= last + (now < st.fast_status_until_ms.load() ? 300 : 5000)) {
                write_file_atomic(status_path(opt), build_daemon_status(opt, st, engine, "running"), 0664);
                last = now;
            }
            usleep(100 * 1000);
        }
    }
};

std::string make_token() {
    unsigned char b[16] = {0};
    size_t got = 0;
    FILE * f = fopen("/dev/urandom", "rb");
    if (f) { got = fread(b, 1, sizeof b, f); fclose(f); }
    if (got != sizeof b) {   // 读不到时不能留下全零的令牌
        std::random_device rd;
        for (unsigned char & c : b) c = (unsigned char)rd();
    }
    static const char * hex = "0123456789abcdef";
    std::string t;
    for (unsigned char c : b) { t.push_back(hex[c >> 4]); t.push_back(hex[c & 15]); }
    return t;
}

// 监听 127.0.0.1:port，失败返回 -1（errno 保留）
int listen_loopback(int port) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);   // SOCK_CLOEXEC 与 accept4 在 macOS 上没有，统一用 fcntl 设置
    if (lfd < 0) return -1;
    fcntl(lfd, F_SETFD, FD_CLOEXEC);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(lfd, (struct sockaddr *)&a, sizeof a) != 0 || listen(lfd, 8) != 0) {
        int e = errno;
        close(lfd);
        errno = e;
        return -1;
    }
    return lfd;
}

std::string guess_vocab(const std::string & model) {
    if (model.size() > 5 && model.compare(model.size() - 5, 5, ".gguf") == 0) {
        std::string v = model.substr(0, model.size() - 5) + ".vocab.txt";
        if (access(v.c_str(), R_OK) == 0) return v;
    }
    return "";
}

}  // namespace

int run_worker(const Options & opt) {
    signal(SIGPIPE, SIG_IGN);   // 嵌入方式也要：对端断开时 send 不能杀掉宿主进程
    if (!opt.embedded) {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_term;
        sigaction(SIGTERM, &sa, nullptr);
        sigaction(SIGINT, &sa, nullptr);
    }
    mkdir(opt.log_dir.c_str(), 0775);
    log_set_dir(opt.log_dir);

    Engine & engine = shared_engine();
    Worker w(opt, engine);
    w.st.start_ms = ipc::mono_ms();
    w.idle_normal = opt.idle_sec;

    EngineConfig c;
    c.identify_model = true;
    c.model_path = opt.model;
    c.vocab_path = opt.student_vocab.empty() ? guess_vocab(opt.model) : opt.student_vocab;
    if (!opt.model_b.empty() && !opt.vocab_b.empty() && !c.vocab_path.empty()) {
        c.model_b_path = opt.model_b;
        c.vocab_b_path = opt.vocab_b;
        c.weight_a = opt.weight_a;
        c.fusion_schedule = opt.fusion_schedule;
        c.refiner_path = opt.refiner;
        if (opt.refine_weight >= 0 && opt.refine_weight <= 1) c.refine.weight = opt.refine_weight;
        log_event("fused: weight_a=%.2f schedule=%d", opt.weight_a, opt.fusion_schedule);
    }
    if (opt.threads > 0) c.n_threads = opt.threads;
    c.max_candidates = opt.n_seq_max > 2 ? opt.n_seq_max - 1 : 16;
    c.poll = opt.poll;
    c.idle_unload_sec = opt.idle_sec;
    if (!opt.rime_dir.empty() && opt.gen_beam > 0) {   // 候选生成：词典就是随方案部署的雾凇词典
        c.lexicon_dir = opt.rime_dir + "/cn_dicts";
        c.gen_beam = opt.gen_beam;
    }
    // 组合推理的加载状态写进 rime 目录，设置页据此显示“已加载 / 加载失败”（与桌面进程内推理写同一个文件）
    if (!opt.rime_dir.empty()) {
        const std::string path = opt.rime_dir + "/suzu_pleroma_status.json";
        engine.set_load_observer([path](const std::string & status) {
            const std::string tmp = path + ".tmp";
            if (FILE * f = std::fopen(tmp.c_str(), "wb")) {
                std::fwrite(status.data(), 1, status.size(), f);
                std::fputc('\n', f);
                if (std::fclose(f) == 0) std::rename(tmp.c_str(), path.c_str());
                else std::remove(tmp.c_str());
            }
        });
    }
    engine.set_config(c);
    // 默认开启，与方案开关 ai_rerank 的默认值（reset: 1）一致；之前有过手动选择就恢复它（文件由手动开关写入）
    bool restored = true;
    bool has_state = read_enabled_state(opt, &restored);
    engine.set_enabled(has_state ? restored : true);
    if (!has_state) log_event("AI enabled (no saved choice, default on)");
    else if (restored) log_event("AI enabled (restored from last manual choice)");
    if (c.vocab_path.empty()) log_event("no student vocab: reranking stays off (only Suzu models are supported)");

    w.token = make_token();
    int lfd = listen_loopback(opt.port);
    if (lfd < 0 && opt.embedded) {
        log_event("bind/listen 127.0.0.1:%d failed (%s); retrying every 2s", opt.port, strerror(errno));
        while (lfd < 0 && !g_stop.load()) {
            usleep(2000 * 1000);
            lfd = listen_loopback(opt.port);
        }
        if (lfd >= 0) log_event("port %d is free now", opt.port);
    }
    if (lfd < 0) {
        int error = errno;
        fprintf(stderr, "bind/listen 127.0.0.1:%d failed: %s\n", opt.port, strerror(error));
        log_event("bind/listen 127.0.0.1:%d failed", opt.port);
        return opt.child && error == EADDRINUSE ? kPortOccupiedExit : 2;
    }
    // 只有持有监听端口的宿主可以发布令牌，两种切换方向遵守同一顺序。
    if (!opt.rime_dir.empty() && !write_file_atomic(token_path(opt), w.token, 0660)) {
        log_event("cannot publish worker token");
        if (opt.embedded) {
            close(lfd);
            return 2;
        }
    }
    log_event("listening on 127.0.0.1:%d threads=%d small=%d idle=%ds restarts=%d last_exit=%s", opt.port, c.n_threads,
              c.small_batch_threads, opt.idle_sec, opt.restarts, opt.last_exit.c_str());

    std::thread([&w] { w.status_loop(); }).detach();
    while (!g_stop.load()) {
        if (!ipc::wait_fd(lfd, POLLIN, ipc::mono_ms() + 500)) continue;   // 超时：回去检查 g_stop
        int fd = accept(lfd, nullptr, nullptr);
        if (fd >= 0) fcntl(fd, F_SETFD, FD_CLOEXEC);
        if (fd < 0) { if (errno == EMFILE || errno == ENFILE) usleep(200 * 1000); continue; }
        if (w.st.clients.load() >= kMaxClients) { close(fd); continue; }
        w.st.clients++;
        std::thread([&w, fd] { w.handle(fd); }).detach();
    }
    log_event("stopping");
    write_file_atomic(status_path(opt), build_daemon_status(opt, w.st, engine, "stopped"), 0664);
    close(lfd);
    engine.shutdown();
    // 连接线程是分离的、可能还在等 recv：直接退出进程，不跑静态析构
    _exit(g_orphan.load() ? kOrphanExit : 0);
}

}  // namespace suzu::daemon
