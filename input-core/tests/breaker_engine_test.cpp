// 熔断器接真实推理引擎（进程共用的 shared_engine），用引擎的故障注入模拟各种负载：
//   0.6 长句超预算：预计本来就算不完的打分超时按延后计，不暂停。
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

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#endif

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

void run_engine_test(const fs::path & dir, const char * model, const char * vocab);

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
        CHECK(def_t >= 2 && def_t <= 6);

        // 拓扑识别：cpu_capacity（骁龙 8 Gen 2 5 大 + 3 小、天玑 9300 全大核）与最高频兜底
        CHECK(count_perf_cores_from_metrics({280, 280, 280, 855, 855, 855, 855, 1024}, 0.50) == 5);
        CHECK(count_perf_cores_from_metrics({720, 720, 720, 720, 1024, 1024, 1024, 1024}, 0.50) == 8);
        CHECK(count_perf_cores_from_metrics({2016000, 2016000, 2016000, 2803200, 2803200, 2803200, 2803200, 3187200},
                                            0.75) == 5);
        CHECK(count_perf_cores_from_metrics({0, 0, 0, 0}, 0.50) == 0);

        // 默认线程规划：桌面 clamp(P, 2, 6)，移动 clamp(P - 1, 2, 6) 留一颗大核给 UI
        auto p_m1pro = default_thread_plan({10, 8}, false);
        CHECK(p_m1pro.n_threads == 6 && p_m1pro.small_batch_threads == 4);
        auto p_m1air = default_thread_plan({8, 4}, false);
        CHECK(p_m1air.n_threads == 4 && p_m1air.small_batch_threads == 4);
        auto p_8g2 = default_thread_plan({8, 5}, true);
        CHECK(p_8g2.n_threads == 4 && p_8g2.small_batch_threads == 3);
        auto p_9300 = default_thread_plan({8, 8}, true);
        CHECK(p_9300.n_threads == 6 && p_9300.small_batch_threads == 3);
        auto p_low = default_thread_plan({8, 2}, true);
        CHECK(p_low.n_threads == 2 && p_low.small_batch_threads == 2);
        auto p_1core = default_thread_plan({1, 1}, true);
        CHECK(p_1core.n_threads == 1 && p_1core.small_batch_threads == 1);

        // 本机实际探测应合理（非零且大核不超过总核）
        CpuTopology host = detect_cpu_topology();
        CHECK(host.logical_cores >= 1);
        CHECK(host.perf_cores >= 1 && host.perf_cores <= host.logical_cores);
    }

#if defined(_WIN32)
    timeBeginPeriod(1);   // 默认约 15.6 ms 才唤醒一次，1 ms 的预算会等到打分算完，测不出超时
#endif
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

    // Windows 要等 AiBreaker 析构、关闭 suzu_ai_run 后才能删除目录。
    run_engine_test(dir, model, vocab);
    if (!g_failed) fs::remove_all(dir);
    std::fflush(stdout);
    std::_Exit(g_failed ? 1 : 0);   // 卡着的测试线程还在睡，不等它
}

namespace {

void run_engine_test(const fs::path & dir, const char * model, const char * vocab) {
    Engine & engine = shared_engine();
    EngineConfig cfg;
    cfg.model_path = model;
    cfg.vocab_path = vocab;
    cfg.n_threads = 4;
    if (const char * lex_dir = std::getenv("SUZU_TEST_LEXICON"); lex_dir && fs::exists(lex_dir)) {
        cfg.lexicon_dir = lex_dir;
    }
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
        BreakerOutcome bo = BreakerOutcome::Other;
        if (o == WaitOutcome::Ok) bo = BreakerOutcome::Ok;
        else if (o == WaitOutcome::Timeout) bo = BreakerOutcome::Timeout;
        else if (o == WaitOutcome::Deferred) bo = BreakerOutcome::Deferred;
        breaker.on_outcome(bo);
    });
    CHECK(breaker.start());

    engine.prepare("今天天气");
    if (!wait_until([&] { engine.prepare("今天天气"); return engine.is_ready(); }, 60'000)) {
        std::fprintf(stderr, "FAIL: 模型 60 秒内没有加载完\n");
        engine.set_wait_observer(nullptr);
        ++g_failed;
        return;
    }
    CHECK_STATUS(key(engine, 0), ScoreStatus::Ok);

    // ---------------------------------------------------------------- 0.5 异步词图：熔断隔离、补刷与前台插队抢占
    if (!cfg.lexicon_dir.empty()) {
        g_case = "async_lattice_breaker_and_preempt";
        CHECK(wait_until([&] { return engine.word_weight("今天") >= 0; }, 10'000));

        // 1) 连续 8 次显式异步延后（WaitPolicy::AsyncRefresh）不触发熔断（软暂停阈值仅 4）
        std::atomic<int> late_hits{0};
        engine.set_late_result_observer([&] { late_hits.fetch_add(1, std::memory_order_relaxed); });
        const std::vector<std::string> inputs = {
            "womenmingtianshangwu", "jintiantianqizhenbucuo", "wozaixiebug", "womenkaigemeeting",
            "zhegexiangmudejishufangan", "yiqiqugongyuansanbu", "mingtianxiawukaihui", "zuotianwanshangchifan"
        };
        for (const auto & s : inputs) {
            LatticeResult lr = engine.lattice_decode("昨天下午我和同事在会议室里讨论了很久", s, 2, 7, 1.0, 0,
                                                     WaitPolicy::AsyncRefresh);
            CHECK(lr.status == ScoreStatus::Timeout || lr.status == ScoreStatus::Ok);
        }
        CHECK(!breaker.status().busy);
        CHECK(breaker.status().trip == BreakerTrip::None);

        // 2) 后台算完触发 late_result_observer，且最后一条随后命中缓存
        CHECK(wait_until([&] { return !engine.job_running() && late_hits.load() > 0; }, 5'000));
        LatticeResult cached = engine.lattice_decode("昨天下午我和同事在会议室里讨论了很久", inputs.back(), 2, 7, 10.0);
        CHECK(cached.status == ScoreStatus::Ok);
        CHECK(cached.cache_hit);

        // 3) 混输复合任务（m + p）显式异步超时后，补刷回来双双命中且带回 plain 基线分
        MixedOptions mopt;
        mopt.lower = true;
        mopt.lower_ambiguous = true;
        late_hits.store(0);
        MixedResult mr1 = engine.mixed_decode("今天天气不错", "wozaixiebug", 2, 7, 1.0, mopt, WaitPolicy::AsyncRefresh);
        CHECK(mr1.status == ScoreStatus::Timeout || mr1.status == ScoreStatus::Ok);
        CHECK(wait_until([&] { return !engine.job_running(); }, 5'000));
        MixedResult mr2 = engine.mixed_decode("今天天气不错", "wozaixiebug", 2, 7, 5.0, mopt, WaitPolicy::AsyncRefresh);
        CHECK(mr2.status == ScoreStatus::Ok);
        CHECK(mr2.has_plain);

        // 4) 前台插队抢占：验证插队计数实际触发，且插队后的词图首选文本与分数和无插队参考一致
        const std::string long_in = "womenmingtianshangwujixutaolunzhegexiangmudejishufangan";
        const std::string long_ctx_a = "昨天下午我和同事在会议室里讨论了很久关于这个项目的细节";
        const std::string long_ctx_b = "今天上午我和团队在办公室里仔细核对了这个版本的交付计划";
        LatticeResult ref = engine.lattice_decode(long_ctx_a, long_in, 2, 7, 5000.0);
        CHECK(ref.status == ScoreStatus::Ok && !ref.texts.empty());
        // 换上文清掉词图快照与逐词缓存，确保下一轮真走完整词图计算
        LatticeResult clear_cache = engine.lattice_decode(long_ctx_b, "jintian", 1, 3, 5000.0);
        CHECK(clear_cache.status == ScoreStatus::Ok);

        const uint64_t preempt0 = engine.stats().fg_preemptions;
        LatticeResult async_lr = engine.lattice_decode(long_ctx_a, long_in, 2, 7, 1.0, 0, WaitPolicy::AsyncRefresh);
        CHECK(async_lr.status == ScoreStatus::Timeout);
        double fg_wait = 0;
        ScoreResult fg = key(engine, 200, &fg_wait);
        CHECK_STATUS(fg, ScoreStatus::Ok);
        CHECK(engine.stats().fg_preemptions > preempt0);
        CHECK(wait_until([&] { return !engine.job_running(); }, 5'000));
        LatticeResult after_preempt = engine.lattice_decode(long_ctx_a, long_in, 2, 7, 10.0);
        CHECK(after_preempt.status == ScoreStatus::Ok && after_preempt.cache_hit);
        CHECK(after_preempt.texts == ref.texts);
        // 插队可能改变上文槽复用路径，不同批次矩阵核存在已知微弱浮点噪声（单词至多 ~0.05，整句累计 < 0.25）
        CHECK(std::abs(after_preempt.scores[0] - ref.scores[0]) < 0.25);
        engine.set_late_result_observer(nullptr);

        // 5) 键盘误触纠错：jintiantisnqi（tian 的 a 按成 s）纠回“今天天气”；零编辑首选与普通词图一致
        g_case = "typo_decode";
        TypoOptions topt;
        TypoResult tr = engine.typo_decode("", "jintiantisnqi", 2, 1, 7, 5000.0, topt);
        CHECK(tr.status == ScoreStatus::Ok);
        CHECK(tr.corr_text == "今天天气");
        CHECK(tr.cost > 0);
        TypoResult tz = engine.typo_decode(long_ctx_a, "womenmingtian", 2, 1, 7, 5000.0, topt);
        LatticeResult lz = engine.lattice_decode(long_ctx_a, "womenmingtian", 2, 7, 5000.0);
        CHECK(tz.status == ScoreStatus::Ok && lz.status == ScoreStatus::Ok);
        CHECK(!tz.exact_texts.empty() && !lz.texts.empty() && tz.exact_texts[0] == lz.texts[0]);
        CHECK(engine.typo_decode("", "Jintian", 2, 1, 7, 5000.0, topt).status == ScoreStatus::NotApplicable);
        // 音节内相邻两字母打反：tain → tian；打反后仍是合法音节的（gou ↔ guo）不纠
        TypoResult ts = engine.typo_decode("", "jintaintianqi", 2, 1, 7, 5000.0, topt);
        CHECK(ts.status == ScoreStatus::Ok);
        CHECK(ts.corr_text == "今天天气");
        TypoResult tg = engine.typo_decode("", "zhonggou", 2, 1, 7, 5000.0, topt);
        CHECK(tg.corr_text != "中国");
        TypoOptions noswap;
        noswap.swap = false;
        CHECK(engine.typo_decode("", "jintaintianqi", 2, 1, 7, 5000.0, noswap).corr_text != "今天天气");
    }

    // ---------------------------------------------------------------- 0.6 长句超预算：不计入机器忙
    g_case = "long_over_budget";
    {
        for (int i = 0; i < 3; i++) CHECK_STATUS(key(engine, 0), ScoreStatus::Ok);   // 短候选打分，取得解码耗时基线
        const std::vector<std::string> long_cands = {
            "我们明天上午继续讨论这个项目的技术方案", "我们明天上午继续讨论这个项目的技术难点",
            "我们明天上午继续讨论这个项目的具体方案", "我们明天下午继续讨论这个项目的技术方案"};
        for (int i = 0; i < 8; i++) {
            ScoreResult r = engine.score(fresh_context(), long_cands, 1.0);
            CHECK_STATUS(r, ScoreStatus::Timeout);
            CHECK(r.over_budget);
        }
        CHECK(!breaker.status().busy);
        CHECK(breaker.status().consecutive_timeouts == 0);
        CHECK(engine.stats().over_budget >= 8);
        CHECK(wait_until([&] { return !engine.job_running(); }, 5'000));
    }

    // ---------------------------------------------------------------- 0.7 模型刚就绪的预热期：冷启动超时不计入机器忙（ime-185）
    g_case = "warm_up";
    {
        EngineConfig c2 = engine.config();
        c2.n_threads = 3;   // 换线程数会重新加载，重新进入预热期
        engine.set_config(c2);
        CHECK(wait_until([&] { engine.prepare("今天天气"); return engine.is_ready() && engine.config().n_threads == 3; },
                         60'000));
        CHECK(wait_until([&] { return !engine.job_running(); }, 5'000));
        const uint64_t warm0 = engine.stats().warm_timeouts;
        engine.set_fault_injection({120, true, true});   // 冷启动：每个任务都慢，但在推进
        for (int i = 0; i < 6; i++) CHECK_STATUS(key(engine, 70), ScoreStatus::Timeout);
        CHECK(!breaker.status().busy);                    // 超过软暂停阈值（4）也不暂停
        CHECK(breaker.status().consecutive_timeouts == 0);
        CHECK(engine.stats().warm_timeouts >= warm0 + 6);
        engine.set_fault_injection({});
        CHECK(wait_until([&] { return !engine.job_running(); }, 2'000));
        CHECK_STATUS(key(engine, 0), ScoreStatus::Ok);    // 第一次按时拿到结果，预热期结束
        engine.set_fault_injection({120, true, true});
        for (int i = 0; i < 2; i++) CHECK_STATUS(key(engine, 70), ScoreStatus::Timeout);
        CHECK(breaker.status().consecutive_timeouts == 2);   // 之后的超时照常计数
        engine.set_fault_injection({});
        CHECK(wait_until([&] { return !engine.job_running(); }, 2'000));
        CHECK_STATUS(key(engine, 0), ScoreStatus::Ok);
        CHECK(breaker.status().consecutive_timeouts == 0);
        CHECK(!breaker.status().busy);
    }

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
}

}  // namespace
