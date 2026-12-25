#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "suzu/render/types.h"

namespace suzu::render {

namespace json {
struct Value;
}  // namespace json

struct DisplayList;
struct PixelInk;
struct SceneFrame;
struct SceneTheme;

// 换选时的动法：直接跳过去、滑过去、原地亮起（含残辉）
enum class SceneSelectStyle : uint8_t { kJump = 0, kSlide = 1, kGlow = 2 };

// 滑动手感：顺滑、轻弹、干脆
enum class SceneSelectFeel : uint8_t { kSmooth = 0, kBounce = 1, kSnappy = 2 };

// 换选时“亮一下”的瞬时增量
struct SceneSelectPulse {
  float duration = 0.25f;       // 持续时长（秒）
  float outline_bloom = 0.0f;   // 描边泛光增量 [0, 8]
  float glow = 0.0f;            // 材质自发光增量 [0, 8]
  float scale = 0.0f;           // 轻弹缩放增量 [0, 0.25]

  bool Active() const noexcept { return outline_bloom > 0.0f || glow > 0.0f || scale > 0.0f; }
};

struct SceneSelectTransition {
  SceneSelectStyle style = SceneSelectStyle::kJump;
  float duration = 0.18f;   // 滑动时长（秒）
  SceneSelectFeel feel = SceneSelectFeel::kSmooth;
  float rise = 0.05f;       // 原地亮起时长（秒）
  float fade = 0.35f;       // 原地残辉时长（秒）
  float snap_after = 0.6f;  // 过渡进行中卡住超过此秒数直接到位
  SceneSelectPulse pulse{};

  bool Active() const noexcept { return style != SceneSelectStyle::kJump || pulse.Active(); }
};

struct SceneTransitions {
  bool present = false;
  SceneSelectTransition select{};
  float speed = 1.0f;  // 跟随 SceneAdjust::speed，为 0 时直接到位
};

// 换选过渡时按选中框（含残辉）覆盖区域逐像素给文字分色
struct SceneTextSpot {
  RectF rect{};       // 场景画布坐标（已含 origin_x / origin_y）
  float corner = 0.0f;
  float weight = 0.0f;  // [0, 1]
};

struct SceneTextSlide {
  static constexpr int kMaxSpots = 8;
  bool active = false;
  int origin_x = 0, origin_y = 0;
  int spot_count = 0;
  std::array<SceneTextSpot, kMaxSpots> spots{};
};

// 跨帧保存换选过渡进度（滑动、原地亮起与残辉、亮一下），由画布持有
class SceneMotionState {
 public:
  struct Trail {
    RectF rect{};
    float corner = 0.0f;
    float intensity = 0.0f;
  };
  static constexpr int kMaxTrails = 7;

  struct Output {
    bool has_highlight = false;
    RectF rect{};
    float corner = 0.0f;
    float intensity = 1.0f;  // glow 时当前选中框的亮起进度 [0, 1]
    float pulse = 0.0f;      // “亮一下”当前包络强度 [0, 1]
    int trail_count = 0;
    std::array<Trail, kMaxTrails> trails{};
    bool settling = false;
  };

  void Reset() noexcept;
  // 推进一步，计算当前帧的选中框位置/亮度、残辉列表、亮一下强度与是否仍在过渡中
  bool Step(const DisplayList& list, const SceneTheme& theme, float dpi_scale, double elapsed_s,
            bool reduced_motion, Output& out) noexcept;
  bool Settling() const noexcept { return active_; }

 private:
  double last_time_ = -1.0;
  uint64_t content_hash_ = 0;
  bool has_rect_ = false;
  bool active_ = false;
  // slide 状态
  RectF from_rect_{};
  RectF target_rect_{};
  RectF current_rect_{};
  float from_corner_ = 0.0f;
  float target_corner_ = 0.0f;
  float current_corner_ = 0.0f;
  float progress_ = 1.0f;
  // glow 原地亮起与残辉状态
  float glow_level_ = 1.0f;
  int trail_count_ = 0;
  std::array<Trail, kMaxTrails> trails_{};
  // “亮一下”脉冲状态
  bool pulse_active_ = false;
  float pulse_progress_ = 1.0f;
};

// 从主题 JSON 根节点读取 transitions（未写时保持默认，返回 true）
bool LoadSceneTransitions(const json::Value& root, SceneTransitions& out, std::string& error);

// 带跨帧过渡的场景构建；未开启过渡时与 BuildScene 逐像素一致
bool BuildSceneWithMotion(const DisplayList& list, const SceneTheme& theme, float dpi_scale,
                          double elapsed_s, SceneMotionState& state, bool reduced_motion,
                          SceneFrame& out, size_t max_pixels = 0);

// 把 dry/wet 两张文字图按选中框及残辉区域逐像素合成到场景输出（预乘 BGRA）
void CompositeSlideText(const SceneTextSlide& slide, const PixelInk& ink, int width, int height,
                        std::vector<uint8_t>& out);

}  // namespace suzu::render
