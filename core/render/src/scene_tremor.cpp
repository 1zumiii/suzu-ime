// 选中的候选静止时的微颤
#include <algorithm>
#include <cmath>

#include "suzu/render/scene_motion.h"

namespace suzu::render {
namespace {

// 几个互不成倍数的正弦叠在一起，听不出周期，在 [-1, 1] 内
float Wander(double t, double seed) noexcept {
  constexpr double kTurn = 6.283185307179586;
  return static_cast<float>((std::sin(kTurn * (t + seed)) + 0.6 * std::sin(kTurn * (t * 1.618 + seed * 2.3)) +
                             0.4 * std::sin(kTurn * (t * 2.414 + seed * 3.7))) / 2.0);
}

}  // namespace

TremorPose TremorAt(const SceneTremor& tremor, double seconds) noexcept {
  const double t = seconds * tremor.rate;
  // 一阵一阵的，大部分时候很轻
  const float gust = std::clamp(0.45f + 0.75f * Wander(t * 0.07, 0.31), 0.1f, 1.0f);
  TremorPose p;
  p.x = Wander(t, 0.0) * gust;
  p.y = Wander(t, 0.37) * gust;
  const float dip = 0.5f + 0.5f * Wander(t * 0.8, 0.71);
  p.level = 1.0f - tremor.flicker * dip * dip * gust;
  return p;
}

}  // namespace suzu::render
