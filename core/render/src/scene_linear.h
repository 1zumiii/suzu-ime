#pragma once

// 线性浮点画布，场景打开高动态范围时用。每像素 8 个数：预乘的线性 BGRA；窗口背后那部分要加亮多少（BGR）；
// 亮部里有几成是光（模型、反光、泛光），光可以压缩或超过白色，底板和文字照原色显示。
// 光与描边按线性混合；影子、纹理和文字仍按显示空间混合，深浅和字的粗细与原来一样。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

#include "scene_internal.h"

namespace suzu::render {

template <class P>
inline constexpr size_t kSpan = std::is_same_v<P, float> ? 8 : 4;  // 每像素几个数
inline constexpr float kWindowBehind = 0.24f;  // 窗口后面有什么无从得知，加亮时按偏暗的背景折算
inline constexpr float kMostHeadroom = 2.5f;   // 最亮到白色的几倍。候选框是盯着看的，不用满屏幕的余量

// 线性到显示值的表。下标取平方根，暗处也够细
inline const float* EncodeRoot() noexcept {
  static const std::vector<float> table = [] {
    std::vector<float> t(4097);
    for (int i = 0; i <= 4096; ++i) {
      const float s = static_cast<float>(i) / 4096.0f, v = s * s;
      t[static_cast<size_t>(i)] = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    }
    return t;
  }();
  return table.data();
}
inline float Encode(float l) noexcept {
  if (!(l > 0.0f)) return 0.0f;
  return l <= 1.0f ? EncodeRoot()[static_cast<size_t>(std::sqrt(l) * 4096.0f + 0.5f)] : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
}
inline float Decode(float v) noexcept { return v <= 1.0f ? DecodeSrgb(v * 255.0f) : std::pow((v + 0.055f) / 1.055f, 2.4f); }
inline float Linear8(uint8_t v) noexcept {
  static const std::array<float, 256> table = [] {
    std::array<float, 256> t{};
    for (int i = 0; i < 256; ++i) t[static_cast<size_t>(i)] = ToLinear(Rgba{static_cast<uint8_t>(i), 0, 0, 255}).r;
    return t;
  }();
  return table[v];
}
// 显示值乘上 k，相当于线性值乘多少
inline float ShadeLinear(float k) noexcept { return k * k * (0.8f + 0.2f * k); }

inline float AlphaOf(const uint8_t* o) noexcept { return o[3] / 255.0f; }
inline float AlphaOf(const float* o) noexcept { return o[3]; }

// 盖上一层线性的颜色，k 为盖住多少。light 为其中有几成是光
inline void LayOver(float* o, const LinearColor& c, float k, float light = 0.0f) noexcept {
  const float keep = 1.0f - k;
  o[0] = o[0] * keep + c.b * k, o[1] = o[1] * keep + c.g * k, o[2] = o[2] * keep + c.r * k;
  o[3] = o[3] * keep + k, o[7] = o[7] * keep + light * k;
}
inline void LayUnder(float* o, const LinearColor& c, float k, float light = 0.0f) noexcept {
  const float room = (1.0f - o[3]) * k;
  if (!(room > 0.0f)) return;
  o[0] += c.b * room, o[1] += c.g * room, o[2] += c.r * room, o[3] += room, o[7] += light * room;
}
// 再加一些光，不改变透明度。o[7] 按光占的比例提高
inline void LayLight(float* o, const LinearColor& c, float k) noexcept {
  const float more = Luma(c) * k;
  o[0] += c.b * k, o[1] += c.g * k, o[2] += c.r * k;
  if (more > 0.0f) o[7] += (o[3] - o[7]) * more / Luma(LinearColor{o[2], o[1], o[0]});
}

// 一种颜色的光。会散出泛光的东西本身就比白色亮，bloom 越大越亮；暗的颜色不变
struct Beam {
  LinearColor color{};
  float light = 0.0f;
  Beam(const Rgba& c, float bloom = 0.0f) noexcept : color{Linear8(c.r), Linear8(c.g), Linear8(c.b)} {
    if (!(bloom > 0.0f)) return;
    const float most = std::max({color.r, color.g, color.b}), gain = 1.0f + 0.4f * bloom * most * most;
    color = LinearColor{color.r * gain, color.g * gain, color.b * gain}, light = 1.0f;
  }
};

template <class P>
using Ink = std::conditional_t<std::is_same_v<P, float>, Beam, Rgba>;  // 各种画布上混合时用的颜色
template <class P>
inline Ink<P> Dye(const Rgba& c, float bloom) noexcept {
  if constexpr (std::is_same_v<P, float>) return Beam(c, bloom);
  else return c;
}

inline void BlendOver(float* o, const Beam& c, float k, float) noexcept { LayOver(o, c.color, k, c.light); }
inline void BlendUnder(float* o, const Beam& c, float k, float) noexcept { LayUnder(o, c.color, k, c.light); }
inline void BlendBetween(float* o, const Beam& c, float k, float below, float) noexcept {
  const float t = o[3], b = std::clamp(below, 0.0f, std::max(0.0f, t));
  const float keep = t > 0.0f ? 1.0f - k * b / t : 1.0f, room = (1.0f - t + b) * k;
  if (room <= 0.0f) return;
  o[0] = o[0] * keep + c.color.b * room, o[1] = o[1] * keep + c.color.g * room, o[2] = o[2] * keep + c.color.r * room;
  o[3] = o[3] * keep + room, o[7] = o[7] * keep + c.light * room;
}

// 按显示空间盖上一层：v 为预乘的显示值 BGR，k 为不透明度
inline void DisplayOver(float* o, const float v[3], float k) noexcept {
  const float keep = 1.0f - k, was = o[3], now = was * keep + k;
  if (!(now > 0.0f)) return;
  for (int i = 0; i < 3; ++i) {
    const float shown = was > 0.0f ? was * Encode(o[i] / was) : 0.0f;
    o[i] = now * Decode((shown * keep + v[i]) / now);
  }
  o[3] = now, o[7] *= keep;
}
inline void ShadeOver(float* o, const Rgba& c, float k, float) noexcept {
  const float v[3] = {c.b / 255.0f * k, c.g / 255.0f * k, c.r / 255.0f * k};
  DisplayOver(o, v, k);
}
inline void ShadeOver(uint8_t* o, const Rgba& c, float k, float bias) noexcept { BlendOver(o, c, k, bias); }

// 打好光的一排像素写进画布。底板照原来压缩到白色以内；exact 为真时不压缩，只截断。
// model 为 1 的是模型，留着原来的亮度，算作光
inline void LayRow(float* o, F4 b, F4 g, F4 r, F4 inv, F4 alpha, F4 cover, F4 model, bool exact, int n) noexcept {
  constexpr float kMost = 12.0f;  // 反光的尖峰再高也看不出差别
  const auto one = [&](F4 c, float* to) {
    const F4 raw = c * inv;
    (SelectGt(model, 0.5f, Clamp(raw, 0.0f, kMost), exact ? Clamp(raw, 0.0f, 1.0f) : ToneMap(raw)) * alpha).Store(to);
  };
  float vb[4], vg[4], vr[4], va[4], vw[4];
  one(b, vb), one(g, vg), one(r, vr);
  SelectGt(cover, 0.9995f, 1.0f, Max(cover, 0.0f)).Store(va), (model * alpha).Store(vw);
  for (int i = 0; i < n; ++i, o += 8) o[0] = vb[i], o[1] = vg[i], o[2] = vr[i], o[3] = va[i], o[4] = o[5] = o[6] = 0.0f, o[7] = vw[i];
}

// 画完之后统一换成显示值，dither 为假时不抖动。返回光的部分里最亮处，超过 1 才值得用扩展范围
// rows 为每一行画过的列，其余是空的
using RowSpans = std::vector<std::pair<int, int>>;
float FinishLinear(const std::vector<float>& canvas, int width, int height, const RowSpans& rows, const PixelArea& area, bool dither, Crew* crew, std::vector<uint8_t>& out);
// 扩展范围的成图：预乘 RGBA，半精度，sRGB 曲线。headroom 为最亮到白色的几倍。返回值同上
float FinishExtended(const std::vector<float>& canvas, int width, int height, const RowSpans& rows, const PixelArea& area, float headroom, Crew* crew, std::vector<uint16_t>& out);

}  // namespace suzu::render
