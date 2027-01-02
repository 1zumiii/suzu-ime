#pragma once

// 场景渲染各部分共用的小工具：噪声、色调、投影、比较与叠加。只供 scene_*.cpp 使用。

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "scene_blur.h"
#include "simd4.h"
#include "suzu/render/scene.h"

namespace suzu::render {

inline constexpr int kMaxSide = 8192;
// 网格每轴超采样数：模型合计占的像素多时少取几个，免得每帧太久
inline constexpr int kModelSamples = 3;
inline constexpr float kModelRoom = 1.4f;  // 模型四周留多大，在这以内浮动不必重算整张图
inline constexpr float kBloomReach = 28.0f;     // 泛光最远散到多少 dp，是最宽那份的三倍
inline constexpr float kRefractReach = 3.2f;    // 透光的模型看得到身后多大一圈，半径的几倍
inline constexpr float kFineModelPixels = 200e3f, kFairModelPixels = 600e3f;
// 一帧里所有光环加起来最多算多少次像素距离，超出时收窄柔光
inline constexpr float kRingBudget = 16e6f;
inline constexpr float kShoulder = 0.8f; // 超过此亮度开始压缩高光

// 高度 h 的朗伯面光源照到平面上的核 h²/(π(d²+h²)²) 恰好是高斯核的指数混合：
// ∫ h² e^{-t h²} · G(σ²=1/2t) dt。取四个等权分位点，σ = h / sqrt(-2 ln(1-u))。
inline constexpr std::array<float, 4> kLambertSigma{1.9350f, 1.0314f, 0.7140f, 0.4904f};
inline constexpr float kGlareSigma = 2.5f;

inline float Sat(float v) noexcept { return std::clamp(v, 0.0f, 1.0f); }
float Ease(SceneSelectFeel feel, float t) noexcept;  // 见 scene_motion.cpp

inline float Luma(const LinearColor& c) noexcept { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }
// 像素噪声，[-1, 1)。查表比逐像素算散列快，256 像素的周期在这种幅度下看不出来
inline constexpr int kNoiseSide = 256;
inline const std::vector<float>& NoiseTable() {
  static const std::vector<float> table = [] {
    std::vector<float> t(static_cast<size_t>(kNoiseSide) * kNoiseSide);
    for (size_t i = 0; i < t.size(); ++i) {
      uint32_t h = static_cast<uint32_t>(i % kNoiseSide) * 374761393u + static_cast<uint32_t>(i / kNoiseSide) * 668265263u;
      h = (h ^ (h >> 13)) * 1274126177u;
      h ^= h >> 16;
      t[i] = static_cast<float>(h & 0xFFFFu) / 32768.0f - 1.0f;
    }
    return t;
  }();
  return table;
}
inline const float* NoiseRow(int y) noexcept { return &NoiseTable()[static_cast<size_t>(y & (kNoiseSide - 1)) * kNoiseSide]; }

inline const std::vector<float>& EncodeTable() {
  static const std::vector<float> table = [] {
    std::vector<float> t(4097);
    for (int i = 0; i <= 4096; ++i) {
      const float l = static_cast<float>(i) / 4096.0f;
      t[static_cast<size_t>(i)] =
          (l <= 0.0031308f ? 12.92f * l : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f);
    }
    return t;
  }();
  return table;
}

inline const std::array<float, 257>& DecodeSrgbTable() noexcept {
  static const std::array<float, 257> table = [] {
    std::array<float, 257> t{};
    for (int i = 0; i < 257; ++i) t[static_cast<size_t>(i)] = ToLinear(Rgba{static_cast<uint8_t>(std::min(i, 255)), 0, 0, 255}).r;
    return t;
  }();
  return table;
}
inline float DecodeSrgb(float v) noexcept {  // [0, 255]，在表里按比例取
  const std::array<float, 257>& table = DecodeSrgbTable();
  const float at = std::clamp(v, 0.0f, 255.0f);
  const size_t i = static_cast<size_t>(at);
  return table[i] + (table[i + 1] - table[i]) * (at - static_cast<float>(i));
}

inline F4 DecodeSrgb(F4 v) noexcept {  // 四个一起取
  const F4 at = Clamp(v, 0.0f, 255.0f);
  int32_t i[4];
  at.StoreInt(i);
  const float* t = DecodeSrgbTable().data();
  const float a[4] = {t[i[0]], t[i[1]], t[i[2]], t[i[3]]}, b[4] = {t[i[0] + 1], t[i[1] + 1], t[i[2] + 1], t[i[3] + 1]};
  return F4::Load(a) + (F4::Load(b) - F4::Load(a)) * (at - F4::FromInt(i));
}

inline F4 ToneMap(F4 v) noexcept {
  constexpr float room = 1.0f - kShoulder;
  if (!AnyGt(v, kShoulder)) return Max(v, 0.0f);
  const F4 x = (v - kShoulder) / room;
  return SelectGt(v, kShoulder, F4(kShoulder) + F4(room) * x / (F4(1.0f) + x), Max(v, 0.0f));
}

inline float RectDistance(ShapeKind shape, const RectF& rect, float corner, float px, float py) noexcept {
  const float hw = rect.Width() * 0.5f, hh = rect.Height() * 0.5f;
  const float c = std::clamp(corner, 0.0f, std::min(hw, hh));
  const float ax = std::fabs(px - (rect.left + hw)), ay = std::fabs(py - (rect.top + hh));
  if (shape == ShapeKind::kChamferRect) {
    return std::max({ax - hw, ay - hh, (ax + ay - (hw + hh - c)) * 0.70710678f});
  }
  const float qx = ax - (hw - c), qy = ay - (hh - c);
  const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - c;
}
// 所在那一角的圆角。圆角不超过短边的一半，换角的地方距离是连续的
inline float CornerAt(const SceneElement& e, float px, float py) noexcept {
  if (!e.split) return e.corner;
  const bool left = px * 2.0f < e.rect.left + e.rect.right, top = py * 2.0f < e.rect.top + e.rect.bottom;
  return e.corners[top ? (left ? 0 : 1) : (left ? 3 : 2)];
}
inline float ShapeDistance(const SceneElement& e, float px, float py) noexcept {
  float d = RectDistance(e.shape, e.rect, CornerAt(e, px, py), px, py);
  if (!e.clip.Empty()) d = std::max(d, RectDistance(e.clip_shape, e.clip, e.clip_corner, px, py));
  if (!e.hole.Empty()) d = std::max(d, -RectDistance(e.shape, e.hole, px * 2.0f < e.hole.left + e.hole.right ? e.hole_left : e.hole_right, px, py));
  return d;
}

// 金属的底色随高度变化：t 从上到下 0 到 1，streak 为这一行的拉丝噪声。
// 深色也要看得出反光，所以除了按比例变化，还按底色的色相加一点亮度
inline LinearColor Metal(const LinearColor& c, float metal, float t, float streak) noexcept {
  const float sky = 0.5f + 0.5f * std::cos(3.14159265f * Sat(t));
  const float mul = 1.0f + metal * (0.7f * sky - 0.35f + 0.08f * streak);
  const float add = metal * (0.045f * sky + 0.006f * (1.0f + streak)) / std::max({c.r, c.g, c.b, 1e-3f});
  return LinearColor{c.r * (mul + add), c.g * (mul + add), c.b * (mul + add)};
}

// 抛光金属映出周围：上半映着天光，中线偏下是压暗的地平线，再往下是一点反弹光
inline LinearColor Polish(const LinearColor& c, float amount, float t) noexcept {
  const auto ease = [](float v) { v = Sat(v); return v * v * (3.0f - 2.0f * v); };
  const float sky = 1.0f - ease((t - 0.12f) / 0.4f), bounce = ease((t - 0.62f) / 0.38f);
  const float mul = 1.0f + amount * (0.95f * sky + 0.35f * bounce - 0.45f);
  return LinearColor{c.r * mul, c.g * mul, c.b * mul};
}

// 宝石的一个切面，n 为朝向（y 向下）。光从左上来：迎光面亮，背光面深，正对反射方向时整面闪一下，
// 透进去的光从对面的下方露出来一些
inline LinearColor Facet(const LinearColor& c, float gem, float nx, float ny) noexcept {
  const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
  const float lit = std::max(0.0f, -0.52f * nx - 0.62f * ny + 0.59f * nz);
  const float through = std::max(0.0f, 0.60f * nx + 0.66f * ny + 0.45f * nz);
  const float half = std::max(0.0f, -0.29f * nx - 0.35f * ny + 0.89f * nz);
  const float shade = 0.22f + 1.25f * lit * lit + 0.45f * through * through * through;
  const float flash = 0.5f * std::pow(half, 60.0f);
  const auto deep = [](float v) { return v * v * std::sqrt(std::max(v, 0.0f)) * 2.1f; };  // 光在里面走得远，颜色更浓
  LinearColor d{deep(c.r), deep(c.g), deep(c.b)};
  const float most = std::max({d.r, d.g, d.b, 1e-4f}), grey = Luma(d);
  const float vivid = 1.9f - 0.9f * (most - std::min({d.r, d.g, d.b})) / most;            // 越淡的颜色加得越多
  const auto one = [&](float v, float x) { return v + (std::max(0.0f, grey + (x - grey) * vivid) * shade + flash - v) * gem; };
  return LinearColor{one(c.r, d.r), one(c.g, d.g), one(c.b, d.b)};
}

// 光源越大、离得越近，投影越软
inline float ShadowSoftness(const SceneLight& l) noexcept {
  return std::clamp((l.half_w + l.half_h) * 0.5f / std::max(1.0f, l.position.z), 0.4f, 1.0f);
}
inline constexpr float kMaxSlope = 0.6f;

struct Shadow {
  float dx = 0.0f, dy = 0.0f, sigma = 1.0f;
  RectF bounds{};
};

// 没有灯时的投影：正上方偏后的一大片柔光
inline constexpr float kSkySlope = 0.3f, kSkySoftness = 1.0f, kSkyShare = 0.3f;

// light 为空表示没有灯
inline Shadow MakeShadow(const SceneElement& e, const SceneLight* light) noexcept {
  Shadow s;
  if (light == nullptr) {
    s.dy = kSkySlope * e.elevation;
    s.sigma = std::max(0.5f, e.elevation * kSkySoftness);
  } else {
    const SceneLight& l = *light;
    const float z = std::max(1.0f, l.position.z);
    const float cx = (e.rect.left + e.rect.right) * 0.5f, cy = (e.rect.top + e.rect.bottom) * 0.5f;
    s.dx = std::clamp((cx - l.position.x) / z, -kMaxSlope, kMaxSlope) * e.elevation;
    s.dy = std::clamp((cy - l.position.y) / z, -kMaxSlope, kMaxSlope) * e.elevation;
    s.sigma = std::max(0.5f, e.elevation * ShadowSoftness(l));
  }
  const float r = 2.0f * s.sigma;
  s.bounds = RectF{e.rect.left + s.dx - r, e.rect.top + s.dy - r,
                   e.rect.right + s.dx + r, e.rect.bottom + s.dy + r};
  return s;
}

// 同一行上相邻四个像素的投影浓度，式子与 ShapeDistance 相同
inline F4 RectDistance(ShapeKind shape, const RectF& rect, float corner, const Shadow& s, F4 px, float py) noexcept {
  const float hw = rect.Width() * 0.5f, hh = rect.Height() * 0.5f;
  const float c = std::clamp(corner, 0.0f, std::min(hw, hh));
  const F4 ax = Abs(px - (s.dx + rect.left + hw));
  const float ay = std::fabs(py - s.dy - (rect.top + hh));
  if (shape == ShapeKind::kChamferRect) {
    return Max(Max(ax - hw, ay - hh), (ax + (ay - (hw + hh - c))) * 0.70710678f);
  }
  const F4 qx = ax - (hw - c);
  const float qy = ay - (hh - c), oy = std::max(qy, 0.0f);
  const F4 ox = Max(qx, 0.0f);
  return Sqrt(ox * ox + oy * oy) + Min(Max(qx, qy), 0.0f) - c;
}
// 同一行上相邻四个像素到形状边缘的距离，式子与 ShapeDistance 相同
inline F4 ShapeDistance4(const SceneElement& e, const Shadow& s, F4 px, float py) noexcept {
  F4 d = 0.0f;
  if (e.split) {
    // 左右两角各算一遍，按在哪半边取
    const bool top = (py - s.dy) * 2.0f < e.rect.top + e.rect.bottom;
    d = SelectGt(px, s.dx + (e.rect.left + e.rect.right) * 0.5f, RectDistance(e.shape, e.rect, e.corners[top ? 1 : 2], s, px, py),
                 RectDistance(e.shape, e.rect, e.corners[top ? 0 : 3], s, px, py));
  } else {
    d = RectDistance(e.shape, e.rect, e.corner, s, px, py);
  }
  if (!e.clip.Empty()) d = Max(d, RectDistance(e.clip_shape, e.clip, e.clip_corner, s, px, py));
  // 两边内角不同时各算一遍取里面的，差别只在角上
  if (!e.hole.Empty()) {
    const F4 l = RectDistance(e.shape, RectF{e.hole.left, e.hole.top, e.hole.right + e.hole.Width(), e.hole.bottom}, e.hole_left, s, px, py);
    const F4 r = RectDistance(e.shape, RectF{e.hole.left - e.hole.Width(), e.hole.top, e.hole.right, e.hole.bottom}, e.hole_right, s, px, py);
    d = Max(d, F4(0.0f) - Max(l, r));
  }
  return d;
}
inline F4 ShapeDistance4(const SceneElement& e, F4 px, float py) noexcept { return ShapeDistance4(e, Shadow{}, px, py); }
inline F4 ShadowAt(const SceneElement& e, const Shadow& s, F4 px, float py) noexcept {
  const F4 t = Clamp(F4(0.5f) - ShapeDistance4(e, s, px, py) / (4.0f * s.sigma), 0.0f, 1.0f);
  return t * t * (F4(3.0f) - t * 2.0f);
}

inline bool Same(const LinearColor& a, const LinearColor& b) noexcept {
  return a.r == b.r && a.g == b.g && a.b == b.b;
}
inline bool Same(const SceneEnvironment& a, const SceneEnvironment& b) noexcept {
  return a.intensity == b.intensity && a.turn == b.turn && a.size == b.size && a.soft == b.soft && Same(a.sky, b.sky) && Same(a.ground, b.ground) && Same(a.window, b.window);
}
inline bool SameStops(const SurfaceMaterial& a, const SurfaceMaterial& b) noexcept {
  if (a.stops != b.stops) return false;
  for (size_t i = 0; i < static_cast<size_t>(a.stops); ++i) {
    if (a.stop_at[i] != b.stop_at[i] || !Same(a.stop_base[i], b.stop_base[i]) || !Same(a.stop_glow[i], b.stop_glow[i])) return false;
  }
  return true;
}
inline bool Same(const SurfaceMaterial& a, const SurfaceMaterial& b) noexcept {
  if (!SameStops(a, b) || a.maps != b.maps || a.map_size != b.map_size || a.map_x != b.map_x || a.map_y != b.map_y || a.map_relief != b.map_relief) return false;
  return a.gradient == b.gradient && a.gradient_angle == b.gradient_angle && Same(a.base_end, b.base_end) &&
         Same(a.emission_end, b.emission_end) && a.dot_spacing == b.dot_spacing && a.dot_radius == b.dot_radius &&
         a.dot_strength == b.dot_strength && a.texture == b.texture && a.texture_front == b.texture_front && a.dot_tint == b.dot_tint &&
         a.dot_color.r == b.dot_color.r && a.dot_color.g == b.dot_color.g && a.dot_color.b == b.dot_color.b && a.lit == b.lit && Same(a.base, b.base) && a.opacity == b.opacity && a.roughness == b.roughness &&
         Same(a.emission, b.emission) && a.thickness == b.thickness && a.grain == b.grain && a.metal == b.metal && a.reflect == b.reflect;
}
inline bool SameShape(const SceneElement& a, const SceneElement& b) noexcept {
  return a.shape == b.shape && a.rect.left == b.rect.left && a.rect.top == b.rect.top &&
         a.rect.right == b.rect.right && a.rect.bottom == b.rect.bottom && a.corner == b.corner && a.split == b.split && (!a.split || a.corners == b.corners) && a.clip_corner == b.clip_corner && a.clip_shape == b.clip_shape && a.hole_left == b.hole_left && a.hole_right == b.hole_right &&
         a.hole.left == b.hole.left && a.hole.top == b.hole.top && a.hole.right == b.hole.right && a.hole.bottom == b.hole.bottom && a.clip.left == b.clip.left && a.clip.top == b.clip.top &&
         a.clip.right == b.clip.right && a.clip.bottom == b.clip.bottom;
}
inline bool Same(const SceneElement& a, const SceneElement& b) noexcept { return SameShape(a, b) && Same(a.material, b.material); }
inline bool SameHeights(const std::vector<SceneElement>& a, const std::vector<SceneElement>& b) noexcept {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const SceneElement& x, const SceneElement& y) { return x.elevation == y.elevation; });
}
inline bool Same(const SceneRefract& a, const SceneRefract& b) noexcept {
  return a.on == b.on && a.amount == b.amount && a.ior == b.ior && a.dispersion == b.dispersion && a.density == b.density && a.tinted == b.tinted && Same(a.tint, b.tint);
}
inline bool Same(const SceneModel& a, const SceneModel& b) noexcept {
  return a.bright == b.bright && a.opacity == b.opacity && Same(a.tint, b.tint) && Same(a.glow, b.glow) && a.mesh == b.mesh && a.x == b.x && a.y == b.y && a.radius == b.radius &&
         a.rotation.x == b.rotation.x && a.rotation.y == b.rotation.y &&
         a.squash.x == b.squash.x && a.squash.y == b.squash.y && a.squash.z == b.squash.z && a.bend_x == b.bend_x && a.bend_z == b.bend_z && a.perspective == b.perspective &&
         a.rotation.z == b.rotation.z && a.gem == b.gem && a.relief == b.relief && Same(a.refract, b.refract) && a.lit == b.lit;
}
inline bool Same(const SceneHalo& a, const SceneHalo& b) noexcept {
  return a.x == b.x && a.y == b.y && a.rx == b.rx && a.ry == b.ry && a.opacity == b.opacity &&
         a.color.r == b.color.r && a.color.g == b.color.g && a.color.b == b.color.b;
}
template <class T>
inline bool Same(const std::vector<T>& a, const std::vector<T>& b) noexcept {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](const T& x, const T& y) { return Same(x, y); });
}

inline bool Glows(const SceneModel& m) noexcept {
  return m.mesh != nullptr && (Luma(m.glow) > 0.0f || std::any_of(m.mesh->parts.begin(), m.mesh->parts.end(), [](const Mesh::Part& p) {
           return Luma(p.material.emission) > 0.0f;
         }));
}

// 渐变在一点的位置 [0, 1]
struct Ramp {
  float ax = 0.0f, ay = 0.0f, c = 0.0f;
  Ramp(const RectF& r, float angle) noexcept {
    const float dx = std::cos(angle) * r.Width() * 0.5f, dy = std::sin(angle) * r.Height() * 0.5f;
    const float k = 0.5f / std::max(1e-3f, dx * dx + dy * dy);
    ax = dx * k, ay = dy * k;
    c = 0.5f - ax * (r.left + r.right) * 0.5f - ay * (r.top + r.bottom) * 0.5f;
  }
  float At(float x, float y) const noexcept { return Sat(ax * x + ay * y + c); }
};
inline LinearColor Mix(const LinearColor& a, const LinearColor& b, float t) noexcept {
  return LinearColor{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

// 渐变在 t 处的颜色，at 由小到大
inline LinearColor StopColor(const std::array<LinearColor, 4>& c, const std::array<float, 4>& at, int n, float t) noexcept {
  size_t i = 0;
  while (static_cast<int>(i) < n - 2 && t >= at[i + 1]) ++i;
  const float span = at[i + 1] - at[i];
  return Mix(c[i], c[i + 1], span > 0.0f ? Sat((t - at[i]) / span) : t < at[i] ? 0.0f : 1.0f);
}
// 材质里每一处自发光
template <class F>
inline void EachGlow(SurfaceMaterial& m, F&& f) {
  f(m.emission), f(m.emission_end);
  for (size_t i = 0; i < static_cast<size_t>(m.stops); ++i) f(m.stop_glow[i]);
}

// 叠加层直接在 8 位输出上按显示空间混合，与平台后端画文字的方式一致。bias 为 [0, 1) 抖动
inline void BlendOver(uint8_t* o, const Rgba& c, float k, float bias) noexcept {
  const float keep = 1.0f - k, a = k * 255.0f;
  o[0] = static_cast<uint8_t>(std::min(255.0f, o[0] * keep + c.b * k + bias));
  o[1] = static_cast<uint8_t>(std::min(255.0f, o[1] * keep + c.g * k + bias));
  o[2] = static_cast<uint8_t>(std::min(255.0f, o[2] * keep + c.r * k + bias));
  o[3] = static_cast<uint8_t>(std::min(255.0f, o[3] * keep + a + bias));
  for (int i = 0; i < 3; ++i) o[i] = std::min(o[i], o[3]);
}
inline void BlendUnder(uint8_t* o, const Rgba& c, float k, float bias) noexcept {
  const float room = (255 - o[3]) / 255.0f * k;
  if (room <= 0.0f) return;
  o[3] = static_cast<uint8_t>(std::min(255.0f, o[3] + room * 255.0f + bias));
  o[0] = static_cast<uint8_t>(std::min<float>(o[3], o[0] + c.b * room + bias));
  o[1] = static_cast<uint8_t>(std::min<float>(o[3], o[1] + c.g * room + bias));
  o[2] = static_cast<uint8_t>(std::min<float>(o[3], o[2] + c.r * room + bias));
}

// 画在两层表面之间：below 是这个像素里位于它下面的表面还露出的比例。
// 为 0 时等于垫在后面，等于 o 的不透明度时等于盖在上面
inline void BlendBetween(uint8_t* o, const Rgba& c, float k, float below, float bias) noexcept {
  const float t = o[3] / 255.0f, b = std::clamp(below, 0.0f, t);
  const float keep = t > 0.0f ? 1.0f - k * b / t : 1.0f, room = (1.0f - t + b) * k;
  if (room <= 0.0f) return;
  o[3] = static_cast<uint8_t>(std::min(255.0f, o[3] * keep + room * 255.0f + bias));
  o[0] = static_cast<uint8_t>(std::min<float>(o[3], o[0] * keep + c.b * room + bias));
  o[1] = static_cast<uint8_t>(std::min<float>(o[3], o[1] * keep + c.g * room + bias));
  o[2] = static_cast<uint8_t>(std::min<float>(o[3], o[2] * keep + c.r * room + bias));
}

inline Vec3 Rotate(Vec3 v, const Vec3& cs_x, const Vec3& cs_y, const Vec3& cs_z) noexcept {
  v = Vec3{v.x, v.y * cs_x.x - v.z * cs_x.y, v.y * cs_x.y + v.z * cs_x.x};
  v = Vec3{v.x * cs_y.x + v.z * cs_y.y, v.y, -v.x * cs_y.y + v.z * cs_y.x};
  return Vec3{v.x * cs_z.x - v.y * cs_z.y, v.x * cs_z.y + v.y * cs_z.x, v.z};
}

// 按形变和旋转摆好的顶点与法线，仍在模型自己的尺度上
void PoseVertices(const Mesh& mesh, const SceneModel& m, std::vector<Vec3>& pos, std::vector<Vec3>& nrm);

// 光环每一段怎么走：步长随线的粗细放宽，但折线偏离圆弧不超过 0.1 像素
struct RingSteps {
  int per_segment = 1;  // 每段弧分成几步
  int drawn = 1;        // 实际画几步：一段长过相邻两段的间隔时，后面的部分被下一段盖住，不必画
};
inline RingSteps PlanRing(const SceneRing& r, float glow) noexcept {
  const float radius = std::max(r.rx, r.ry), length = r.arc * radius;
  const float pad = r.width * 0.5f + 0.5f + glow;
  const float step = std::max(6.0f, std::min(pad * 0.5f, std::sqrt(0.8f * radius)));
  int n = static_cast<int>(std::min(length / step, 255.0f)) + 1;
  // 拖尾逐步变淡，步数太少看得出台阶
  if (r.trail != 0.0f) n = std::max(n, std::min(48, static_cast<int>(std::min(length / 6.0f, 255.0f)) + 1));
  const float share = 6.2831853f / (static_cast<float>(r.count) * std::max(1e-3f, r.arc));
  return RingSteps{n, share < 1.0f ? std::min(n, static_cast<int>(std::ceil(n * share)) + 1) : n};
}
// 画这个环大约要算多少次像素距离
inline float RingWork(const SceneRing& r, float glow) noexcept {
  const float pad = 2.0f * (r.width * 0.5f + 0.5f + glow) + 1.0f;
  const RingSteps steps = PlanRing(r, glow);
  const float reach = r.radial > 0.0f ? r.radial : r.arc * std::max(r.rx, r.ry) / static_cast<float>(steps.per_segment);
  const float strokes = static_cast<float>(r.count) * static_cast<float>(r.radial > 0.0f ? 1 : steps.drawn);
  return strokes * (pad + reach) * (pad + reach);
}

}  // namespace suzu::render
