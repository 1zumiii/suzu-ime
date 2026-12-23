// 按键跟不跟得上手速。每个按键都要等模型给候选排序，编码越长等得越久；连着打得比这更快时，按键会排起队来，
// 手停了候选还在一个个往外蹦。前端报告按键晚到了多久，这里据此决定这一键要不要先不等模型
#pragma once

#include <algorithm>
#include <chrono>

namespace suzu::input {

class KeyPace {
public:
    using Time = std::chrono::steady_clock::time_point;
    using Ms = std::chrono::milliseconds;

    // 一个编辑编码的键开始处理。late 是它从按下到现在已过了多久；前端没有报告时为 0，这时不会开始跳过模型。
    // 返回 true 表示先不等模型。开始跳过以后，打得仍比排一次序快就一直跳过，免得一键快一键慢
    bool arrive(Time now, Ms late) {
        const Time pressed = now - std::clamp(late, Ms(0), Ms(5000));
        gap_ = std::max(Ms(0), std::chrono::duration_cast<Ms>(pressed - pressed_));
        pressed_ = pressed;
        holding_ = late >= kLate || (holding_ && gap_ < cost_);
        return holding_;
    }
    // 带模型排一次序用了多久
    void ranked(Ms cost) { cost_ = cost; }
    // 跳过之后等多久没有新的键，就用模型补排一次：比两键的间隔长一些，免得又挡住下一键
    Ms settle() const { return std::clamp(gap_ * 3 / 2, Ms(80), Ms(250)); }

private:
    static constexpr Ms kLate{40};
    Time pressed_{};
    Ms gap_{0}, cost_{0};
    bool holding_ = false;
};

}  // namespace suzu::input
