#include "core_queue.h"

namespace suzu::win::server {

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

bool CoreQueue::Enqueue(std::function<void()> task) {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_ || stopping_ || queue_.size() >= max_depth_) {
      return false;
    }
    queue_.push_back(std::move(task));
  }
  cv_.notify_one();
  return true;
}

void CoreQueue::WorkerLoop() {
  for (;;) {
    std::function<void()> task;
    {
      std::unique_lock<std::mutex> lock(mu_);
      cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
      if (stopping_ && queue_.empty()) {
        return;
      }
      task = std::move(queue_.front());
      queue_.pop_front();
    }
    if (task) {
      task();
    }
  }
}

}  // namespace suzu::win::server
