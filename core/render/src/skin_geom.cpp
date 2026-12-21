#include "suzu/render/skin_geom.h"

#include <algorithm>
#include <cmath>

namespace suzu::render {

RectF UnionRect(const RectF& a, const RectF& b) noexcept {
  if (a.Empty()) return b;
  if (b.Empty()) return a;
  return RectF{std::min(a.left, b.left), std::min(a.top, b.top),
               std::max(a.right, b.right), std::max(a.bottom, b.bottom)};
}

RectF OffsetRect(const RectF& r, float dx, float dy) noexcept {
  return RectF{r.left + dx, r.top + dy, r.right + dx, r.bottom + dy};
}

bool ComputeBackgroundStrip(float box_w, float box_h, float img_w, float img_h,
                            bool pixelated, float align, bool repeat, bool scroll,
                            BackgroundStripLayout& out) noexcept {
  if (!(box_w > 0 && box_h > 0 && img_w > 0 && img_h > 0)) return false;
  constexpr int kMaxStripCount = 512;
  // 浮点误差不应让刚好整除的高度多放大一倍
  const float tile_h =
      pixelated ? img_h * std::max(1.0f, std::ceil(box_h / img_h - 1e-4f)) : box_h;
  // 极窄图给段宽设 1 像素下限，并限制段数上限，避免每帧发出成千上万次绘制调用
  const float tile_w = std::max(1.0f, img_w * tile_h / img_h);
  out.tile_w = tile_w;
  out.tile_h = tile_h;
  out.y = (box_h - tile_h) / 2.0f;
  if (scroll) {
    // 滚动：从左边开始，多铺一段，向左移动一段的宽度后无缝回到起点
    out.first_x = 0;
    out.count = std::min(kMaxStripCount, static_cast<int>(std::ceil(box_w / tile_w)) + 1);
    return true;
  }
  const float aligned = align * (box_w - tile_w);
  if (!repeat) {
    out.first_x = aligned;
    out.count = 1;
    return true;
  }
  // 重复拼接：保持对齐那一段的位置，向两边补齐
  out.first_x = aligned - std::ceil(std::max(0.0f, aligned) / tile_w) * tile_w;
  out.count = std::clamp(static_cast<int>(std::ceil((box_w - out.first_x) / tile_w)),
                         1, kMaxStripCount);
  return true;
}

RectF ComputeAspectRect(float box_w, float box_h, float img_w, float img_h, bool fill) noexcept {
  if (!(box_w > 0 && box_h > 0 && img_w > 0 && img_h > 0)) return RectF{};
  const float sx = box_w / img_w;
  const float sy = box_h / img_h;
  const float k = fill ? std::max(sx, sy) : std::min(sx, sy);
  const float w = img_w * k;
  const float h = img_h * k;
  const float x = (box_w - w) * 0.5f;
  const float y = (box_h - h) * 0.5f;
  return RectF{x, y, x + w, y + h};
}

float ComputeScrollOffset(double elapsed_s, float speed_px, float tile_w) noexcept {
  if (!(tile_w > 0) || !(speed_px > 0) || !(elapsed_s > 0)) return 0.0f;
  return static_cast<float>(std::fmod(elapsed_s * speed_px, static_cast<double>(tile_w)));
}

std::vector<EdgeRun> ComputeFrameRuns(float span, float length, FrameEdge edge, bool pixelated) {
  std::vector<EdgeRun> out;
  if (!(span > 0 && length > 0)) return out;
  if (edge == FrameEdge::kStretch) {
    out.push_back(EdgeRun{0, span});
    return out;
  }
  if (!pixelated) {
    const int n = std::max(1, static_cast<int>(std::lround(span / length)));
    const float l = span / static_cast<float>(n);
    for (int i = 0; i < n; ++i) out.push_back(EdgeRun{static_cast<float>(i) * l, l});
    return out;
  }
  // 像素画：两端各自向中间铺满一半，中间重叠处由后铺的一侧盖住
  const int n = static_cast<int>(std::ceil(span / 2.0f / length));
  for (int i = 0; i < n; ++i) out.push_back(EdgeRun{static_cast<float>(i) * length, length});
  for (int i = 0; i < n; ++i) {
    out.push_back(EdgeRun{span - static_cast<float>(i + 1) * length, length});
  }
  return out;
}

RectF ComputeFramePieceRect(FramePiece piece, float img_w, float img_h, const FramePart& part,
                            float box_w, float box_h, float scale) noexcept {
  const float w = img_w * part.scale * scale;
  const float h = img_h * part.scale * scale;
  RectF r;
  switch (piece) {
    case FramePiece::kTopLeft: r = RectF{-w, -h, 0, 0}; break;
    case FramePiece::kTop: r = RectF{0, -h, box_w, 0}; break;
    case FramePiece::kTopRight: r = RectF{box_w, -h, box_w + w, 0}; break;
    case FramePiece::kLeft: r = RectF{-w, 0, 0, box_h}; break;
    case FramePiece::kRight: r = RectF{box_w, 0, box_w + w, box_h}; break;
    case FramePiece::kBottomLeft: r = RectF{-w, box_h, 0, box_h + h}; break;
    case FramePiece::kBottom: r = RectF{0, box_h, box_w, box_h + h}; break;
    case FramePiece::kBottomRight: r = RectF{box_w, box_h, box_w + w, box_h + h}; break;
  }
  // 偏移方向与挂件一致：y 正值向上
  return OffsetRect(r, part.x * scale, -part.y * scale);
}

std::array<PixelRect, kFramePieceCount> ComputeSliceRects(int w, int h, int top, int right,
                                                          int bottom, int left) noexcept {
  std::array<PixelRect, kFramePieceCount> out{};
  if (w <= 0 || h <= 0) return out;
  const int l = std::clamp(left, 0, w);
  const int r = std::clamp(right, 0, w - l);
  const int t = std::clamp(top, 0, h);
  const int b = std::clamp(bottom, 0, h - t);
  const int mw = w - l - r;
  const int mh = h - t - b;
  out[static_cast<size_t>(FramePiece::kTopLeft)] = PixelRect{0, 0, l, t};
  out[static_cast<size_t>(FramePiece::kTop)] = PixelRect{l, 0, mw, t};
  out[static_cast<size_t>(FramePiece::kTopRight)] = PixelRect{w - r, 0, r, t};
  out[static_cast<size_t>(FramePiece::kLeft)] = PixelRect{0, t, l, mh};
  out[static_cast<size_t>(FramePiece::kRight)] = PixelRect{w - r, t, r, mh};
  out[static_cast<size_t>(FramePiece::kBottomLeft)] = PixelRect{0, h - b, l, b};
  out[static_cast<size_t>(FramePiece::kBottom)] = PixelRect{l, h - b, mw, b};
  out[static_cast<size_t>(FramePiece::kBottomRight)] = PixelRect{w - r, h - b, r, b};
  for (PixelRect& p : out) {
    if (p.w <= 0 || p.h <= 0) p = PixelRect{};
  }
  return out;
}

float ComputeWidgetWidth(int img_w, int img_h, float height_px) noexcept {
  if (img_w <= 0 || img_h <= 0) return 0.0f;
  return std::round(height_px * static_cast<float>(img_w) / static_cast<float>(img_h));
}

RectF ComputeWidgetRect(float box_w, float widget_w, float widget_h,
                        float anchor, float x_px, float y_px) noexcept {
  const float left = anchor * box_w - anchor * widget_w + x_px;
  const float top = -widget_h - y_px;
  return RectF{left, top, left + widget_w, top + widget_h};
}

RectF ComputeShadowExtent(const RectF& box, float radius_px, float spread_px,
                          float offset_x_px, float offset_y_px) noexcept {
  const float g = 2.0f * radius_px + spread_px + 1.0f;
  return RectF{box.left - g + offset_x_px, box.top - g + offset_y_px,
               box.right + g + offset_x_px, box.bottom + g + offset_y_px};
}

BadgeMetrics ComputeBadgeLayout(float em, float side_ratio, float row_top, float line_h,
                                float dpi_scale, float badge_scale, float offset_x,
                                float offset_y, float comment_gap) noexcept {
  BadgeMetrics m;
  m.side = em * side_ratio * badge_scale;
  m.gap = em * 0.2f * badge_scale;
  m.top = row_top + (line_h - m.side) * 0.5f - offset_y * dpi_scale;
  m.lead = std::max(em * 0.1f + offset_x * dpi_scale, -comment_gap * dpi_scale);
  return m;
}

size_t ComputeAnimationFrameAt(const std::vector<double>& delays, double elapsed_s,
                               double& next_s) noexcept {
  next_s = 0;
  double total = 0;
  for (double d : delays) total += std::max(0.0, d);
  if (delays.size() <= 1 || !(total > 0)) return 0;
  const double t = std::fmod(std::max(0.0, elapsed_s), total);
  double acc = 0;
  for (size_t i = 0; i < delays.size(); ++i) {
    acc += std::max(0.0, delays[i]);
    if (t < acc) {
      next_s = acc - t;
      return i;
    }
  }
  next_s = total - t;
  return delays.size() - 1;
}

}  // namespace suzu::render
