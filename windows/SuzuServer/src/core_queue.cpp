#include "core_queue.h"

#include <cstdio>

namespace suzu::win::server {

namespace {
constexpr long long kSlowTaskMs = 500;
}

CoreQueue::CoreQueue(size_t max_depth) : max_depth_(max_depth) {}

CoreQueue::~CoreQueue() { Stop(); }

void CoreQueue::Start() {
  std::lock_guard<std::mutex> lock(mu_);
  if (running_) {
    return;
  }
  stopping_ = false;
  running_ = true;
  worker_ = std::thread(&CoreQueue::WorkerLoop, this);
}

void CoreQueue::Stop() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_) {
      return;
    }
    // 丢掉还没执行的任务（可能有耗时的部署、同步，退出时不该再跑）。排队方若在
    // future.get() 上等，会收到 broken_promise，RunOnCoreQueue 会接住当作失败。
    stopping_ = true;
    queue_.clear();
  }
  cv_.notify_all();
  if (worker_.joinable()) {
    worker_.join();
  }
  std::lock_guard<std::mutex> lock(mu_);
  running_ = false;
}

bool CoreQueue::Enqueue(std::function<void()> task, std::string name) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_ || stopping_ || queue_.size() >= max_depth_) {
      return false;
    }
    queue_.push_back({std::move(task), std::move(name)});
  }
  cv_.notify_one();
  return true;
}

bool CoreQueue::IsRunning() {
  std::lock_guard<std::mutex> lock(mu_);
  return running_ && !stopping_;
}

CoreQueue::Running CoreQueue::Current() {
  std::lock_guard<std::mutex> lock(mu_);
  if (current_.empty()) return {done_, {}, 0, queue_.size()};
  return {done_, current_,
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - started_).count(),
          queue_.size()};
}

void CoreQueue::WorkerLoop() {
  for (;;) {
    Task task;
    {
      std::unique_lock<std::mutex> lock(mu_);
      cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
      if (stopping_ && queue_.empty()) {
        return;
      }
      task = std::move(queue_.front());
      queue_.pop_front();
      current_ = task.name;
      started_ = std::chrono::steady_clock::now();
    }
    if (task.run) {
      task.run();
    }
    long long ms = 0;
    {
      std::lock_guard<std::mutex> lock(mu_);
      ms = std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - started_).count();
      current_.clear();
      ++done_;
    }
    // 所有程序的按键都在这里排队：一个任务久了，到处都打不了字
    if (ms >= kSlowTaskMs) {
      std::fprintf(stderr, "[suzu_server] stage=queue slow_task=%s ms=%lld\n", task.name.c_str(), ms);
      std::fflush(stderr);
    }
  }
}

}  // namespace suzu::win::server
