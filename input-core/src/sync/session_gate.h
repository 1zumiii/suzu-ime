// 蓝牙同步与离线同步共用：同一时间只有一方合并词库。拿不到就返回，不排队（ime-303）。
#pragma once

#include <atomic>
#include <memory>

namespace suzu::input::sync {

class SessionGate {
public:
    // 析构时放开，可以交给别的线程。没拿到时为空
    class Pass {
    public:
        explicit Pass(SessionGate * g = nullptr) : g_(g) {}
        Pass(Pass && o) noexcept : g_(o.g_) { o.g_ = nullptr; }
        Pass & operator=(Pass && o) noexcept {
            if (this != &o) { drop(); g_ = o.g_; o.g_ = nullptr; }
            return *this;
        }
        ~Pass() { drop(); }
        explicit operator bool() const { return g_ != nullptr; }

    private:
        void drop() { if (g_) g_->taken_ = false; g_ = nullptr; }
        SessionGate * g_;
    };

    Pass try_enter() { return Pass(taken_.exchange(true) ? nullptr : this); }

private:
    std::atomic<bool> taken_{false};
};

}  // namespace suzu::input::sync
