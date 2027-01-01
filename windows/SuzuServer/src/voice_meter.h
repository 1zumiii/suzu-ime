#pragma once

#include <array>
#include <cstdint>
#include <mutex>

namespace suzu::win {

// 声波的数据。录音线程写，画候选框提示的线程读
class VoiceMeter {
 public:
  enum class Mode { kStill, kLive, kSettling };  // 麦克风还没打开；正在听；说完了，等最后一句
  static constexpr int kCount = 32;
  static constexpr double kBlockMs = 80;  // 每块录音对应一格

  struct View {
    Mode mode = Mode::kStill;
    std::array<float, kCount> levels{};  // 从新到旧，0～1
    uint64_t changed_ms = 0;             // 最近一格到达，或转入当前状态的时间
  };

  static VoiceMeter& Get() {
    static VoiceMeter meter;
    return meter;
  }
  void Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    view_ = {};
  }
  void Push(float level, uint64_t now_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (view_.mode == Mode::kSettling) return;
    view_.mode = Mode::kLive;
    for (int i = kCount - 1; i > 0; --i) view_.levels[i] = view_.levels[i - 1];
    view_.levels[0] = level;
    view_.changed_ms = now_ms;
  }
  void Settle(uint64_t now_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    view_.mode = Mode::kSettling;
    view_.changed_ms = now_ms;
  }
  View Now() {
    std::lock_guard<std::mutex> lock(mutex_);
    return view_;
  }

 private:
  std::mutex mutex_;
  View view_;
};

}  // namespace suzu::win
