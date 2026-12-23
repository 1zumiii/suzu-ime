#pragma once

#include <cstdint>

namespace suzu::win::tip {

// 按键轮到处理时已经晚了多久。上一键还在等模型排序时，后面的键在应用的消息队列里排队。
// 核心据此先不等模型，手停下来再补排（SUZU_CMD_KEY_LATE）。时间都用 GetTickCount 的毫秒数。
class KeyLag {
 public:
  // pressed 取 GetMessageTime。返回晚到的毫秒数，没有排队时为 0。
  int32_t Begin(uint32_t pressed, uint32_t now) noexcept {
    int32_t late = 0;
    const int32_t age = static_cast<int32_t>(now - pressed);
    // 上一键处理完之前就按下的才算排队。有的宿主转发按键时消息时间不更新，与上一键相同就不可信。
    if (seen_ && pressed != pressed_ && age >= 0 && age < 5000 &&
        static_cast<int32_t>(finished_ - pressed) > 0) {
      late = age;
    }
    // 上一键处理得久，刚处理完这一键就到了：多半已经在等。
    if (seen_ && took_ > 50 && now - finished_ <= 16 && late < 50) late = 50;
    pressed_ = pressed;
    began_ = now;
    return late;
  }
  // 返回这一键处理了多久。
  uint32_t End(uint32_t now) noexcept {
    seen_ = true;
    finished_ = now;
    return took_ = now - began_;
  }
  // 按键之外的补排也会让后面的键排队。
  void Busy(uint32_t from, uint32_t now) noexcept {
    finished_ = now;
    took_ = now - from;
  }

 private:
  bool seen_ = false;
  uint32_t pressed_ = 0, began_ = 0, finished_ = 0, took_ = 0;
};

}  // namespace suzu::win::tip
