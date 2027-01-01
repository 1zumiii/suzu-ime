// 叠加各层的次序，以及线性画布的收尾：压缩高光、换成显示值、抖动
#include "scene_linear.h"

#include <cstring>

#include "scene_surface.h"
#include "scene_texture.h"

namespace suzu::render {
namespace {

constexpr float kPale = 0.35f;  // 压下去的亮度有几成变成偏白，鲜艳的强光才不会只剩一片纯色

// 保色相：三个分量按最亮的一项同比例缩。光从 kShoulder 起压缩，其余只截到白色
inline void Compress(float c[3], float light, float headroom) noexcept {
  const float most = std::max({c[0], c[1], c[2]});
  if (most <= kShoulder || (most <= 1.0f && light <= 0.0f)) return;
  const float room = headroom - kShoulder, x = (most - kShoulder) / room, soft = kShoulder + room * x / (1.0f + x);
  const float to = std::min(most, 1.0f) * (1.0f - light) + soft * light, k = to / most, pale = (1.0f - std::max(k, 1.0f / std::max(1.0f, most))) * kPale;
  for (int i = 0; i < 3; ++i) c[i] = c[i] * k + (to - c[i] * k) * pale;
}

inline bool Empty(const float* p) noexcept { return p[3] <= 0.0f && p[4] + p[5] + p[6] <= 0.0f; }

// 一个像素的显示值（预乘 BGR）。返回光的亮度
inline float Shown(const float* p, float headroom, float v[4]) noexcept {
  const float alpha = std::min(1.0f, p[3]);
  float peak = 0.0f;
  const auto encode = [v](float scale, float less) {
    int32_t at[4];
    (Sqrt(Min(F4::Load(v), 1.0f)) * 4096.0f + 0.5f).StoreInt(at);
    const float* table = EncodeRoot();
    for (int i = 0; i < 3; ++i) v[i] = table[at[i]] * scale - less;
  };
  if (alpha <= 0.0f) {  // 窗口背后只有光
    static const float kBehind = Decode(kWindowBehind);
    (F4::Load(p + 4) + kBehind).Store(v);
    peak = std::max({v[0], v[1], v[2]});
    if (peak > kShoulder) Compress(v, 1.0f, headroom);
    if (headroom <= 1.0f || peak <= 1.0f) encode(1.0f, kWindowBehind);
    else for (int i = 0; i < 3; ++i) v[i] = Encode(v[i]) - kWindowBehind;
    return peak;
  }
  {
    const F4 c = Max(alpha < 1.0f ? F4::Load(p) * (1.0f / alpha) : F4::Load(p), 0.0f);
    c.Store(v);
    const float most = std::max({v[0], v[1], v[2]});
    if (most > kShoulder) {
      const float light = std::clamp(p[7] / alpha, 0.0f, 1.0f);
      if (light > 0.02f) peak = most;
      Compress(v, light, headroom);
    }
    if (most <= 1.0f || headroom <= 1.0f) {
      encode(alpha, 0.0f);
    } else {
      for (int i = 0; i < 3; ++i) v[i] = Encode(v[i]) * alpha;
    }
  }
  const float open = 1.0f - alpha;
  if (open > 0.0f && p[4] + p[5] + p[6] > 0.0f) {
    // 窗口背后只能加亮：按背景折算出显示值该提高多少
    const float behind = open * kWindowBehind;
    float lit[3];
    for (int i = 0; i < 3; ++i) lit[i] = Decode(v[i] + behind) + p[4 + i] * open;
    peak = std::max({peak, lit[0], lit[1], lit[2]});
    Compress(lit, 1.0f, headroom);
    for (int i = 0; i < 3; ++i) v[i] += std::max(0.0f, Encode(lit[i]) - v[i] - behind);
  }
  return peak;
}

// 四个像素都是普通颜色时直接换好，返回假则没有动
inline bool Plain(const float* p, const float* noise, float amount, uint8_t* o) noexcept {
  static constexpr float kColor[4] = {1.0f, 1.0f, 1.0f, 0.0f};
  const F4 mask = F4::Load(kColor);
  const float a[4] = {p[3], p[11], p[19], p[27]};
  if (a[0] + a[1] + a[2] + a[3] <= 0.0f) {
    const F4 back = (F4::Load(p + 4) + F4::Load(p + 12) + F4::Load(p + 20) + F4::Load(p + 28)) * mask;
    return !AnyGt(back, 0.0f);
  }
  const F4 c[4] = {F4::Load(p), F4::Load(p + 8), F4::Load(p + 16), F4::Load(p + 24)};
  F4 over = 0.0f;
  for (int i = 0; i < 4; ++i) {
    over = Max(over, (c[i] - a[i] * (p[i * 8 + 7] > 0.0f ? kShoulder : 1.0f)) * mask);
    if (a[i] <= 0.9995f) over = Max(over, F4::Load(p + i * 8 + 4) * mask);
  }
  if (AnyGt(over, 0.0f)) return false;
  const float* table = EncodeRoot();
  for (int i = 0; i < 4; ++i, o += 4) {
    if (!(a[i] > 0.0f)) continue;
    const bool solid = a[i] > 0.9995f;
    int32_t at[4];
    (Sqrt(Max(solid ? c[i] : c[i] * (1.0f / a[i]), 0.0f)) * 4096.0f + 0.5f).StoreInt(at);
    const float scale = solid ? 255.0f : a[i] * 255.0f, bias = noise[i] * amount + 0.5f;
    for (int j = 0; j < 3; ++j) o[j] = static_cast<uint8_t>(table[at[j]] * scale + bias);
    o[3] = solid ? uint8_t{255} : static_cast<uint8_t>(scale + bias);
  }
  return true;
}

uint16_t Half(float v) noexcept {
  if (!(v > 6.2e-5f)) return 0;
  uint32_t u = 0;
  v = std::min(v, 64.0f);
  std::memcpy(&u, &v, sizeof(u));
  return static_cast<uint16_t>((u - 0x38000000u + 0x1000u) >> 13);
}

}  // namespace

template <class P>
void SceneRenderer::Compose(const Scene& s, float glow, bool blooms, std::vector<P>& out) {
  for (size_t i = 0; i < s.elements.size(); ++i) DrawShadow(s, static_cast<int>(i), out);
  for (size_t i = 0; i < s.elements.size(); ++i) DrawOutline(s, static_cast<int>(i), out);
  DrawSurfaceFx(s, out);
  PlanRefraction(s);
  DrawOverlays(s, glow, out);
  DrawSprites(s, false, out);
  DrawSprites(s, true, out);
  if (blooms) AddBloom(s, out);
}

template <class P>
void SceneRenderer::Cap(const Scene& s, std::vector<P>& out) {
  if (s.pixel == nullptr && s.text_slide.active && !ink_.dry.empty()) CompositeSlideText(s.text_slide, ink_, s.width, s.height, out);
  DrawFrontMesh(s, out);
  DrawGlass(s, out);
}

void SceneRenderer::Develop(const Scene& s, std::vector<uint8_t>& out) {
  if (s.pixel != nullptr) {  // 像素装置自带颜色和网点，在 8 位上画
    FinishLinear(canvas_, s.width, s.height, !hard_, out);
    pixel_.Draw(*s.pixel, s.width, s.height, out);
    Cap(s, out);
    return;
  }
  Cap(s, canvas_);
  const float most = 1.0f + (std::min(headroom_, kMostHeadroom) - 1.0f) * Sat(s.hdr);
  if (most > 1.0f && !hard_) {
    peak_ = FinishExtended(canvas_, s.width, s.height, most, extended_);
    out.clear();
    return;
  }
  peak_ = FinishLinear(canvas_, s.width, s.height, !hard_, out);
}

float FinishLinear(const std::vector<float>& canvas, int width, int height, bool dither, std::vector<uint8_t>& out) {
  out.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0);
  float peak = 0.0f;
  const float amount = dither ? 0.5f : 0.0f;
  for (int y = 0; y < height; ++y) {
    const float* noise = NoiseRow(y + 5);
    const float* p = &canvas[static_cast<size_t>(y) * static_cast<size_t>(width) * 8];
    uint8_t* o = &out[static_cast<size_t>(y) * static_cast<size_t>(width) * 4];
    for (int x = 0; x < width; ++x, p += 8, o += 4) {
      // 四个一组，都不用压缩、背后也没有光的走近路
      while (x % 4 == 0 && x + 4 <= width && Plain(p, &noise[(x + 12) & (kNoiseSide - 1)], amount, o)) x += 4, p += 32, o += 16;
      if (x >= width) break;
      if (Empty(p)) continue;
      float v[4];
      peak = std::max(peak, Shown(p, 1.0f, v));
      const bool solid = p[3] > 0.9995f;
      const float bias = noise[(x + 12) & (kNoiseSide - 1)] * amount + 0.5f, alpha = solid ? 255.0f : p[3] > 0.0f ? p[3] * 255.0f + bias : 0.0f;
      const float most = solid || p[4] + p[5] + p[6] > 0.0f ? 255.0f : std::floor(alpha);  // 加在窗口背后的光可以比透明度亮
      for (int i = 0; i < 3; ++i) o[i] = static_cast<uint8_t>(std::min(most, v[i] * 255.0f + bias));
      o[3] = static_cast<uint8_t>(alpha);
    }
  }
  return peak;
}

float FinishExtended(const std::vector<float>& canvas, int width, int height, float headroom, std::vector<uint16_t>& out) {
  // 不透明又不用压缩的像素直接查表
  static const std::vector<uint16_t> half = [] {
    std::vector<uint16_t> t(4097);
    for (size_t i = 0; i < t.size(); ++i) t[i] = Half(EncodeRoot()[i]);
    return t;
  }();
  constexpr uint16_t kOne = 0x3C00;
  float peak = 0.0f;
  out.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0);
  const float* p = canvas.data();
  for (size_t at = 0; at < out.size(); at += 4, p += 8) {
    if (p[3] > 0.9995f && std::max({p[0], p[1], p[2]}) <= (p[7] > 0.0f ? kShoulder : 1.0f)) {
      int32_t i[4];
      (Sqrt(Clamp(F4::Load(p), 0.0f, 1.0f)) * 4096.0f + 0.5f).StoreInt(i);
      out[at] = half[static_cast<size_t>(i[2])], out[at + 1] = half[static_cast<size_t>(i[1])], out[at + 2] = half[static_cast<size_t>(i[0])], out[at + 3] = kOne;
      continue;
    }
    if (Empty(p)) continue;
    float v[4];
    peak = std::max(peak, Shown(p, headroom, v));
    out[at] = Half(v[2]), out[at + 1] = Half(v[1]), out[at + 2] = Half(v[0]), out[at + 3] = p[3] >= 1.0f ? kOne : Half(p[3]);
  }
  return peak;
}

template void SceneRenderer::Compose(const Scene&, float, bool, std::vector<uint8_t>&);
template void SceneRenderer::Compose(const Scene&, float, bool, std::vector<float>&);
template void SceneRenderer::Cap(const Scene&, std::vector<uint8_t>&);

}  // namespace suzu::render
