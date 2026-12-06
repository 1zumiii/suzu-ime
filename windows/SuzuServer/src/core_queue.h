#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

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
  bool Enqueue(std::function<void()> task);

  // 还在接收任务（已启动、未开始停止）。
  bool IsRunning();

 private:
  void WorkerLoop();

  size_t max_depth_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> queue_;
  bool running_ = false;
  bool stopping_ = false;
  std::thread worker_;
};

}  // namespace suzu::win::server
