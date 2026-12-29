#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>

#include "util/json_lite.h"

namespace suzu::win::server {

// 停在英文时的两个辅助开关，规则与 Mac 的 FocusHint.swift、EnglishIdleTimer.swift 相同。
// 时间都由调用方传入，单位毫秒，取 GetTickCount64：电脑睡眠的时间也算在内。
struct EnglishPrefs {
  bool focus_hint = false;   // 切框英文提示
  bool idle_revert = false;  // 英文闲置自动切回中文
};

// 设置程序写的 state\input_prefs.json。内容有误时两项都关闭。
inline EnglishPrefs ParseEnglishPrefs(const std::string& text) {
  EnglishPrefs prefs;
  std::vector<std::pair<std::string, suzu::input::json::Value>> fields;
  std::string error;
  if (!suzu::input::json::parse_flat_object(text, &fields, &error)) return prefs;
  for (const auto& [key, value] : fields) {
    const bool on = value.kind == suzu::input::json::Value::Bool && value.b;
    if (key == "englishFocusHint") prefs.focus_hint = on;
    if (key == "englishIdleRevert") prefs.idle_revert = on;
  }
  return prefs;
}

// 同一个文件里的候选窗大小：显示成主题原本大小的多少倍。没有写或内容有误时是 1。
inline float ParseWindowScale(const std::string& text) {
  std::vector<std::pair<std::string, suzu::input::json::Value>> fields;
  std::string error;
  float scale = 1.0f;
  if (!suzu::input::json::parse_flat_object(text, &fields, &error)) return scale;
  for (const auto& [key, value] : fields) {
    if (key == "windowScale" && value.kind == suzu::input::json::Value::Number && std::isfinite(value.num)) {
      scale = static_cast<float>(std::clamp(value.num, 0.7, 1.5));
    }
  }
  return scale;
}

// 焦点落进输入框时，停在英文就提示一下。中文是常态，不提示。
class FocusHint {
 public:
  // 一直停在英文时，同一个应用里过这么久才再提示
  static constexpr uint64_t kAgainMs = 600 * 1000;

  // 用户切换了中英文。切到英文时已经看到提示，这个应用里不用再说；切回中文后重新算。
  void Switched(const std::string& app, bool ascii, uint64_t now) {
    shown_.clear();
    if (ascii) shown_[app] = now;
  }

  // 返回 true 时算作已经提示。正在组字、已按过键、不在输入框里这几条由输入法组件先判断，不会问到这里。
  bool Claim(const std::string& app, bool ascii, uint64_t now) {
    if (!ascii) return false;
    const auto it = shown_.find(app);
    if (it != shown_.end() && now - it->second < kAgainMs) return false;
    shown_[app] = now;
    return true;
  }

 private:
  std::map<std::string, uint64_t> shown_;
};

// 停在英文、十分钟没有按键，就该切回中文。
class EnglishIdle {
 public:
  static constexpr uint64_t kTimeoutMs = 600 * 1000;

  // 中英状态变了或又看了一次。刚进英文时开始计时。
  void Update(bool ascii, uint64_t now) {
    if (ascii && !ascii_) last_ = now;
    ascii_ = ascii;
  }
  void KeyAt(uint64_t when) {
    if (when > last_) last_ = when;
  }
  // 停在英文时才打开开关，从打开那一刻算起。
  void SetEnabled(bool enabled, uint64_t now) {
    if (enabled && !enabled_) last_ = now;
    enabled_ = enabled;
  }
  // 到点的时刻，0 表示不用等。
  uint64_t DueAt() const { return enabled_ && ascii_ ? last_ + kTimeoutMs : 0; }
  bool Expired(uint64_t now) const { return DueAt() != 0 && now >= DueAt(); }

 private:
  bool enabled_ = false;
  bool ascii_ = false;
  uint64_t last_ = 0;
};

}  // namespace suzu::win::server
