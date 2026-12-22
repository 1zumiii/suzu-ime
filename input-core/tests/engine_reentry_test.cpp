// 引擎把等待结果告诉观察者（熔断器）时不能还拿着自己的锁：熔断器会反过来调用引擎，
// 别的线程也可能拿着熔断器的锁等引擎（一边打字一边开关 AI），两种情况都会让输入法永远卡住。不需要模型。
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

#include "runtime/engine.h"

using namespace suzu;

int main() {
    std::atomic<bool> finished{false};
    std::atomic<const char *> step{"没有开启"};
    std::thread([&] {                            // 卡住时报失败，不让测试一直等
        std::this_thread::sleep_for(std::chrono::seconds(20));
        if (!finished) { std::fprintf(stderr, "卡住了：%s\n", step.load()); std::_Exit(1); }
    }).detach();

    Engine engine;
    std::mutex breaker;                          // 相当于熔断器的锁
    std::atomic<int> told{0};
    engine.set_wait_observer([&](WaitOutcome) {
        std::lock_guard<std::mutex> lk(breaker);
        (void)engine.job_running();
        told++;
    });
    auto all = [&] {
        engine.typo_decode("", "nihoa", 2, 2, 4, 5, TypoOptions{});
        engine.lattice_decode("", "nihao", 2, 4, 5);
        engine.mixed_decode("", "nihao", 2, 4, 5, MixedOptions{});
        engine.score("", {"你好", "拟好"}, 5);
        engine.generate("", "nihao", 2, 5);
        engine.score_gen("", {"你好"}, "nihao", 2, ScoreGenMode::Both, 5);
    };
    all();
    step = "没有模型";
    engine.set_enabled(true);
    all();
    step = "卡死熔断中";
    engine.set_fault(true);
    all();
    engine.set_fault(false);
    step = "暂停中";
    engine.pause_for(1000);
    all();
    engine.pause_for(0);

    step = "一边打字一边开关";
    std::atomic<bool> stop{false};
    std::thread toggles([&] {
        for (bool on = false; !stop; on = !on) {
            {
                std::lock_guard<std::mutex> lk(breaker);
                engine.set_enabled(on);
            }
            std::this_thread::sleep_for(std::chrono::microseconds(50));   // 一直抢着锁会把打字的线程饿住
        }
    });
    for (int i = 0; i < 2000; i++) all();
    stop = true;
    toggles.join();
    finished = true;
    std::printf("通知 %d 次，没有卡住\n", told.load());
    return told > 0 ? 0 : 1;
}
