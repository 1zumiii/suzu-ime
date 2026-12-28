// 原生引擎的常驻线程池与一次解码的分阶段调度。
//
// 一次解码是一串阶段，每个阶段切成若干块，线程按“票”领块：票是（阶段号，下一块），原子加一即领到。
// 阶段的最后一块由谁做完，就由谁开启下一阶段。没有“所有线程到齐”的屏障，所以醒得晚、被系统抢占或跑在小核上的
// 线程只影响自己手里那一块；调用线程不等工作线程醒来就开始算。
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include "infer/infer.h"

namespace suzu::nn {

class Job {
public:
    virtual ~Job() = default;

    // 参与计算，直到全部阶段做完或被中止
    void work();
    bool aborted() const { return aborted_.load(std::memory_order_relaxed); }

protected:
    // 由子类在开始前设好：各阶段的块数（都大于 0）
    std::vector<uint32_t> chunks_;
    void start() { aborted_ = false; done_ = 0; ticket_.store(0, std::memory_order_release); }

    virtual void run_chunk(uint32_t phase, uint32_t chunk) = 0;
    // 开启 phase 之前调用一次（此刻没有别的线程在算）；返回 false 中止
    virtual bool enter(uint32_t phase) = 0;

private:
    alignas(64) std::atomic<uint64_t> ticket_{0};
    alignas(64) std::atomic<uint32_t> done_{0};
    std::atomic<bool> aborted_{false};
};

class Pool final : public infer::Threads {
public:
    Pool(int size, int poll);   // size 含调用线程
    ~Pool() override;
    void run(Job & job, int n_threads);

private:
    void worker();
    void boost_begin();
    void boost_end();

    std::vector<std::thread> threads_;
    std::vector<void *> overrides_;   // 仅 Apple：解码期间的 QoS 提升
    std::mutex mu_;
    std::condition_variable cv_;
    Job * job_ = nullptr;
    int slots_ = 0;                   // 这次解码还可以加入几个工作线程
    bool stop_ = false;
    std::atomic<uint64_t> gen_{0};
    std::atomic<int> active_{0};
    int poll_ = 0;
};

}  // namespace suzu::nn
