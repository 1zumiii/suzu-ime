// AI 熔断器：AI 出问题时少发或不发模型请求，按纯 Rime 输入，保证基础打字不断。
//
// 三种情况分开处理，性能问题不升级成生命周期故障：
//   交互超时：一次请求等满 40/70 ms 时限。这次按键按 Rime 原序，只计数，什么都不停。
//           引擎按近期每次解码、每个词元的耗时估计，本来就算不完的请求（长句）超时按 Deferred 报：
//           属于超预算，后台算完补刷，不计入连续超时。
//   机器忙：连续 soft_threshold 次超时，但工作线程仍在推进。暂停模型请求与预解码，模型留在内存里。
//           暂停从 pause_first_ms 起，连续再忙就翻倍，最长 pause_max_ms。暂停结束后的下一次请求是试探：
//           拿到结果就恢复正常、暂停时长清零；又超时就立刻进入下一档暂停。不依赖输入框激活，也不后台轮询。
//   疑似卡死：超时时工作线程上的任务已经 hang_ms 没有任何进展（解码心跳不动）。关上故障闸门，
//           新请求立即返回，并请求取消该任务。模型资源只归工作线程所有，任务退出前不释放。
//           任务退出（取消成功或终于算完）后的下一次请求或激活时解除闸门，先暂停 pause_max_ms 再试探。
//           任务一直不退出就保持纯 Rime 输入，直到进程退出。
//   崩溃：进程在 AI 开着时没有干净退出。靠状态目录里的运行标记跨进程判断：启动时写 'A'（AI 开着）或
//         'R'（AI 关着），干净退出写 'C'，计划内退出（升级、SIGTERM）写 'P'。下次启动读到 'A' 就记一次崩溃。
//         连续 crash_threshold 次就熔断：关掉 AI，之后再崩溃也不再计数，所以不会循环崩溃。
//         AI 开着连续运行满 stable_ms 才把计数清零。只有手动恢复或换了新构建才解除。
//         崩溃熔断由设置开关控制（crash_trip，默认关）：关着时只记累计崩溃数，不熔断，已有的崩溃熔断随即解除。
//
// 跨进程只保存崩溃相关的状态与累计计数（state_dir/suzu_ai_breaker.txt，原子替换），
// 而且只在开关、崩溃熔断、恢复、卡死这类少见的时刻写盘。忙和超时只在内存里。
//
// 线程：除 mark_planned_exit 外的成员函数都加锁，可在任意线程调用。hooks 在锁内调用，不能回调本对象。
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

namespace suzu::input {

struct BreakerPolicy {
    uint32_t crash_threshold = 3;
    uint32_t soft_threshold = 6;               // 连续超时次数，到了就暂停
    int64_t pause_first_ms = 5 * 1000;         // 5、10、20、40、60 秒
    int64_t pause_max_ms = 60 * 1000;
    int64_t hang_ms = 10 * 1000;               // 任务这么久没有进展才算疑似卡死
    int64_t stable_ms = 10 * 60 * 1000;
    bool crash_trip = true;                    // 是否启用崩溃熔断；核心按设置项 suzu_ai/crash_breaker 传入
};

enum class BreakerTrip : int32_t { None = 0, Crashes = 1, Stalled = 2 };   // 与 SuzuTripReason 取值相同

enum class BreakerOutcome { Ok, Timeout, Deferred, Other };   // 与引擎的 WaitOutcome 一一对应

struct BreakerStatus {
    bool available = false;      // 本构建含推理核心
    bool user_enabled = true;
    bool allowed = false;        // available && user_enabled && 没有因崩溃熔断
    BreakerTrip trip = BreakerTrip::None;
    uint32_t consecutive_crashes = 0;
    uint32_t consecutive_timeouts = 0;
    int64_t tripped_at_unix_ms = 0;
    bool busy = false;           // 正在暂停（机器忙）
    int64_t busy_until_unix_ms = 0;
    uint32_t pause_level = 0;    // 连续暂停了几档，决定下一次暂停多久
    // 累计，只用于诊断
    uint64_t total_crashes = 0;
    uint64_t total_trips = 0;
    uint64_t total_timeouts = 0;
    uint64_t total_pauses = 0;
    uint64_t total_stalls = 0;
    bool persisted = true;       // 状态目录可写
};

class AiBreaker {
public:
    struct Hooks {
        std::function<int64_t()> now_ms;        // Unix 毫秒；为空时用系统时钟
        std::function<void(bool)> apply;        // 是否允许模型请求（用户开关、崩溃熔断），交给引擎
        std::function<void(int64_t)> pause;     // 暂停模型请求这么多毫秒，0 = 取消暂停
        std::function<void(bool)> set_fault;    // 故障闸门；打开时引擎请求取消正在算的任务
        std::function<double()> stall_ms;       // 正在算的任务多久没有进展，没有任务为 0
        std::function<bool()> job_running;      // 工作线程是否还在算任务
        std::function<void()> changed;          // 对外可见的状态变了
    };

    AiBreaker(std::string state_dir, std::string build_id, bool available, BreakerPolicy policy, Hooks hooks);
    ~AiBreaker();
    AiBreaker(const AiBreaker &) = delete;
    AiBreaker & operator=(const AiBreaker &) = delete;

    // 进程启动时调用一次：读入状态，判断上一次是否在 AI 开着时崩溃，写运行标记，并把结果交给 apply。
    // 状态目录不可写时返回 false，熔断照常在内存里工作，只是不能跨进程计数。
    bool start();

    void on_outcome(BreakerOutcome outcome);   // 每次带时限的模型请求返回时
    void on_activate();                        // 输入框获得焦点
    void set_user_enabled(bool enabled);
    // 设置里切换崩溃熔断。关掉时解除已有的崩溃熔断并清零连续崩溃计数
    void set_crash_trip(bool on);
    // 手动恢复：清零崩溃计数、解除崩溃熔断与暂停。卡住的任务还没退出时故障闸门保持关闭
    void reset();

    // 正常退出：运行标记写 'C'。之后不再写运行标记
    void clean_exit();
    // 计划内退出来不及走 clean_exit 时调用（信号处理函数里）。只对预先打开的文件做一次 pwrite，异步信号安全
    void mark_planned_exit() noexcept;

    BreakerStatus status() const;
    std::string diagnostics_json() const;      // 一个 JSON 对象，只含计数、状态与时刻

    static const char * state_file_name() { return "suzu_ai_breaker.txt"; }
    static const char * run_file_name() { return "suzu_ai_run"; }

private:
    int64_t now() const;
    bool allowed_locked() const;
    bool active_locked() const;                // 熔断器此刻在管模型请求：可用、用户开着、没有崩溃熔断、没退出
    void sync_allowed_locked(bool notify);
    void start_pause_locked();
    void clear_pause_locked();
    void enter_stall_locked();
    void try_recover_stall_locked();
    void write_marker(char m) noexcept;
    bool save_locked();
    void load_locked();
    void maybe_mark_stable_locked();
    void notify_locked();

    const std::string state_dir_;
    const std::string build_id_;
    const bool available_;
    const BreakerPolicy policy_;
    const Hooks hooks_;

    mutable std::mutex mu_;
    BreakerStatus st_;
    bool crash_trip_ = true;
    bool probing_ = false;       // 暂停结束后的下一次结果是试探
    bool started_ = false;
    bool exited_ = false;
    bool last_allowed_ = false;
    bool applied_once_ = false;
    int64_t allowed_since_ = 0;
    std::string saved_build_;
    std::atomic<int> run_fd_{-1};
};

}  // namespace suzu::input
