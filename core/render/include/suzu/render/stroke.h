#pragma once

// 分段描边：四条边、四个角各有粗细，边与角沿轮廓的占比可调。
// 只算出轮廓，填充由调用方负责：场景渲染用 RasterizeLoops，平台后端把点连成路径填充。

#include <array>
#include <vector>

#include "suzu/render/types.h"

namespace suzu::render {

struct SegmentedStroke {
  std::array<float, 4> sides{};    // 上、右、下、左的粗细，0 不画
  std::array<float, 4> corners{};  // 左上、右上、右下、左下
  // 每条边占多长。1 为画到两头圆角的正中，其余归两头的角；与圆角半径无关
  std::array<float, 4> spans{0.8f, 0.8f, 0.8f, 0.8f};
  bool round = false;              // 断开的地方收成圆头

  bool Visible() const noexcept;
};

struct StrokePoint {
  float x = 0.0f, y = 0.0f;
};
using StrokeLoop = std::vector<StrokePoint>;

// 描边贴着形状内侧。返回若干条闭合折线，按非零或奇偶规则填充结果相同
std::vector<StrokeLoop> BuildSegmentedStroke(const RectF& rect, const Corners& corners, bool chamfer, const SegmentedStroke& stroke);
inline std::vector<StrokeLoop> BuildSegmentedStroke(const RectF& rect, float corner, bool chamfer, const SegmentedStroke& stroke) {
  return BuildSegmentedStroke(rect, EvenCorners(corner), chamfer, stroke);
}

// 把闭合折线画成 [0, 1] 的覆盖率，写进 width × height 的 out，左上角对应 (x0, y0)
void RasterizeLoops(const std::vector<StrokeLoop>& loops, int x0, int y0, int width, int height, std::vector<float>& out);

}  // namespace suzu::render
