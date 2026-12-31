// daemon_backend：能力、没有守护进程时的失败原因，以及对着进程内假守护进程的请求与应答。
// 全局状态（连接单例、计数）是进程级的，所以用例按顺序写在一个 TCASE 里。
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "client/client_core.h"
#include "client/daemon_backend.h"
#include "ipc/frame.h"
#include "test_util.h"

using namespace suzu::logic;
namespace sc = suzu::client;

namespace {

// 假守护进程：握手版本可调；Q 按候选顺序的相反方向给分（应答按分数降序）；上文为 "slow" 时不应答
struct FakeDaemon {
    int listen_fd = -1;
    int port = 0;
    std::string version = "4";
    std::atomic<bool> stop{false};
    std::atomic<int> rpc_count{0};
    std::atomic<bool> memo{false}, drop{false};
    std::mutex memo_mu;
    std::vector<std::string> wraps;   // 收到的“清空|时刻|可见文字|内层操作”，单独的清空记为 O
    std::vector<std::string> take_wraps() {
        std::lock_guard<std::mutex> lk(memo_mu);
        return std::move(wraps);
    }
    std::thread th;

    void start() {
        listen_fd = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        bind(listen_fd, (sockaddr *)&a, sizeof a);
        socklen_t n = sizeof a;
        getsockname(listen_fd, (sockaddr *)&a, &n);
        port = ntohs(a.sin_port);
        listen(listen_fd, 4);
        th = std::thread([this] { loop(); });
    }
    void shutdown_all() {
        stop = true;
        ::shutdown(listen_fd, SHUT_RDWR);
        ::close(listen_fd);
        if (th.joinable()) th.join();
    }
    void loop() {
        std::vector<std::thread> clients;
        while (!stop) {
            pollfd pf{listen_fd, POLLIN, 0};
            if (poll(&pf, 1, 50) <= 0) continue;
            int fd = accept(listen_fd, nullptr, nullptr);
            if (fd < 0) continue;
            clients.emplace_back([this, fd] {
                serve(fd);
                ::close(fd);
            });
        }
        for (auto & client : clients) client.join();
    }
    void serve(int fd) {
        std::vector<std::string> req;
        while (!stop && suzu::ipc::recv_frame(fd, req, 200, 200)) {
            std::vector<std::string> rep = answer(req);
            if (!rep.empty() && !suzu::ipc::send_frame(fd, rep, 200)) return;
            if (req[0] == "Q" && req.size() > 2 && req[2] == "slow") {
                // 不应答：等客户端断开
                char b;
                while (!stop && recv(fd, &b, 1, 0) > 0) {}
                return;
            }
        }
    }
    std::vector<std::string> answer(std::vector<std::string> r) {
        if (r[0] == "V" || r[0] == "O") {
            std::lock_guard<std::mutex> lk(memo_mu);
            wraps.push_back(r[0] == "O" ? "O" : r[1] + "|" + r[2] + "|" + r[3] + "|" + r[4]);
            if (r[0] == "O") return drop ? std::vector<std::string>{} : std::vector<std::string>{"OK"};
            r.erase(r.begin(), r.begin() + 4);
        }
        const std::string op = r[0];
        if (op != "H" && op != "C" && op != "X") rpc_count++;
        if (op == "H" && memo) return {"OK", "1", version, "app", "memo"};
        if (op == "H") return {"OK", "1", version};
        if (op == "C" || op == "X" || op == "T" || op == "Z" || op == "K") return {"OK"};
        if (op == "I" || op == "P") return {"1"};
        if (op == "G") return {"{\"state\":\"ready\"}"};
        if (op == "Q") {
            if (r.size() > 2 && r[2] == "slow") return {};
            std::vector<std::string> out = {"R"};
            for (size_t i = r.size() - 1; i >= 3; i--) { out.push_back(r[i]); out.push_back(std::to_string((double)(i - 3))); }
            return out;
        }
        if (op == "W") return {"R", "今天", "-1.5", "3", "金天", "-2.5", "9"};
        if (op == "Y") {
            // 第 9 段（首位）只有版本 6 起认
            if ((r.size() != 8 && !(r.size() == 9 && version == "6")) || r[1] != "60" || r[2] != "2" ||
                r[3] != "1" || r[4] != "7" || r[5] != "7" || r[7] != "tisn")
                return {"ERR", "args"};
            if (r[6] == "empty") return {"Y"};
            if (r[6] == "bad") return {"Y", "天", "2", "nan"};
            if (r[6] == "short") return {"Y", "天", "2"};
            if (r[6] == "timeout" || r[6] == "no_model") return {"N", r[6]};
            std::vector<std::string> out = {"Y", "天", "2", r[6] == "none" ? "-" : "4.059999999"};
            if (r.size() == 9) out.push_back(r[8] == "abc" ? "-" : r[6] == "badhead" ? "x" : "-1.5");
            return out;
        }
        if (op == "L") return {"R", "今天天气", "-3.25"};
        if (op == "M") return {"R", "-", "hello", "-1"};
        if (op == "U") return {"ERR", "op"};
        return {"ERR", "op"};
    }
};

}  // namespace

TCASE("daemon_backend") {
    AiBackend & ai = sc::daemon_backend();
    CHECK(&ai == &sc::daemon_backend());

    // 能力：与 LuaBackend 包着客户端 Lua 模块时一致
    CHECK(ai.is_daemon());
    CHECK(ai.has_generate() && ai.has_score_gen() && ai.has_lattice() && ai.has_mixed());
    CHECK(!ai.has_word_freq());
    CHECK(ai.has_fix_note() && ai.has_lookup() && ai.has_host_context());
    CHECK(ai.has_set_enabled() && ai.has_screen_off());
    CHECK(!ai.fg_changed() && !ai.click_happened());
    CHECK(!ai.word_freq("今天").has_value());
    CHECK_EQ(ai.budget_ms(), 45.0);
    CHECK_EQ(ai.n_seq_max(), 17);

    // 没有令牌目录（宿主还没配置）：立即失败，不拖住调用线程
    const std::vector<std::string> cands = {"今天", "金天", "近天"};
    long long t0 = suzu::ipc::mono_ms();
    ScoreOutcome o = ai.score("上文", cands, true);
    CHECK(!o.ok);
    CHECK_EQ(o.why, std::string("down"));
    CHECK(suzu::ipc::mono_ms() - t0 < 50);
    CHECK_EQ(ai.score("上文", {"今天"}, false).why, std::string("few_candidates"));
    CHECK_EQ(ai.generate("上文", "jintian", 10, true).why, std::string("down"));
    CHECK(!ai.lattice("上文", "jintian", 1, 7, 45, 0).has_value());
    MixedOutcome mo = ai.mixed("上文", "hello", 1, 7, 45, MixedOptions());
    CHECK(!mo.ok);
    CHECK_EQ(mo.why, std::string("down"));
    ScoreGenOutcome sg = ai.score_gen("上文", cands, "jintian", 10, false);
    CHECK(!sg.score.ok && !sg.gen_ok);
    CHECK_EQ(sg.score.why, std::string("down"));
    CHECK_EQ(sg.gen_why, std::string("down"));   // 还没连上过时先发合并请求 U：两项一起失败
    sg = ai.score_gen("上文", cands, "jintian", 10, true);
    CHECK_EQ(sg.gen_why, std::string("down"));
    CHECK_EQ(sg.score.why, std::string("down"));
    CHECK(!ai.prepare("上文"));
    CHECK(!ai.is_ready());
    CHECK_EQ(ai.status(), std::string("{}"));
    CHECK_EQ(ai.timeouts(), 0LL);

    // 属性：只收整数值的时限；apply_config 与 LuaBackend 逐个写属性相同
    ai.set_budget_ms(50.5);
    CHECK_EQ(ai.budget_ms(), 45.0);
    ai.set_budget_ms(0);
    CHECK_EQ(ai.budget_ms(), 1.0);
    ai.set_budget_ms(45);
    BackendConfig bc;
    bc.model_path = "/m/suzu.gguf";
    bc.vocab_path = "/m/suzu.vocab.txt";
    bc.n_threads = 3;
    bc.min_n_seq_max = 12;
    bc.gen_beam = 4;
    ai.apply_config(bc);
    CHECK_EQ(sc::model_path(), std::string("/m/suzu.gguf"));
    CHECK_EQ(sc::n_threads(), 3LL);
    CHECK_EQ(ai.n_seq_max(), 17);   // 只调大不调小
    bc.min_n_seq_max = 20;
    ai.apply_config(bc);
    CHECK_EQ(ai.n_seq_max(), 20);

    // 宿主上文、选错修正、光标换词
    CHECK(!ai.llm_context().has_value());
    sc::set_app_context("光标前的字");
    CHECK_EQ(*ai.llm_context(), std::string("光标前的字"));
    sc::set_app_context("");
    CHECK(!ai.llm_context().has_value());
    std::string w = "今天";
    ai.fix_note(&w, {"今天", "金天"}, true);
    std::vector<std::string> taken;
    CHECK(!sc::fix_take("别的", &taken));
    CHECK(sc::fix_take("今天", &taken));
    CHECK_EQ(taken.size(), (size_t)3);
    CHECK_EQ(taken[0], std::string("1"));
    CHECK(!sc::fix_take("今天", &taken));   // 取走即清空
    ai.fix_note(&w, {"今天"}, false);
    ai.fix_note(nullptr, {}, false);
    CHECK(!sc::fix_take("今天", &taken));
    CHECK(!ai.lookup_take().has_value());
    long long id = sc::lookup_request("今天天气", 2);
    auto task = ai.lookup_take();
    CHECK(task.has_value() && task->id == id && task->text == "今天天气" && task->cur == 2);
    CHECK(!ai.lookup_take().has_value());
    ai.lookup_put(id, 0, 2, {"今天", "金天"});
    std::vector<std::string> res;
    CHECK(sc::lookup_wait(id, 10, &res));
    CHECK_EQ(res.size(), (size_t)4);
    CHECK_EQ(res[0], std::string("0"));
    CHECK_EQ(res[1], std::string("2"));
    long long id2 = sc::lookup_request("x", 0);
    ai.lookup_put(id2, std::nullopt, std::nullopt, {});
    CHECK(sc::lookup_wait(id2, 10, &res) && res.empty());
    CHECK(!sc::lookup_wait(id2 + 1, 10, &res));   // 编号过时或超时

    // 假守护进程：版本 3（不发 U，改发 Q 与 W）
    auto dir = t::fresh_dir("daemon");
    t::spit(dir / "llm_token", "tok123\n");
    FakeDaemon d;
    d.version = "3";
    d.start();
    sc::daemon_set_endpoint(dir.string(), d.port);

    std::this_thread::sleep_for(std::chrono::milliseconds(600));   // 过了退避期，is_ready 的 300 ms 缓存也过期
    o = ai.score("上文", cands, true);
    CHECK(o.ok);
    CHECK_EQ(o.rank.size(), (size_t)3);
    CHECK_EQ(o.rank[0], std::string("近天"));   // 假守护进程按候选序号给分
    CHECK_EQ(o.scores.size(), (size_t)3);
    CHECK_NEAR(o.scores["近天"], 2.0, 1e-9);
    CHECK(ai.is_ready());
    CHECK(ai.prepare("上文"));
    CHECK_EQ(ai.status(), std::string("{\"state\":\"ready\"}"));
    GenOutcome go = ai.generate("上文", "jintian", 10, false);
    CHECK(go.ok && go.words.size() == 2);
    CHECK_EQ(go.words[1].w, std::string("金天"));
    CHECK_EQ(go.words[1].r, 9);
    CHECK_NEAR(go.words[0].s, -1.5, 1e-9);
    auto lat = ai.lattice("上文", "jintian", 1, 7, 45, 0);
    CHECK(lat.has_value() && lat->size() == 1);
    CHECK_NEAR((*lat)[0].s, -3.25, 1e-9);
    mo = ai.mixed("上文", "hello", 1, 7, 45, MixedOptions());
    CHECK(mo.ok && mo.paths.size() == 1 && !mo.plain.has_value());
    sg = ai.score_gen("上文", cands, "jintian", 10, false);
    CHECK(sg.score.ok && sg.gen_ok && sg.gen.size() == 2);
    CHECK_EQ(sg.score.rank[0], std::string("近天"));
    CHECK_EQ(sg.score.scores.size(), (size_t)3);
    ai.touch();
    ai.set_enabled(true);
    ai.screen_off(false);
    ai.apply_config(bc);   // 重发 n_threads 与 idle_unload_sec

    // 版本 4：合并请求 U，假守护进程不认识（ERR）时与版本 3 同样改发 Q 与 W
    d.version = "4";
    sc::conn().close();
    sg = ai.score_gen("上文", cands, "jintian", 10, true);
    CHECK(sg.gen_ok && sg.score.ok);

    auto typo = [&](const char * ctx, const std::string & head = {}) {
        return ai.typo(ctx, "tisn", 2, 1, 7, 60, 7, head);
    };
    const int before = d.rpc_count;
    CHECK_EQ(typo("old").why, std::string("unsupported"));
    CHECK_EQ(d.rpc_count.load(), before);
    d.version = "5";
    sc::conn().close();
    CHECK(ai.has_typo());
    auto y = typo("上文");
    CHECK(y.ok && y.text == "天" && y.cost == 2 && y.margin && *y.margin / y.cost < 2.03);
    auto no_exact = typo("none");
    CHECK(no_exact.ok && no_exact.text == "天" && !no_exact.margin);
    auto empty = typo("empty");
    CHECK(empty.ok && empty.text.empty());
    CHECK(!typo("bad").ok && !typo("short").ok);
    CHECK_EQ(typo("no_model").why, std::string("no_model"));
    CHECK_EQ(typo("timeout").why, std::string("timeout"));
    CHECK_EQ(ai.timeouts(), 1LL);
    CHECK(typo("恢复").ok);
    // 版本 5 的守护进程不认首位：不发第 9 段，也就没有 head_margin
    auto v5_head = typo("上文", "天天");
    CHECK(v5_head.ok && !v5_head.head_margin);
    const auto generation = ai.typo_generation();
    CHECK(generation != 0);
    sc::conn().close();
    CHECK_EQ(ai.typo_generation(), 0u);
    t::spit(dir / "llm_token", "replacement\n");
    CHECK(typo("换模型").ok && ai.typo_generation() != generation);
    // 版本 6：带首位时多一段相对首位的分差；首位打不了分时为 -，损坏的分差整条作废
    d.version = "6";
    sc::conn().close();
    auto vs_head = typo("上文", "天天");
    CHECK(vs_head.ok && vs_head.head_margin && *vs_head.head_margin == -1.5 && vs_head.margin);
    auto no_head_score = typo("上文", "abc");
    CHECK(no_head_score.ok && !no_head_score.head_margin);
    CHECK(!typo("badhead", "天天").ok);
    auto without_head = typo("上文");
    CHECK(without_head.ok && !without_head.head_margin);
    d.version = "4";
    sc::conn().close();
    CHECK_EQ(typo("old").why, std::string("unsupported"));

    // 可见文字：守护进程说有精排才发，版本不够也不发；撤掉后不再带
    using Wraps = std::vector<std::string>;
    CHECK(!ai.has_memo());
    ai.set_seen("看得到的字", 100);
    CHECK(ai.prepare("上文"));
    CHECK(d.take_wraps().empty());
    d.memo = true;
    d.version = "7";
    sc::conn().close();
    CHECK(ai.prepare("上文") && !ai.has_memo() && d.take_wraps().empty());
    d.version = "8";
    sc::conn().close();
    CHECK(ai.prepare("上文") && ai.has_memo());
    CHECK(ai.score("上文", cands, true).ok);
    CHECK(ai.score_gen("上文", cands, "jintian", 10, false).score.ok);
    CHECK(d.take_wraps() == (Wraps{"0|100|看得到的字|P", "0|100|看得到的字|Q", "0|100|看得到的字|U", "0|100|看得到的字|Q"}));
    ai.set_seen("", 0);
    CHECK(ai.score("上文", cands, true).ok && d.take_wraps().empty());
    ai.forget_memo();
    CHECK(d.take_wraps() == Wraps{"O"});
    // 清空没送到：随下一次可见文字补清，只补一次
    d.drop = true;
    ai.forget_memo();
    d.drop = false;
    d.take_wraps();
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    ai.set_seen("新的字", 101);
    CHECK(ai.prepare("上文") && ai.prepare("上文"));
    CHECK(d.take_wraps() == (Wraps{"1|101|新的字|P", "0|101|新的字|P"}));
    ai.set_seen("", 0);
    d.memo = false;
    d.version = "4";
    sc::conn().close();
    CHECK(ai.prepare("上文") && !ai.has_memo());

    // 异步连接与主连接并行，同键补刷只读缓存，切换模型或换代不能复用旧响应。
    const int calls = d.rpc_count;
    auto batch = ai.score_async("测试上下文", cands, "scope-1", true);
    CHECK(batch.state == AsyncScoreOutcome::State::Pending);
    for (int i = 0; i < 100 && batch.state == AsyncScoreOutcome::State::Pending; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        batch = ai.score_async("测试上下文", cands, "scope-1", false);
    }
    CHECK(batch.state == AsyncScoreOutcome::State::Ready);
    CHECK_EQ(d.rpc_count.load(), calls + 1);
    CHECK(ai.score_async("测试上下文", cands, "scope-2", false).state == AsyncScoreOutcome::State::Unavailable);
    sc::set_model_path("/m/other.gguf");
    CHECK(ai.score_async("测试上下文", cands, "scope-1", false).state == AsyncScoreOutcome::State::Unavailable);

    // 守护进程卡住：等到时限，原因 timeout，计数加一；之后进入退避，立即返回 down
    o = ai.score("slow", cands, false);
    CHECK(!o.ok);
    CHECK_EQ(o.why, std::string("timeout"));
    CHECK_EQ(ai.timeouts(), 2LL);
    CHECK_EQ(ai.score("上文", cands, false).why, std::string("down"));
    d.shutdown_all();
}
