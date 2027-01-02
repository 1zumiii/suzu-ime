#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <memory>
#include <vector>

#include "suzu/render/types.h"

namespace suzu::render {

namespace json {
struct Value;
}  // namespace json

struct DisplayList;
struct PixelInk;
struct SceneFrame;
class SceneClearance;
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

// 选中的候选静止时的微颤，像不太稳的灯丝。时强时弱，按时间算出，同一时刻总是同一个样子
struct SceneTremor {
  float amount = 0.0f;   // 位移（dp）[0, 4]，落在整像素上，文字不发虚
  float flicker = 0.0f;  // 忽明忽暗的幅度 [0, 1]
  float rate = 8.0f;     // 每秒大约颤几下

  bool Active() const noexcept { return amount > 0.0f || flicker > 0.0f; }
};

struct SceneSelectTransition {
  SceneSelectStyle style = SceneSelectStyle::kJump;
  float duration = 0.18f;   // 滑动时长（秒）
  SceneSelectFeel feel = SceneSelectFeel::kSmooth;
  float rise = 0.05f;       // 原地亮起时长（秒）
  float fade = 0.35f;       // 原地残辉时长（秒）
  float snap_after = 0.6f;  // 过渡进行中卡住超过此秒数直接到位
  SceneSelectPulse pulse{};
  SceneTremor tremor{};
  bool parts = false;        // 有部件跟着换选动，由主题的部件决定
  bool behind_mesh = false;  // 有网挡在文字前面，由主题的材质决定

  bool Active() const noexcept { return TakesText() || pulse.Active() || parts; }
  // 文字要交给场景画
  bool TakesText() const noexcept { return style != SceneSelectStyle::kJump || tremor.Active() || behind_mesh; }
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
  int dx = 0, dy = 0;   // 里面的文字跟着挪多少像素
};

struct SceneTextSlide {
  static constexpr int kMaxSpots = 8;
  bool active = false;
  int origin_x = 0, origin_y = 0;
  int spot_count = 0;
  std::array<SceneTextSpot, kMaxSpots> spots{};
};

struct ScenePose;
struct ScenePartProps;
struct SceneTheme;
struct SceneBeat;
class SceneStates;
class SceneSparks;
enum class SceneEvent : uint8_t { kAppear = 0, kSelect = 1, kPage = 2 };
inline constexpr size_t kSceneEvents = 3;

// 候选窗收起后，这么多秒内再弹出就接着上次的状态，收起的时间照算；更久才从头来过
inline constexpr double kSceneKeep = 30.0;

// 跨帧记住什么时候发生了什么，由画布持有
class SceneReactions {
 public:
  void Reset() noexcept;
  void Suspend(double now = -1.0) noexcept;  // 候选窗收起，见 kSceneKeep。now 为收起的时刻，不给时按最后一帧算
  // reduced 为真时直接到位、不演动作。tail 是主题里最长的一次变化，返回是否还在变
  bool Step(const DisplayList& list, double now, float speed, float tail, bool reduced, const SceneTheme* states = nullptr,
            uint64_t theme = 0);
  // 有状态机的主题才有
  const std::shared_ptr<SceneStates>& States() const noexcept { return states_; }
  void Hold(int kind, int source, int state);  // 见 SceneStates::Hold
  // 这一步发生的事记给粒子，在 Step 之后调用，主题里有粒子时才用。返回喷出来的是否还没消失完
  bool Scatter(const DisplayList& list, const SceneTheme& theme, float dpi_scale);
  const SceneSparks* Sparks() const noexcept { return sparks_.get(); }
  float Level(int cell, float ease) const noexcept;                         // 这一格选中的程度 [0, 1]
  ScenePose Acting(const ScenePartProps& p, int cell) const noexcept;       // 各动作叠起来的样子
  RectF Followed(float seconds, SceneSelectFeel feel) const noexcept;       // 跟过去的选中框
  bool Ready() const noexcept { return ready_; }
  void Play(SceneEvent e) noexcept { asked_ = static_cast<int>(e); }        // 下一帧当作发生了这件事，编辑主题时试看用。3 为打字

 private:
  struct Cell {
    double on = -1e9, off = -1e9;
    bool selected = false;
  };
  struct Stop {
    double at = 0.0;
    RectF rect{};
  };
  bool ready_ = false, left_ = false;  // left_ 为真时刚收起过，now_ 是收起前最后一帧
  uint64_t theme_ = 0;
  double now_ = 0.0, changed_ = -1e9;
  float speed_ = 1.0f;
  int selected_ = -1, page_ = 0, asked_ = -1;
  size_t count_ = 0;
  uint64_t content_ = 0;
  std::array<double, kSceneEvents> at_{-1e9, -1e9, -1e9};
  std::array<float, kSceneEvents> way_{1.0f, 1.0f, 1.0f};
  std::vector<Cell> cells_;
  std::vector<Stop> stops_;
  std::shared_ptr<SceneStates> states_;
  std::shared_ptr<SceneSparks> sparks_;
  unsigned cues_ = 0;  // 这一步发生了什么，各位对应 ParticleCue
  bool fresh_ = false, still_ = false;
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
    float turns = 0.0f;      // 部件累计响应了几次换选，过渡中为小数
    int trail_count = 0;
    std::array<Trail, kMaxTrails> trails{};
    bool settling = false;
  };

  SceneReactions reactions;  // 部件对出现、换选、翻页的反应
  std::shared_ptr<SceneClearance> clearance;

  void Reset() noexcept;
  void Suspend(double now = -1.0) noexcept;  // 候选窗收起：部件的状态和朝向先留着，参数同上
  void ResetSelect() noexcept;  // 只清掉选中框的过渡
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
  // 部件的响应：每换选一次目标加一，从当前所在处接着转
  float turns_from_ = 0.0f, turns_ = 0.0f, turns_to_ = 0.0f, turns_progress_ = 1.0f;
  double left_ = -1.0;  // 上次收起前最后一帧的时刻，朝向还留着时才有
  // “亮一下”脉冲状态
  bool pulse_active_ = false;
  float pulse_progress_ = 1.0f;
};

// 某一时刻的微颤：x、y 在 [-1, 1]，level 是明暗的倍数
struct TremorPose {
  float x = 0.0f, y = 0.0f, level = 1.0f;
};
TremorPose TremorAt(const SceneTremor& tremor, double seconds) noexcept;

// 从主题 JSON 根节点读取 transitions（未写时保持默认，返回 true）
bool LoadSceneTransitions(const json::Value& root, SceneTransitions& out, std::string& error);

// 带跨帧过渡的场景构建；未开启过渡时与 BuildScene 逐像素一致
bool BuildSceneWithMotion(const DisplayList& list, const SceneTheme& theme, float dpi_scale,
                          double elapsed_s, SceneMotionState& state, bool reduced_motion,
                          SceneFrame& out, size_t max_pixels = 0);

// 按静止时实际画出来的像素，把部件伸出候选框的范围并进 out.solid。BuildSceneWithMotion 已经做过，
// 只有单用 BuildScene 时才要调。结果记在 state 里，排版和主题没变就不重量
void MeasureClearance(const DisplayList& list, const SceneTheme& theme, float dpi_scale, SceneMotionState& state, SceneFrame& out);

// 把 dry/wet 两张文字图按选中框及残辉区域逐像素合成到场景输出（预乘 BGRA，或线性画布）
template <class P>
void CompositeSlideText(const SceneTextSlide& slide, const PixelInk& ink, int width, int height,
                        std::vector<P>& out);

}  // namespace suzu::render
