// 事件投递：suzu_core.h 约定事件回调在核心的内部线程上触发。这里用一个线程按顺序投递，
// 投递方（按键路径、熔断器）只入队不等待。stop 会先投完已入队的事件再返回。
#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "suzu_core.h"

namespace suzu::input {

class EventQueue {
public:
    EventQueue(SuzuEventCallback callback, void * user_data) : callback_(callback), user_data_(user_data) {}
    ~EventQueue() { stop(); }
    EventQueue(const EventQueue &) = delete;
    EventQueue & operator=(const EventQueue &) = delete;

    // 没有回调时什么都不做。detail 为空串时回调收到 NULL
    void post(SuzuEventType type, SuzuSession * session = nullptr, std::string detail = std::string());
    // 过一会儿再投递。只留最近的一个，新的顶掉还没到时间的
    void post_later(std::chrono::milliseconds delay, SuzuEventType type, std::string detail);
    void stop();

private:
    struct Event {
        SuzuEventType type;
        SuzuSession * session;
        std::string detail;
    };
    void run();
    void start_locked();

    const SuzuEventCallback callback_;
    void * const user_data_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Event> queue_;
    std::optional<std::pair<std::chrono::steady_clock::time_point, Event>> later_;
    std::thread thread_;
    bool stopping_ = false;
};

}  // namespace suzu::input
