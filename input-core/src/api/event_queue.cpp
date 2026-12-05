#include "api/event_queue.h"

#include <utility>

namespace suzu::input {

void EventQueue::post(SuzuEventType type, SuzuSession * session, std::string detail) {
    if (!callback_) return;
    std::lock_guard<std::mutex> lk(mu_);
    if (stopping_) return;
    queue_.push_back(Event{type, session, std::move(detail)});
    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });   // 第一次投递时才起线程
    cv_.notify_one();
}

void EventQueue::stop() {
    std::thread t;
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopping_ = true;
        t = std::move(thread_);
        cv_.notify_one();
    }
    if (t.joinable()) t.join();
}

void EventQueue::run() {
    std::unique_lock<std::mutex> lk(mu_);
    while (true) {
        cv_.wait(lk, [this] { return stopping_ || !queue_.empty(); });
        if (queue_.empty()) return;   // stopping_ 且已投完
        Event e = std::move(queue_.front());
        queue_.pop_front();
        lk.unlock();
        callback_(user_data_, e.type, e.session, e.detail.empty() ? nullptr : e.detail.c_str());
        lk.lock();
    }
}

}  // namespace suzu::input
