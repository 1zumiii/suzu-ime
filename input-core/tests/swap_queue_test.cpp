// 光标换词的后台打分（score_quiet）与前台打分共用队列：前台排在尚未开始的后台任务之前，
// 后台任务可以整批撤掉，超时后算完也不发补刷通知。需要模型：SUZU_TEST_MODEL、SUZU_TEST_VOCAB，没有时跳过
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <mutex>
#include <thread>

#include "runtime/engine.h"

int main() {
    using namespace suzu;
    using Clock = std::chrono::steady_clock;
    const char * model = std::getenv("SUZU_TEST_MODEL");
    const char * vocab = std::getenv("SUZU_TEST_VOCAB");
    if (!model || !vocab || !std::filesystem::exists(model) || !std::filesystem::exists(vocab)) {
        std::puts("SKIP: 未设置可用的 SUZU_TEST_MODEL / SUZU_TEST_VOCAB");
        return 77;
    }

    std::mutex ready_mutex;
    std::condition_variable ready_changed;
    Engine engine;
    engine.set_load_observer([&](const std::string &) {
        std::lock_guard<std::mutex> lock(ready_mutex);
        ready_changed.notify_all();
    });
    EngineConfig cfg;
    cfg.model_path = model;
    cfg.vocab_path = vocab;
    cfg.n_threads = 1;
    cfg.idle_unload_sec = 0;
    engine.set_config(cfg);
    engine.set_enabled(true);
    {
        std::unique_lock<std::mutex> lock(ready_mutex);
        if (!ready_changed.wait_for(lock, std::chrono::seconds(15), [&] { return engine.is_ready(); })) {
            std::fputs("FAIL: 模型未就绪\n", stderr);
            return 1;
        }
    }

    int failures = 0;
    auto check = [&](bool ok, const char * message) {
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s\n", message);
        }
    };
    const std::vector<std::string> cands = {"我们", "他们"};
    auto ms = [](Clock::time_point a, Clock::time_point b) {
        return std::chrono::duration<double, std::milli>(b - a).count();
    };
    auto pause = [](int n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); };
    // 每个任务开始前停 200 ms：让工作线程忙着，后面的任务在队列里排着
    Engine::FaultInjection slow;
    slow.stall_ms = 200;
    slow.abortable = false;
    slow.progress = true;
    engine.set_fault_injection(slow);

    // 1）前台任务排在尚未开始的后台任务之前
    {
        auto busy = std::async(std::launch::async, [&] { return engine.score("今天阳光很好", cands, 3000); });
        pause(50);
        Clock::time_point bg_done, fg_done;
        auto bg = std::async(std::launch::async, [&] {
            auto r = engine.score_quiet("昨天大雨不停", cands, 3000);
            bg_done = Clock::now();
            return r;
        });
        pause(20);
        auto fg = std::async(std::launch::async, [&] {
            auto r = engine.score("明天要去开会", cands, 3000);
            fg_done = Clock::now();
            return r;
        });
        const auto b = busy.get(), f = fg.get(), g = bg.get();
        check(b.status == ScoreStatus::Ok && f.status == ScoreStatus::Ok && g.status == ScoreStatus::Ok,
              "三个打分都应算完");
        check(fg_done < bg_done, "后提交的前台打分应先于排队中的后台打分完成");
    }

    // 2）撤掉排队中的后台打分：等待方立即返回，不必等到预算用完
    {
        auto busy = std::async(std::launch::async, [&] { return engine.score("周末一起去爬山", cands, 3000); });
        pause(50);
        const auto t0 = Clock::now();
        auto bg = std::async(std::launch::async, [&] { return engine.score_quiet("晚上想吃火锅", cands, 3000); });
        pause(20);
        engine.drop_background_jobs();
        const auto g = bg.get();
        check(g.status == ScoreStatus::Error && ms(t0, Clock::now()) < 150, "撤掉的后台打分应立即以 Error 返回");
        check(busy.get().status == ScoreStatus::Ok, "前台打分不受撤销影响");
        check(engine.queue_length() == 0, "撤销后队列里不应留下后台打分");
    }

    // 3）后台打分超时后算完，不发补刷通知；前台的照常发
    {
        std::atomic<int> late{0};
        engine.set_late_result_observer([&] { ++late; });
        const auto g = engine.score_quiet("这个方案还要再考虑", cands, 20);
        check(g.status == ScoreStatus::Timeout, "后台打分应超时");
        pause(400);
        check(late.load() == 0, "后台打分晚到的结果不应触发补刷");
        const auto f = engine.score("下个版本会修复这个问题", cands, 20);
        check(f.status == ScoreStatus::Timeout, "前台打分应超时");
        pause(400);
        check(late.load() == 1, "前台打分晚到的结果应照常触发补刷");
        engine.set_late_result_observer(nullptr);
    }

    engine.set_fault_injection(Engine::FaultInjection{});
    if (failures == 0) std::puts("PASS: 后台打分让位于前台、可整批撤掉、不发补刷");
    return failures == 0 ? 0 : 1;
}
