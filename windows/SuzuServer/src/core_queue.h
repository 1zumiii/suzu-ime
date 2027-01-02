#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace suzu::win::server {

class CoreQueue {
 public:
  explicit CoreQueue(size_t max_depth = 64);
  ~CoreQueue();

  CoreQueue(const CoreQueue&) = delete;
  CoreQueue& operator=(const CoreQueue&) = delete;

  void Start();
  void Stop();

  // Enqueues work to run serially on the core thread.
  // Returns false if the queue is stopped or full.
  // name 是任务的名称，做得太久时写进日志。
  bool Enqueue(std::function<void()> task, std::string name = "task");

  // 正在执行的任务：第几个、名称、已经用了多少毫秒，后面还排着几个。空闲时名称为空。
  struct Running {
    unsigned long long id = 0;
    std::string name;
    long long ms = 0;
    size_t waiting = 0;
  };
  Running Current();

  // 还在接收任务（已启动、未开始停止）。
  bool IsRunning();

 private:
  void WorkerLoop();

  size_t max_depth_;
  std::mutex mu_;
  std::condition_variable cv_;
  struct Task {
    std::function<void()> run;
    std::string name;
  };
  std::deque<Task> queue_;
  std::string current_;
  unsigned long long done_ = 0;
  std::chrono::steady_clock::time_point started_;
  bool running_ = false;
  bool stopping_ = false;
  std::thread worker_;
};

template <typename T, typename Fn>
bool RunBoundedOnQueue(CoreQueue& queue,
                       const char* name,
                       std::chrono::milliseconds timeout,
                       Fn&& fn,
                       T& out) {
  auto prom = std::make_shared<std::promise<T>>();
  auto fut = prom->get_future();
  auto abandoned = std::make_shared<std::atomic<bool>>(false);
  const bool queued = queue.Enqueue(
      [prom, abandoned, fn = std::forward<Fn>(fn)]() mutable {
        if (abandoned->load(std::memory_order_acquire)) return;
        try {
          prom->set_value(fn());
        } catch (...) {
        }
      },
      name);
  if (!queued) return false;
  if (fut.wait_for(timeout) != std::future_status::ready) {
    abandoned->store(true, std::memory_order_release);
    return false;
  }
  try {
    out = fut.get();
    return true;
  } catch (...) {
    return false;
  }
}

}  // namespace suzu::win::server
