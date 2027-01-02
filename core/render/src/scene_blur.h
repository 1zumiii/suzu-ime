#pragma once

// 低分辨率缓冲的模糊与放大，自发光扩散和投影共用。

#include <algorithm>
#include <cstddef>
#include <vector>

#include "simd4.h"
#include "suzu/render/image_ops.h"
#include "suzu/render/scene.h"

namespace suzu::render {

inline constexpr int kLow = 4;  // 自发光扩散、模型与光环的投影在 1/4 分辨率上算

inline void AddScaled(LinearColor& a, const LinearColor& b, float k) noexcept {
  a.r += b.r * k;
  a.g += b.g * k;
  a.b += b.b * k;
}

inline void BoxPass(const LinearColor* src, LinearColor* dst, int n, int stride, int r) noexcept {
  const float k = 1.0f / static_cast<float>(2 * r + 1);
  LinearColor sum{};
  for (int i = 0; i <= std::min(r, n - 1); ++i) AddScaled(sum, src[i * stride], 1.0f);
  for (int i = 0; i < n; ++i) {
    dst[i * stride] = LinearColor{sum.r * k, sum.g * k, sum.b * k};
    if (i + r + 1 < n) AddScaled(sum, src[(i + r + 1) * stride], 1.0f);
    if (i - r >= 0) AddScaled(sum, src[(i - r) * stride], -1.0f);
  }
}

// 上下方向：整行整行地累加，不用一列一列地跳着读。每一列算出来的与 BoxPass 完全相同
inline void BoxColumns(const float* src, float* dst, size_t row, int h, int r, std::vector<float>& sum) {
  const float k = 1.0f / static_cast<float>(2 * r + 1);
  const size_t whole = row / 4 * 4;
  sum.assign(row, 0.0f);
  const auto add = [&](const float* from, float sign) {
    size_t i = 0;
    for (; i < whole; i += 4) (F4::Load(&sum[i]) + F4::Load(from + i) * sign).Store(&sum[i]);
    for (; i < row; ++i) sum[i] += from[i] * sign;
  };
  for (int y = 0; y <= std::min(r, h - 1); ++y) add(src + static_cast<size_t>(y) * row, 1.0f);
  for (int y = 0; y < h; ++y) {
    float* to = dst + static_cast<size_t>(y) * row;
    size_t i = 0;
    for (; i < whole; i += 4) (F4::Load(&sum[i]) * k).Store(to + i);
    for (; i < row; ++i) to[i] = sum[i] * k;
    if (y + r + 1 < h) add(src + static_cast<size_t>(y + r + 1) * row, 1.0f);
    if (y - r >= 0) add(src + static_cast<size_t>(y - r) * row, -1.0f);
  }
}

// 原地模糊
inline void Blur(std::vector<LinearColor>& a, int w, int h, float sigma, BlurRoom& room) {
  static_assert(sizeof(LinearColor) == 3 * sizeof(float));
  const size_t wide = static_cast<size_t>(w);
  for (int r : BoxBlurRadii(sigma)) {
    if (r <= 0) continue;
    room.back.resize(a.size());
    for (int y = 0; y < h; ++y) {
      const LinearColor* from = &a[static_cast<size_t>(y) * wide];
      LinearColor* to = &room.back[static_cast<size_t>(y) * wide];
      // 整行都是空的，模糊了还是空的
      if (std::none_of(from, from + w, [](const LinearColor& c) { return c.r != 0.0f || c.g != 0.0f || c.b != 0.0f; })) std::fill_n(to, w, LinearColor{});
      else BoxPass(from, to, w, 1, r);
    }
    BoxColumns(&room.back[0].r, &a[0].r, wide * 3, h, r, room.sum);
  }
}
inline std::vector<LinearColor> Blurred(const std::vector<LinearColor>& src, int w, int h, float sigma) {
  std::vector<LinearColor> a = src;
  BlurRoom room;
  Blur(a, w, h, sigma, room);
  return a;
}

// 1/4 分辨率 → 全分辨率的双线性放大，按行进行：先混合上下两行，再逐列取值
class LowRow {
 public:
  LowRow(const std::vector<LinearColor>& src, int w, int h) : src_(src), row_(static_cast<size_t>(w) + 1), w_(w), h_(h) {}
  void Seek(int y) noexcept {
    const float fy = std::clamp((y + 0.5f) / kLow - 0.5f, 0.0f, static_cast<float>(h_ - 1));
    const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, h_ - 1);
    const float v = fy - y0;
    const LinearColor* a = &src_[static_cast<size_t>(y0) * w_];
    const LinearColor* b = &src_[static_cast<size_t>(y1) * w_];
    for (int x = 0; x < w_; ++x) {
      row_[static_cast<size_t>(x)] = LinearColor{a[x].r + (b[x].r - a[x].r) * v, a[x].g + (b[x].g - a[x].g) * v,
                                                 a[x].b + (b[x].b - a[x].b) * v};
    }
    row_[static_cast<size_t>(w_)] = row_[static_cast<size_t>(w_) - 1];
  }
  const LinearColor& Cell(int i) const noexcept { return row_[static_cast<size_t>(i)]; }
  LinearColor At(int x) const noexcept {
    const float fx = std::clamp((x + 0.5f) / kLow - 0.5f, 0.0f, static_cast<float>(w_ - 1));
    const int x0 = static_cast<int>(fx);
    return Between(x0, fx - x0);
  }
  // 第 x0 列往右 u 处
  LinearColor Between(int x0, float u) const noexcept {
    const LinearColor &a = row_[static_cast<size_t>(x0)], &b = row_[static_cast<size_t>(x0) + 1];
    return LinearColor{a.r + (b.r - a.r) * u, a.g + (b.g - a.g) * u, a.b + (b.b - a.b) * u};
  }

 private:
  const std::vector<LinearColor>& src_;
  std::vector<LinearColor> row_;
  int w_, h_;
};

}  // namespace suzu::render
