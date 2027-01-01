#pragma once

// 粒子：从一个点、一段线或矩形的边上飘出许多小东西。位置只由出生的时刻和随机种子决定，不逐帧累积，
// 跳到任意时刻都对。一直冒的按时间排号，出现、打字、换选、翻页时喷的由 SceneSparks 记着。

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "suzu/render/scene_parts.h"
#include "suzu/render/text_style.h"

namespace suzu::render {

struct SceneTheme;

inline constexpr size_t kMaxParticleParts = 6;
inline constexpr size_t kMaxParticles = 400;  // 画面上最多同时几个，超出时先出生的先消失
inline constexpr float kMaxParticleBurst = 120.0f, kMaxParticleRate = 120.0f;

enum class ParticleFrom : uint8_t { kPoint, kSpan, kEdge };
enum class ParticleCue : uint8_t { kAppear, kSelect, kPage, kType };
inline constexpr size_t kParticleCues = 4;

struct SceneThemeParticles {
  SceneAnchor anchor = SceneAnchor::kPanel;
  ParticleShape shape = ParticleShape::kDot;
  std::shared_ptr<const SpriteArt> art;  // 只有贴图形状有
  float fps = 0.0f;                      // 贴图有几帧时，0 为各挑一帧
  ParticleFrom from = ParticleFrom::kPoint;
  SceneRoute::Along side = SceneRoute::Along::kAround;  // 从哪条边出来
  bool outward = false;                  // 方向从边的外侧量起
  float u = 0.5f, v = 0.5f, offset_x = 0.0f, offset_y = 0.0f;  // 比例；dp
  float span_u = 1.0f, span_v = 0.0f;    // 占矩形的比例
  float rate = 0.0f;                     // 每秒几个
  std::array<float, kParticleCues> burst{};
  float over = 0.0f;                     // 一次喷多久，秒
  std::array<float, 2> life{0.6f, 1.2f}, speed{20.0f, 60.0f};  // 秒；dp/秒
  float direction = -1.5707963f, spread = 6.2831853f;          // 弧度，0 向右，y 向下
  float gravity = 0.0f, drag = 0.0f;     // dp/秒²；每秒慢掉多少
  float sway = 0.0f, sway_period = 2.0f; // 左右摆，dp；秒
  std::array<float, 2> size{2.0f, 4.0f}, scale{1.0f, 1.0f};    // 直径 dp；出生和消失时的倍数
  ColorRamp colors{};                    // 随寿命变化；vary 为真时每个挑一种
  bool vary = false;
  float opacity = 1.0f;
  std::array<float, 2> fade{0.1f, 0.4f}; // 开头和结尾各用寿命的几成淡入淡出
  float twinkle = 0.0f;                  // 闪烁的幅度
  std::array<float, 2> spin{};           // 弧度/秒
  float tumble = 0.0f;                   // 每秒翻几圈
  float trail = 0.04f;                   // 火花条的长度等于走这么久的路
  float soft = 0.0f, hollow = 0.0f;
  float bloom = 0.0f;
  float clear_text = 0.8f;               // 经过文字时淡掉几成
  float z = kModelFrontDepth;
  int seed = 1;
  int when = 0;                          // 同 ScenePartProps
  float pace = 1.0f;                     // 用户调的动画速度，0 为不画
  int source = 0;

  RectF reach{};                         // 从出生处起最远飞到哪，dp，已经收在上限以内
  std::array<bool, 4> cut{};             // 左上右下哪几边被上限收过，靠近时淡出
  void Measure() noexcept;               // 读完后算一次
  bool Shown(bool vertical) const noexcept { return pace > 0.0f && (when == 0 || (when == 2) == vertical); }
};

// 跨帧记着什么时候喷过、那时候矩形在哪。候选框变宽变窄，已经飞出去的留在原地
class SceneSparks {
 public:
  struct Place {
    double at = 0.0;
    std::array<RectF, 5> rect{};
    std::array<bool, 5> has{};
  };
  struct Burst {
    Place place;
    ParticleCue cue = ParticleCue::kAppear;
    uint32_t id = 0;
  };
  // cues 的各位对应 ParticleCue。返回喷出来的是否还没消失完
  bool Step(const Place& now, const SceneTheme& theme, unsigned cues, bool fresh, bool still);
  void Rest() noexcept { places_.clear(), reached_.clear(), bursts_.clear(); }  // 收起时清掉，编号接着往下排
  bool Still() const noexcept { return still_; }
  const std::vector<Place>& Places() const noexcept { return places_; }    // 由早到晚
  const std::vector<Burst>& Bursts() const noexcept { return bursts_; }
  // 画布要留出位置的矩形。只在矩形变了时更新：平台只在排版变化时才重新摆放画布，中途不能变大小
  const std::vector<Place>& Reached() const noexcept { return reached_; }

 private:
  std::vector<Place> places_, reached_;
  std::vector<Burst> bursts_;
  uint32_t next_ = 0;
  bool still_ = false;
};

}  // namespace suzu::render
