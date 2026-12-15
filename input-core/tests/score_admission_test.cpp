#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <mutex>
#include <thread>

#include "runtime/engine.h"

namespace {

constexpr auto kWait = std::chrono::seconds(15);

struct AdmissionGate {
    std::mutex mutex;
    std::condition_variable changed;
    int waiting = 0;
    bool released = false;
};

thread_local AdmissionGate * old_request_gate = nullptr;

}  // namespace

namespace suzu {

void wait_before_score_admission() {
    if (auto * gate = old_request_gate) {
        std::unique_lock<std::mutex> lock(gate->mutex);
        ++gate->waiting;
        gate->changed.notify_all();
        gate->changed.wait(lock, [&] { return gate->released; });
    }
}

}  // namespace suzu

int main() {
    using namespace suzu;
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
    auto wait_ready = [&] {
        std::unique_lock<std::mutex> lock(ready_mutex);
        return ready_changed.wait_for(lock, kWait, [&] { return engine.is_ready(); });
    };

    EngineConfig cfg;
    cfg.model_path = model;
    cfg.vocab_path = vocab;
    cfg.n_threads = 1;
    cfg.idle_unload_sec = 0;
    engine.set_config(cfg);
    engine.set_enabled(true);
    if (!wait_ready()) {
        std::fputs("FAIL: 初始模型未就绪\n", stderr);
        return 1;
    }

    const std::vector<std::string> cands = {"我们", "他们"};
    const std::string warm_context = "今天阳光很好";
    const std::string cold_context = "昨天大雨不停";
    AdmissionGate gate;
    auto submit_old = [&](const std::string & context) {
        return std::async(std::launch::async, [&, context] {
            old_request_gate = &gate;
            return engine.score(context, cands, 0);
        });
    };
    auto warm_old = submit_old(warm_context);
    auto cold_old = submit_old(cold_context);

    bool parked;
    {
        std::unique_lock<std::mutex> lock(gate.mutex);
        parked = gate.changed.wait_for(lock, kWait, [&] { return gate.waiting == 2; });
    }

    int failures = 0;
    auto check = [&](bool ok, const char * message) {
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s\n", message);
        }
    };
    check(parked, "两条旧请求均应停在分词后、检查缓存前");
    if (parked) {
        // 改加载配置以换模型实例，保留词元编号，使旧请求确实能匹配新实例的预热缓存键。
        cfg.n_threads = 2;
        engine.set_config(cfg);
        engine.set_enabled(true);
        check(wait_ready(), "新模型应在旧请求放行前就绪");
        if (failures == 0) {
            const auto fresh = engine.score(warm_context, cands, 0);
            const auto cached = engine.score(warm_context, cands, 0);
            check(fresh.status == ScoreStatus::Ok && !fresh.cache_hit, "新模型应能计算并写入缓存");
            check(cached.status == ScoreStatus::Ok && cached.cache_hit, "旧请求对应的新模型缓存键应已命中");
        }
    }

    const auto before = engine.stats();
    {
        std::lock_guard<std::mutex> lock(gate.mutex);
        gate.released = true;
        gate.changed.notify_all();
    }
    const auto warm_result = warm_old.get();
    const auto cold_result = cold_old.get();
    const auto after = engine.stats();
    check(warm_result.status == ScoreStatus::Loading && !warm_result.cache_hit && warm_result.scores.empty(),
          "有同键缓存的旧请求应返回 Loading，不得读取新模型的缓存结果");
    check(cold_result.status == ScoreStatus::Loading && cold_result.scores.empty(),
          "无缓存的旧请求应返回 Loading，不得交给新模型");
    check(after.cache_hits == before.cache_hits, "旧请求不得命中新模型缓存");
    check(engine.queue_length() == 0 && after.queue_ms.count() == before.queue_ms.count(),
          "旧请求不得留在队列中或被工作线程取走");
    if (failures == 0) {
        const auto fresh_cold = engine.score(cold_context, cands, 0);
        check(fresh_cold.status == ScoreStatus::Ok && !fresh_cold.cache_hit,
              "新请求应能计算此前无缓存的输入");
    }

    if (failures == 0) {
        // 主动异步任务不能被后续同批请求挤掉。固定第一条处于执行中，再检查去重和排队。
        const auto start = engine.stats().queue_ms.count();
        engine.set_fault_injection({100, true, true});
        const std::vector<std::string> contexts{"正在输入前段", "正在输入原词", "正在输入后段"};
        check(engine.score_async(contexts[0], cands).status == ScoreStatus::Timeout, "异步提交应立即返回");
        const auto deadline = std::chrono::steady_clock::now() + kWait;
        while (!engine.job_running() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        engine.set_fault_injection({});
        for (const auto & ctx : contexts) {
            engine.score_async(ctx, cands);
            engine.score_async(ctx, cands);
        }
        while ((engine.job_running() || engine.queue_length()) && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        for (const auto & ctx : contexts)
            check(engine.score_async(ctx, cands, false).cache_hit, "前段、原词和后段均应进入缓存");
        check(engine.stats().queue_ms.count() == start + 3, "同一请求排队或运行期间不得重复提交");
        check(engine.score_async("没有提交过", cands, false).status == ScoreStatus::Busy, "只查缓存不能发起新请求");
    }
    if (failures == 0) std::puts("PASS: 新模型就绪后，有缓存和无缓存的旧请求均未进入缓存或队列");
    return failures == 0 ? 0 : 1;
}
