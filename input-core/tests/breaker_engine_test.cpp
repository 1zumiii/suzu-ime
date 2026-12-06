// 熔断器接真实推理引擎（进程共用的 shared_engine），用引擎的故障注入模拟各种负载：
//   1. 短时尖峰：少数几次超时，不暂停。
//   2. 持续高负载（慢但在推进）：暂停模型请求，模型留在内存里，暂停期间请求立即返回；负载消失后试探恢复。
//   3. 卡死且能取消：疑似卡死后关闸门、取消任务、清空上文缓存；任务退出后恢复，模型照常出分。
//   4. 卡死且取消失败：闸门期间请求立即返回，积压有上限；旧任务很晚才算完，之后恢复，迟到的结果不影响新请求。
//   5. 退出时工作线程仍卡着：shutdown 最多等 2 秒。
// 用法：suzu_breaker_engine_test <临时目录>，模型由环境变量 SUZU_TEST_MODEL、SUZU_TEST_VOCAB 指定，
// 没有设置时跳过（返回 77）。
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "ai/ai_breaker.h"
#include "runtime/engine.h"

namespace fs = std::filesystem;
using namespace suzu;
using namespace suzu::input;
using Steady = std::chrono::steady_clock;

namespace {

int g_failed = 0;
const char * g_case = "";

#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            g_failed++;                                                                        \
            std::fprintf(stderr, "FAIL [%s] %s:%d: %s\n", g_case, __FILE__, __LINE__, #cond); \
        }                                                                                      \
    } while (0)

#define CHECK_STATUS(expr, want)                                                                       \
    do {                                                                                               \
        ScoreStatus got_ = (expr).status;                                                              \
        if (got_ != (want)) {                                                                          \
            g_failed++;                                                                                \
            std::fprintf(stderr, "FAIL [%s] %s:%d: got \"%s\", want \"%s\"\n", g_case, __FILE__, __LINE__, \
                         score_reason(got_), score_reason(want));                                      \
        }                                                                                              \
    } while (0)

double ms_since(Steady::time_point t0) { return std::chrono::duration<double, std::milli>(Steady::now() - t0).count(); }

void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

const std::vector<std::string> kCands = {"我们", "你们", "他们", "它们"};
int g_seq = 0;

// 每次按键换一段上文，避开结果缓存。编号用汉字：数字在词表里会编成同一个 <unk>，上文就重复了
std::string fresh_context() {
    static const char * const kDigits[] = {"天", "地", "人", "山", "水", "火", "木", "金", "土", "风"};
    std::string s = "今天我们";
    for (int n = ++g_seq; n > 0; n /= 10) s += kDigits[n % 10];
    return s + "一起去";
}

// 一次按键
ScoreResult key(Engine & e, double budget, double * waited = nullptr) {
    auto t0 = Steady::now();
    ScoreResult r = e.score(fresh_context(), kCands, budget);
    if (waited) *waited = ms_since(t0);
    return r;
}

bool wait_until(const std::function<bool()> & pred, double timeout_ms) {
    auto t0 = Steady::now();
    while (ms_since(t0) < timeout_ms) {
        if (pred()) return true;
        sleep_ms(10);
    }
    return pred();
}

}  // namespace

int main(int argc, char ** argv) {
    // ---------------------------------------------------------------- 0. 动态批次线程选择与默认线程数
    g_case = "dynamic_batch_threads";
    {
        ModelOptions opt;
        opt.n_threads = 6;
        opt.small_batch_threads = 4;
        opt.small_batch_max_tokens = 4;
        CHECK(SuzuModel::select_threads(opt, 1) == 4);
        CHECK(SuzuModel::select_threads(opt, 4) == 4);
        CHECK(SuzuModel::select_threads(opt, 5) == 6);
        CHECK(SuzuModel::select_threads(opt, 32) == 6);

        opt.n_threads = 4;
        CHECK(SuzuModel::select_threads(opt, 1) == 4);
        CHECK(SuzuModel::select_threads(opt, 16) == 4);

        opt.n_threads = 2;
        CHECK(SuzuModel::select_threads(opt, 1) == 2);
        CHECK(SuzuModel::select_threads(opt, 16) == 2);

        opt.n_threads = 6;
        opt.small_batch_threads = 0;   // 禁用动态切换
        CHECK(SuzuModel::select_threads(opt, 1) == 6);
        CHECK(SuzuModel::select_threads(opt, 16) == 6);

        const int def_t = default_inference_threads();
        CHECK(def_t == 4 || def_t == 6);
    }

    const char * model = std::getenv("SUZU_TEST_MODEL");
    const char * vocab = std::getenv("SUZU_TEST_VOCAB");
    if (!model || !vocab || !fs::exists(model) || !fs::exists(vocab)) {
        std::printf("SKIP: 未设置 SUZU_TEST_MODEL / SUZU_TEST_VOCAB\n");
        return 77;
    }
    if (argc < 2) {
        std::fprintf(stderr, "usage: suzu_breaker_engine_test <scratch-dir>\n");
        return 2;
    }
    fs::path dir = fs::u8path(argv[1]);
    fs::remove_all(dir);
    fs::create_directories(dir);

    Engine & engine = shared_engine();
    EngineConfig cfg;
    cfg.model_path = model;
    cfg.vocab_path = vocab;
    cfg.n_threads = 4;
    engine.set_config(cfg);

    // 按真实时钟运行，参数缩小以便几秒内跑完
    BreakerPolicy policy;
    policy.soft_threshold = 4;
    policy.pause_first_ms = 300;
    policy.pause_max_ms = 600;
    policy.hang_ms = 1'000;
    AiBreaker::Hooks hooks;
    hooks.apply = [&](bool allowed) { engine.set_enabled(allowed); };
    hooks.pause = [&](int64_t ms) { engine.pause_for((double)ms); };
    hooks.set_fault = [&](bool on) { engine.set_fault(on); };
    hooks.stall_ms = [&] { return engine.stall_ms(); };
    hooks.job_running = [&] { return engine.job_running(); };
    AiBreaker breaker(dir.string(), "test", true, policy, std::move(hooks));
    engine.set_wait_observer([&](WaitOutcome o) {
        breaker.on_outcome(o == WaitOutcome::Ok ? BreakerOutcome::Ok
                                                : o == WaitOutcome::Timeout ? BreakerOutcome::Timeout : BreakerOutcome::Other);
    });
    CHECK(breaker.start());

    engine.prepare("今天天气");
    if (!wait_until([&] { engine.prepare("今天天气"); return engine.is_ready(); }, 60'000)) {
        std::fprintf(stderr, "FAIL: 模型 60 秒内没有加载完\n");
        return 1;
    }
    CHECK_STATUS(key(engine, 0), ScoreStatus::Ok);

    // ---------------------------------------------------------------- 1. 短时尖峰
    g_case = "spike";
    engine.set_fault_injection({120, true, true});   // 每个任务慢 120 ms，但在推进
    for (int i = 0; i < 3; i++) CHECK_STATUS(key(engine, 70), ScoreStatus::Timeout);
    engine.set_fault_injection({});
    CHECK(wait_until([&] { return !engine.job_running(); }, 2'000));
    CHECK_STATUS(key(engine, 0), ScoreStatus::Ok);
    CHECK(!breaker.status().busy);
    CHECK(breaker.status().consecutive_timeouts == 0);

    // ---------------------------------------------------------------- 2. 持续高负载
    g_case = "sustained_load";
    engine.set_fault_injection({120, true, true});
    for (int i = 0; i < 4; i++) key(engine, 70);
    CHECK(breaker.status().busy);
    CHECK(breaker.status().trip == BreakerTrip::None);
    CHECK(engine.is_ready());                          // 模型仍在内存里
    {
        // 词图束搜索同样受暂停约束：立即返回，不排队占用模型
        auto t_lat = Steady::now();
        LatticeResult lr = engine.lattice_decode("今天天气", "womenyiqiquchifan", 2, 7, 70);
        CHECK(lr.status == ScoreStatus::Busy);
        CHECK(ms_since(t_lat) < 5.0);
    }
    double worst = 0, w = 0;
    for (int i = 0; i < 100; i++) {
        CHECK_STATUS(key(engine, 70, &w), ScoreStatus::Busy);
        worst = std::max(worst, w);
        CHECK(!engine.prepare("暂停期间的预解码上文"));   // 预解码也停
    }
    CHECK(worst < 5.0);
    const double busy_worst = worst;
    // 负载还在：暂停结束后的试探又超时，进入下一档
    sleep_ms(320);
    CHECK(!breaker.status().busy);
    CHECK_STATUS(key(engine, 70), ScoreStatus::Timeout);
    CHECK(breaker.status().busy);
    CHECK(breaker.status().pause_level == 2);
    // 负载消失：下一次试探拿到结果，恢复正常
    engine.set_fault_injection({});
    CHECK(wait_until([&] { return !engine.job_running(); }, 2'000));
    sleep_ms(620);
    CHECK_STATUS(key(engine, 70), ScoreStatus::Ok);
    CHECK(!breaker.status().busy);
    CHECK(breaker.status().pause_level == 0);

    // ---------------------------------------------------------------- 3. 卡死，能取消
    g_case = "stall_abortable";
    const uint64_t aborts0 = engine.stats().aborts;
    engine.set_fault_injection({60'000, true, false});   // 一直不推进，但响应取消
    auto t_stall = Steady::now();
    while (breaker.status().trip != BreakerTrip::Stalled && ms_since(t_stall) < 5'000) {
        key(engine, 40);
        sleep_ms(50);
    }
    CHECK(breaker.status().trip == BreakerTrip::Stalled);
    CHECK(ms_since(t_stall) >= 1'000);                   // 没有进展满 1 秒之前不判卡死
    engine.set_fault_injection({});
    CHECK(wait_until([&] { return !engine.job_running(); }, 2'000));   // 取消生效，任务退出
    CHECK(engine.stats().aborts > aborts0);
    // 下一次请求解除闸门，先暂停最长一档，再试探
    CHECK_STATUS(key(engine, 70), ScoreStatus::Fault);
    CHECK(breaker.status().trip == BreakerTrip::None);
    CHECK(breaker.status().busy);
    sleep_ms(620);
    ScoreResult after_abort = key(engine, 0);
    CHECK_STATUS(after_abort, ScoreStatus::Ok);        // 上文缓存清空后照常出分
    CHECK(!breaker.status().busy);

    // ---------------------------------------------------------------- 4. 卡死，取消失败，旧任务很晚才退出
    g_case = "stall_uncancellable";
    const uint64_t dropped0 = engine.stats().jobs_dropped;
    engine.set_fault_injection({2'500, false, false});
    t_stall = Steady::now();
    size_t max_queue = 0;
    while (breaker.status().trip != BreakerTrip::Stalled && ms_since(t_stall) < 5'000) {
        key(engine, 40);
        max_queue = std::max(max_queue, engine.queue_length());
        sleep_ms(20);
    }
    CHECK(breaker.status().trip == BreakerTrip::Stalled);
    CHECK(max_queue <= 4);                               // 积压有上限
    CHECK(engine.stats().jobs_dropped > dropped0);       // 多出来的已放弃任务被丢掉
    CHECK(engine.queue_length() == 0);                   // 关闸门时清掉排队
    engine.set_fault_injection({});
    // 任务还在：请求立即返回，激活与手动恢复都不解除闸门
    worst = 0;
    for (int i = 0; i < 50; i++) {
        CHECK_STATUS(key(engine, 70, &w), ScoreStatus::Fault);
        worst = std::max(worst, w);
    }
    CHECK(worst < 5.0);
    const double fault_worst = worst;
    breaker.on_activate();
    breaker.reset();
    CHECK(engine.job_running());
    CHECK(breaker.status().trip == BreakerTrip::Stalled);
    // 旧任务算完退出，手动恢复立即放行；迟到的结果只进缓存，不影响新请求
    CHECK(wait_until([&] { return !engine.job_running(); }, 5'000));
    breaker.reset();
    CHECK(breaker.status().trip == BreakerTrip::None);
    CHECK(!breaker.status().busy);
    ScoreResult fresh = key(engine, 0);
    CHECK_STATUS(fresh, ScoreStatus::Ok);
    CHECK(fresh.scores.size() == kCands.size());

    // ---------------------------------------------------------------- 5. 退出时仍卡着
    g_case = "shutdown_stuck";
    engine.set_wait_observer(nullptr);
    engine.set_fault_injection({30'000, false, false});
    key(engine, 10);
    CHECK(wait_until([&] { return engine.job_running(); }, 1'000));
    auto t_shut = Steady::now();
    engine.shutdown();
    const double shut_ms = ms_since(t_shut);
    CHECK(shut_ms < 3'000);
    auto t_shut2 = Steady::now();
    engine.shutdown();                                   // 再调一次（atexit）立即返回
    CHECK(ms_since(t_shut2) < 100);

    breaker.clean_exit();
    std::printf("breaker engine test: busy worst %.3f ms, fault worst %.3f ms, stuck shutdown %.0f ms; %s\n", busy_worst,
                fault_worst, shut_ms, g_failed ? "FAILED" : "passed");
    if (!g_failed) fs::remove_all(dir);
    std::fflush(stdout);
    std::_Exit(g_failed ? 1 : 0);   // 卡着的测试线程还在睡，不等它
}
