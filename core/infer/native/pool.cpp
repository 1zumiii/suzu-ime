#include "infer/native/pool.h"

#include <algorithm>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif
#if defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace suzu::nn {

namespace {

inline void cpu_relax() {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#elif defined(__aarch64__) && !defined(_MSC_VER)
    __asm__ __volatile__("isb");   // yield 在多数 arm64 核上是空操作
#endif
}

}  // namespace

void Job::work() {
    const uint32_t n_phases = (uint32_t)chunks_.size();
    [[maybe_unused]] int spins = 0;
    for (;;) {
        uint64_t t = ticket_.load(std::memory_order_acquire);
        uint32_t phase = (uint32_t)(t >> 32);
        if (phase >= n_phases) return;
        if ((uint32_t)t >= chunks_[phase]) {   // 这一阶段的块已领完，等下一阶段
#if defined(_WIN32)
            // 不让出：CPU 占满时 Windows 会把整个时间片给别的进程，一次打分从约 4 ms 变成约 19 ms
            cpu_relax();
#else
            if (++spins < 2000) cpu_relax();
            else std::this_thread::yield();
#endif
            continue;
        }
        t = ticket_.fetch_add(1, std::memory_order_acq_rel);
        phase = (uint32_t)(t >> 32);
        if (phase >= n_phases) return;
        const uint32_t chunk = (uint32_t)t;
        if (chunk >= chunks_[phase]) continue;
        spins = 0;
        run_chunk(phase, chunk);
        if (done_.fetch_add(1, std::memory_order_acq_rel) + 1 < chunks_[phase]) continue;
        // 这一阶段做完：由本线程开启下一阶段
        uint32_t next = phase + 1;
        if (next < n_phases && !enter(next)) {
            aborted_.store(true, std::memory_order_relaxed);
            next = n_phases;
        }
        done_.store(0, std::memory_order_relaxed);
        ticket_.store((uint64_t)next << 32, std::memory_order_release);
    }
}

Pool::Pool(int size, int poll) : poll_(std::max(0, std::min(100, poll))) {
    for (int i = 1; i < size; i++) threads_.emplace_back([this] { worker(); });
}

Pool::~Pool() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
        gen_.fetch_add(1, std::memory_order_release);
    }
    cv_.notify_all();
    for (auto & t : threads_) t.join();
}

void Pool::worker() {
    uint64_t seen = 0;
    for (;;) {
        // poll > 0：先自旋一段再睡。默认 0，空闲时不耗电
        for (int i = 0; i < poll_ * 4096 && gen_.load(std::memory_order_acquire) == seen; i++) cpu_relax();
        Job * job = nullptr;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || gen_.load(std::memory_order_relaxed) != seen; });
            if (stop_) return;
            seen = gen_.load(std::memory_order_relaxed);
            if (!job_ || slots_ <= 0) continue;   // 来晚了，或这次用不着这么多线程
            slots_--;
            active_.fetch_add(1, std::memory_order_relaxed);
            job = job_;
        }
        job->work();
        active_.fetch_sub(1, std::memory_order_release);
    }
}

void Pool::run(Job & job, int n_threads) {
    const int helpers = std::min(n_threads - 1, (int)threads_.size());
    if (helpers <= 0) { job.work(); return; }
    boost_begin();
    {
        std::lock_guard<std::mutex> lk(mu_);
        job_ = &job;
        slots_ = helpers;
        gen_.fetch_add(1, std::memory_order_release);
    }
    if (helpers == (int)threads_.size()) cv_.notify_all();
    else for (int i = 0; i < helpers; i++) cv_.notify_one();
    job.work();
    {
        std::lock_guard<std::mutex> lk(mu_);
        job_ = nullptr;
    }
    // 已加入的线程看到最后阶段结束就退出，之后 job 才能销毁
    while (active_.load(std::memory_order_acquire) != 0) cpu_relax();
    boost_end();
}

// macOS 上新线程不继承创建者的 QoS。解码期间把工作线程提到调用线程的 QoS，解码完撤销：
// 输入时打分不被降到能效核，空闲时按系统默认调度
void Pool::boost_begin() {
#if defined(__APPLE__)
    const qos_class_t qos = qos_class_self();
    if (qos == QOS_CLASS_UNSPECIFIED || qos == QOS_CLASS_DEFAULT) return;
    for (auto & t : threads_)
        if (pthread_override_t o = pthread_override_qos_class_start_np(t.native_handle(), qos, 0)) overrides_.push_back(o);
#endif
}

void Pool::boost_end() {
#if defined(__APPLE__)
    for (void * o : overrides_) pthread_override_qos_class_end_np(static_cast<pthread_override_t>(o));
    overrides_.clear();
#endif
}

}  // namespace suzu::nn
