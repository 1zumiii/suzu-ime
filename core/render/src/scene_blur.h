#pragma once

// 低分辨率缓冲的模糊与放大，自发光扩散和投影共用。

#include <algorithm>
#include <cstddef>
#include <vector>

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

inline std::vector<LinearColor> Blurred(const std::vector<LinearColor>& src, int w, int h, float sigma) {
  std::vector<LinearColor> a = src, b(src.size());
  for (int r : BoxBlurRadii(sigma)) {
    if (r <= 0) continue;
    for (int y = 0; y < h; ++y) BoxPass(&a[static_cast<size_t>(y) * w], &b[static_cast<size_t>(y) * w], w, 1, r);
    for (int x = 0; x < w; ++x) BoxPass(&b[static_cast<size_t>(x)], &a[static_cast<size_t>(x)], h, w, r);
  }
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
