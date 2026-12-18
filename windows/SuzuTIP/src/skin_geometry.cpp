#include "skin_geometry.h"

#include <algorithm>
#include <cmath>

namespace suzu::win::tip::skin {

RectF Union(const RectF& a, const RectF& b) noexcept {
  if (a.Empty()) return b;
  if (b.Empty()) return a;
  return RectF{std::min(a.left, b.left), std::min(a.top, b.top), std::max(a.right, b.right),
               std::max(a.bottom, b.bottom)};
}

RectF Offset(const RectF& r, float dx, float dy) noexcept {
  return RectF{r.left + dx, r.top + dy, r.right + dx, r.bottom + dy};
}

bool BackgroundStrip(float box_w, float box_h, float img_w, float img_h, bool pixelated,
                     float align, bool repeat, bool scroll, Strip& out) noexcept {
  if (!(box_w > 0 && box_h > 0 && img_w > 0 && img_h > 0)) return false;
  constexpr int kMaxStripCount = 512;
  // 浮点误差不应让刚好整除的高度多放大一倍
  const float tile_h =
      pixelated ? img_h * std::max(1.0f, std::ceil(box_h / img_h - 1e-4f)) : box_h;
  // 极窄图给段宽设 1 像素下限，并限制段数上限，避免每帧发出成千上万次绘制调用
  const float tile_w = std::max(1.0f, img_w * tile_h / img_h);
  out.tile_w = tile_w;
  out.tile_h = tile_h;
  out.y = (box_h - tile_h) / 2;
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
  out.count = std::clamp(static_cast<int>(std::ceil((box_w - out.first_x) / tile_w)), 1, kMaxStripCount);
  return true;
}

RectF AspectRect(float box_w, float box_h, float img_w, float img_h, bool fill) noexcept {
  if (!(box_w > 0 && box_h > 0 && img_w > 0 && img_h > 0)) return RectF{};
  const float sx = box_w / img_w;
  const float sy = box_h / img_h;
  const float k = fill ? std::max(sx, sy) : std::min(sx, sy);
  const float w = img_w * k;
  const float h = img_h * k;
  const float x = (box_w - w) / 2;
  const float y = (box_h - h) / 2;
  return RectF{x, y, x + w, y + h};
}

float ScrollOffset(double elapsed_s, float speed_px, float tile_w) noexcept {
  if (!(tile_w > 0) || !(speed_px > 0) || !(elapsed_s > 0)) return 0.0f;
  return static_cast<float>(std::fmod(elapsed_s * speed_px, static_cast<double>(tile_w)));
}

std::vector<EdgeRun> FrameRuns(float span, float length, FrameEdge edge, bool pixelated) {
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
  const int n = static_cast<int>(std::ceil(span / 2 / length));
  for (int i = 0; i < n; ++i) out.push_back(EdgeRun{static_cast<float>(i) * length, length});
  for (int i = 0; i < n; ++i) {
    out.push_back(EdgeRun{span - static_cast<float>(i + 1) * length, length});
  }
  return out;
}

RectF FramePieceRect(FramePiece piece, float img_w, float img_h, const FramePart& part,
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
  return Offset(r, part.x * scale, -part.y * scale);
}

std::array<PixelRect, kFramePieceCount> SliceRects(int w, int h, int top, int right, int bottom,
                                                   int left) noexcept {
  std::array<PixelRect, kFramePieceCount> out{};
  if (w <= 0 || h <= 0) return out;
  const int l = std::clamp(left, 0, w);
  const int r = std::clamp(right, 0, w - l);
  const int t = std::clamp(top, 0, h);
  const int b = std::clamp(bottom, 0, h - t);
  const int mw = w - l - r;
  const int mh = h - t - b;
  out[static_cast<int>(FramePiece::kTopLeft)] = PixelRect{0, 0, l, t};
  out[static_cast<int>(FramePiece::kTop)] = PixelRect{l, 0, mw, t};
  out[static_cast<int>(FramePiece::kTopRight)] = PixelRect{w - r, 0, r, t};
  out[static_cast<int>(FramePiece::kLeft)] = PixelRect{0, t, l, mh};
  out[static_cast<int>(FramePiece::kRight)] = PixelRect{w - r, t, r, mh};
  out[static_cast<int>(FramePiece::kBottomLeft)] = PixelRect{0, h - b, l, b};
  out[static_cast<int>(FramePiece::kBottom)] = PixelRect{l, h - b, mw, b};
  out[static_cast<int>(FramePiece::kBottomRight)] = PixelRect{w - r, h - b, r, b};
  for (PixelRect& p : out) {
    if (p.w <= 0 || p.h <= 0) p = PixelRect{};
  }
  return out;
}

float WidgetWidth(int img_w, int img_h, float height_pt) noexcept {
  if (img_w <= 0 || img_h <= 0) return 0.0f;
  return std::round(height_pt * static_cast<float>(img_w) / static_cast<float>(img_h));
}

RectF WidgetRect(float box_w, float widget_w, float widget_h, float anchor, float x,
                 float y) noexcept {
  const float left = anchor * box_w - anchor * widget_w + x;
  const float top = -widget_h - y;
  return RectF{left, top, left + widget_w, top + widget_h};
}

RectF ShadowExtent(const RectF& box, float radius, float spread, float offset_x,
                   float offset_y) noexcept {
  const float g = 2 * radius + spread + 1;
  return RectF{box.left - g + offset_x, box.top - g + offset_y, box.right + g + offset_x,
               box.bottom + g + offset_y};
}

std::array<int, 3> BoxBlurRadii(float sigma) noexcept {
  std::array<int, 3> out{0, 0, 0};
  if (!(sigma > 0.2f)) return out;
  constexpr int n = 3;
  const double s2 = static_cast<double>(sigma) * sigma;
  int wl = static_cast<int>(std::floor(std::sqrt(12.0 * s2 / n + 1.0)));
  if (wl % 2 == 0) --wl;
  const int wu = wl + 2;
  const double m_ideal = (12.0 * s2 - n * wl * wl - 4.0 * n * wl - 3.0 * n) / (-4.0 * wl - 4.0);
  const int m = static_cast<int>(std::lround(m_ideal));
  for (int i = 0; i < n; ++i) out[i] = ((i < m ? wl : wu) - 1) / 2;
  return out;
}

namespace {

// 一行（或一列）的方框模糊，范围外按 0 算
void BoxLine(const float* in, float* out, int n, int stride, int rr) {
  if (rr <= 0) {
    for (int i = 0; i < n; ++i) out[i * stride] = in[i * stride];
    return;
  }
  const float inv = 1.0f / static_cast<float>(2 * rr + 1);
  float acc = 0;
  for (int k = 0; k <= rr && k < n; ++k) acc += in[k * stride];
  for (int i = 0; i < n; ++i) {
    out[i * stride] = acc * inv;
    const int add = i + rr + 1;
    if (add < n) acc += in[add * stride];
    const int sub = i - rr;
    if (sub >= 0) acc -= in[sub * stride];
  }
}

}  // namespace

std::vector<uint8_t> BlurredRoundedRectMask(int shape_w, int shape_h, float corner, float sigma,
                                            int& pad) {
  const std::array<int, 3> radii = BoxBlurRadii(sigma);
  pad = radii[0] + radii[1] + radii[2] + 1;
  if (shape_w <= 0 || shape_h <= 0) return {};
  const int w = shape_w + 2 * pad;
  const int h = shape_h + 2 * pad;
  std::vector<float> a(static_cast<size_t>(w) * h, 0.0f);
  std::vector<float> b(a.size(), 0.0f);
  // 抗锯齿的圆角矩形：按像素中心到形状边缘的有向距离算覆盖率
  const float hw = shape_w * 0.5f;
  const float hh = shape_h * 0.5f;
  const float r = std::clamp(corner, 0.0f, std::min(hw, hh));
  const float cx = pad + hw;
  const float cy = pad + hh;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const float qx = std::fabs(x + 0.5f - cx) - (hw - r);
      const float qy = std::fabs(y + 0.5f - cy) - (hh - r);
      const float ox = std::max(qx, 0.0f);
      const float oy = std::max(qy, 0.0f);
      const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
      a[static_cast<size_t>(y) * w + x] = std::clamp(0.5f - d, 0.0f, 1.0f);
    }
  }
  for (int rr : radii) {
    if (rr <= 0) continue;
    for (int y = 0; y < h; ++y) BoxLine(&a[static_cast<size_t>(y) * w], &b[static_cast<size_t>(y) * w], w, 1, rr);
    for (int x = 0; x < w; ++x) BoxLine(&b[x], &a[x], h, w, rr);
  }
  std::vector<uint8_t> out(a.size());
  for (size_t i = 0; i < a.size(); ++i) {
    out[i] = static_cast<uint8_t>(std::lround(std::clamp(a[i], 0.0f, 1.0f) * 255.0f));
  }
  return out;
}

int ShadowMaskSpan(int span, float corner, int pad) noexcept {
  // 离两端都超过“圆角 + 模糊范围”的那几列完全相同，留三列即可拉伸
  const int enough = 2 * (static_cast<int>(std::ceil(std::max(0.0f, corner))) + pad) + 3;
  return std::min(span, enough);
}

BadgeMetrics BadgeLayout(float em, float side_ratio, float row_top, float line_h, float dpi_scale,
                         float badge_scale, float offset_x, float offset_y,
                         float comment_gap) noexcept {
  BadgeMetrics m;
  m.side = em * side_ratio * badge_scale;
  m.gap = em * 0.2f * badge_scale;
  m.top = row_top + (line_h - m.side) * 0.5f - offset_y * dpi_scale;
  // 标记比文字注释多留一点距离，不贴着候选字
  m.lead = std::max(em * 0.1f + offset_x * dpi_scale, -comment_gap * dpi_scale);
  return m;
}

size_t AnimationFrameAt(const std::vector<double>& delays, double elapsed_s,
                        double& next_s) noexcept {
  next_s = 0;
  double total = 0;
  for (double d : delays) total += std::max(0.0, d);
  if (delays.size() <= 1 || !(total > 0)) return 0;
  double t = std::fmod(std::max(0.0, elapsed_s), total);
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

}  // namespace suzu::win::tip::skin
