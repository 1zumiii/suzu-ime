#pragma once

#include <algorithm>
#include <cmath>

#include <cstdint>
#include <vector>

#include "suzu/render/scene.h"

namespace suzu::render {

// 离最近一条网线的距离。x、y 相对形状中心，中心落在一格的正中，左右、上下对称
inline float MeshDistance(SurfaceTexture kind, float x, float y, float pitch) noexcept {
  const float half = pitch * 0.5f;
  const auto wrap = [](float v, float size) { return v - size * std::round(v / size); };
  if (kind == SurfaceTexture::kSquare) return half - std::max(std::fabs(wrap(x, pitch)), std::fabs(wrap(y, pitch)));
  // 尖顶朝上的六边形：两套错开半格的矩形格，取近的那个中心
  const float tall = pitch * 1.7320508f;
  const float ax = wrap(x, pitch), ay = wrap(y, tall);
  const float bx = wrap(x - half, pitch), by = wrap(y - tall * 0.5f, tall);
  const bool near_a = ax * ax + ay * ay < bx * bx + by * by;
  const float gx = std::fabs(near_a ? ax : bx), gy = std::fabs(near_a ? ay : by);
  return half - std::max(gx, gx * 0.5f + gy * 0.8660254f);
}

// 挡在最前面的网，画在文字之后。只减光：没有光的地方本来就暗，看不出网，被照亮的地方才显出格子
template <class P>
void DrawFrontMesh(const Scene& s, std::vector<P>& out);

}  // namespace suzu::render
