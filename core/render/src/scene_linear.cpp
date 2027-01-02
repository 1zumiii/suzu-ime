// 叠加各层的次序，以及线性画布的收尾：压缩高光、换成显示值、抖动
#include "scene_linear.h"

#include <cstring>
#include <mutex>

#include "scene_crew.h"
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

// Compress 的四路版，c 为三个分量
inline void Compress4(F4 (&c)[3], F4 most, F4 light, float headroom) noexcept {
  const float room = headroom - kShoulder;
  const F4 x = (most - kShoulder) / room, soft = F4(kShoulder) + F4(room) * x / (F4(1.0f) + x);
  const F4 to = Min(most, 1.0f) * (F4(1.0f) - light) + soft * light, k = to / Max(most, 1e-6f), pale = (F4(1.0f) - Max(k, F4(1.0f) / Max(most, 1.0f))) * kPale;
  // 不用压缩的原样留着
  const F4 need = SelectGt(most, kShoulder, SelectGt(most, 1.0f, 1.0f, SelectGt(light, 0.0f, 1.0f, 0.0f)), 0.0f);
  for (F4& v : c) v = SelectGt(need, 0.0f, v * k + (to - v * k) * pale, v);
}
inline F4 Encode4(F4 v) noexcept { return Lookup(EncodeRoot(), Sqrt(Min(Max(v, 0.0f), 1.0f)) * 4096.0f + 0.5f); }
inline F4 Decode4(F4 v) noexcept { return DecodeSrgb(v * 255.0f); }  // v 不大于 1

// Shown 的四路版：四个像素一起换。v 为蓝、绿、红，alpha 与 back 为不透明度和背后有没有光。
// 有分量超过白色、要用幂函数换算时返回假，由 Shown 逐个算
inline bool Shown4(const float* p, float headroom, float& peak, F4 (&v)[3], F4& alpha, F4& back) noexcept {
  F4 c[3] = {F4::Load(p), F4::Load(p + 8), F4::Load(p + 16)}, lit[3] = {F4::Load(p + 4), F4::Load(p + 12), F4::Load(p + 20)}, light = F4::Load(p + 28);
  alpha = F4::Load(p + 24);
  Turn(c[0], c[1], c[2], alpha), Turn(lit[0], lit[1], lit[2], light);
  back = lit[0] + lit[1] + lit[2];
  const F4 a = Min(alpha, 1.0f), inv = SelectGt(1.0f, a, F4(1.0f) / Max(a, 1e-30f), 1.0f);
  const bool bare = AnyGt(1e-30f, a), behind = AnyGt(1.0f, a) && AnyGt(back, 0.0f);
  static const float kBehind = Decode(kWindowBehind);
  for (F4& x : c) x = SelectGt(1.0f, a, Max(x * inv, 0.0f), Max(x, 0.0f));
  F4 open_lit[3] = {lit[0] + kBehind, lit[1] + kBehind, lit[2] + kBehind};
  if (bare) for (int i = 0; i < 3; ++i) c[i] = SelectGt(a, 0.0f, c[i], open_lit[i]);
  const F4 most = Max(Max(c[0], c[1]), c[2]);
  if (headroom > 1.0f && AnyGt(most, 1.0f)) return false;
  F4 top = bare ? SelectGt(a, 0.0f, 0.0f, most) : F4(0.0f);
  if (AnyGt(most, kShoulder)) {
    const F4 share = SelectGt(a, 0.0f, Clamp(light / Max(a, 1e-30f), 0.0f, 1.0f), 1.0f);
    top = Max(top, SelectGt(most, kShoulder, SelectGt(share, 0.02f, most, 0.0f), 0.0f));
    Compress4(c, most, share, headroom);
  }
  const F4 scale = SelectGt(a, 0.0f, a, 1.0f), less = SelectGt(a, 0.0f, 0.0f, kWindowBehind);
  for (int i = 0; i < 3; ++i) v[i] = Encode4(c[i]) * scale - less;
  if (behind) {
    // 窗口背后只能加亮：按背景折算出显示值该提高多少
    const F4 open = F4(1.0f) - a, dim = open * kWindowBehind;
    F4 up[3] = {v[0] + dim, v[1] + dim, v[2] + dim};
    if (AnyGt(Max(Max(up[0], up[1]), up[2]), 1.0f)) return false;
    for (int i = 0; i < 3; ++i) up[i] = Decode4(up[i]) + lit[i] * open;
    const F4 bright = Max(Max(up[0], up[1]), up[2]), on = SelectGt(a, 0.0f, SelectGt(back, 0.0f, open, 0.0f), 0.0f);
    top = Max(top, SelectGt(on, 0.0f, bright, 0.0f));
    Compress4(up, bright, 1.0f, headroom);
    if (headroom > 1.0f && AnyGt(SelectGt(on, 0.0f, Max(Max(up[0], up[1]), up[2]), 0.0f), 1.0f)) return false;
    for (int i = 0; i < 3; ++i) v[i] = SelectGt(on, 0.0f, v[i] + Max(Encode4(up[i]) - v[i] - dim, 0.0f), v[i]);
  }
  // 什么都没有的像素不算
  const F4 any = Max(SelectGt(alpha, 0.0f, 1.0f, 0.0f), SelectGt(back, 0.0f, 1.0f, 0.0f));
  for (F4& x : v) x = SelectGt(any, 0.0f, x, 0.0f);
  float t[4];
  SelectGt(any, 0.0f, top, 0.0f).Store(t);
  peak = std::max({peak, t[0], t[1], t[2], t[3]});
  return true;
}

// 把要画的一块清空，画整张时连大小一起定好
template <class T, class Area>
void Wipe(std::vector<T>& out, int width, int height, const Area& area) {
  const size_t wide = static_cast<size_t>(width), size = wide * static_cast<size_t>(height) * 4;
  if (out.size() != size || (area.x0 == 0 && area.x1 >= width && area.y0 == 0 && area.y1 == height)) {
    out.assign(size, T{});
    return;
  }
  for (int y = area.y0; y < area.y1; ++y) std::fill_n(&out[(static_cast<size_t>(y) * wide + static_cast<size_t>(area.x0)) * 4], static_cast<size_t>(std::min(area.x1, width) - area.x0) * 4, T{});
}

// 几个线程各自求出的最大值
struct Highest {
  std::mutex lock;
  float value = 0.0f;
  void Add(float v) {
    const std::lock_guard<std::mutex> hold(lock);
    value = std::max(value, v);
  }
};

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
  if (s.pixel == nullptr && s.text_slide.active && !ink_.dry.empty()) {
    int room = 0;  // 微颤时文字会挪开几个像素
    for (int i = 0; i < s.text_slide.spot_count; ++i) room = std::max({room, std::abs(s.text_slide.spots[static_cast<size_t>(i)].dx), std::abs(s.text_slide.spots[static_cast<size_t>(i)].dy)});
    const int x = s.text_slide.origin_x - ink_.margin, y = s.text_slide.origin_y - ink_.margin;
    touched_.Add(Box{std::max(0, x + ink_.left - room), std::max(0, y + ink_.top - room), std::min(s.width, x + ink_.right + room), std::min(s.height, y + ink_.bottom + room)});
    CompositeSlideText(s.text_slide, ink_, s.width, s.height, out);
  }
  DrawFrontMesh(s, out);
  DrawGlass(s, out);
}

float SceneRenderer::Brightest(const Scene& s) const noexcept {
  return s.linear && s.pixel == nullptr && !hard_ ? 1.0f + (std::min(headroom_, kMostHeadroom) - 1.0f) * Sat(s.hdr) : 1.0f;
}

void SceneRenderer::Develop(const Scene& s, std::vector<uint8_t>& out) {
  if (s.pixel != nullptr) {  // 像素装置自带颜色和网点，在 8 位上画
    FinishLinear(canvas_, s.width, s.height, touched_.rows, view_, !hard_, crew_.get(), out);
    pixel_.Draw(*s.pixel, s.width, s.height, out);
    Cap(s, out);
    return;
  }
  Cap(s, canvas_);
  const float most = Brightest(s);
  if (most > 1.0f) {
    peak_ = FinishExtended(canvas_, s.width, s.height, touched_.rows, view_, most, crew_.get(), extended_);
    out.clear();
    return;
  }
  peak_ = FinishLinear(canvas_, s.width, s.height, touched_.rows, view_, !hard_, crew_.get(), out);
}

float FinishLinear(const std::vector<float>& canvas, int width, int height, const RowSpans& rows, const PixelArea& area, bool dither, Crew* crew, std::vector<uint8_t>& out) {
  Wipe(out, width, height, area);
  Highest highest;
  const float amount = dither ? 0.5f : 0.0f;
  Rows(crew, area.y0, area.y1, [&](int first, int last) {
    float peak = 0.0f;
    for (int y = first; y < last; ++y) {
      const float* noise = NoiseRow(y + 5);
      const int from = std::max(area.x0, rows[static_cast<size_t>(y)].first / 4 * 4), to = std::min({width, area.x1, (rows[static_cast<size_t>(y)].second + 3) / 4 * 4});
      if (to <= from) continue;
      const size_t at = static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(from);
      const float* p = &canvas[at * 8];
      uint8_t* o = &out[at * 4];
      for (int x = from; x < to; ++x, p += 8, o += 4) {
        // 四个一组，都不用压缩、背后也没有光的走近路
        while (x % 4 == 0 && x + 4 <= to && Plain(p, &noise[(x + 12) & (kNoiseSide - 1)], amount, o)) x += 4, p += 32, o += 16;
        if (x >= to) break;
        if (x % 4 == 0 && x + 4 <= to) {
          F4 v[3] = {0.0f, 0.0f, 0.0f}, a = 0.0f, back = 0.0f;
          if (Shown4(p, 1.0f, peak, v, a, back)) {
            const F4 bias = F4::Load(&noise[(x + 12) & (kNoiseSide - 1)]) * amount + 0.5f;
            const F4 any = Max(SelectGt(a, 0.0f, 1.0f, 0.0f), SelectGt(back, 0.0f, 1.0f, 0.0f));
            const F4 alpha = SelectGt(a, 0.9995f, 255.0f, SelectGt(a, 0.0f, a * 255.0f + bias, 0.0f));
            int32_t whole[4];
            alpha.StoreInt(whole);
            const F4 most = SelectGt(a, 0.9995f, 255.0f, SelectGt(back, 0.0f, 255.0f, F4::FromInt(whole)));
            for (F4& c : v) c = SelectGt(any, 0.0f, Max(Min(c * 255.0f + bias, most), 0.0f), 0.0f);
            Pack(v[0], v[1], v[2], alpha, o);
            x += 3, p += 24, o += 12;
            continue;
          }
        }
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
    highest.Add(peak);
  });
  return highest.value;
}

float FinishExtended(const std::vector<float>& canvas, int width, int height, const RowSpans& rows, const PixelArea& area, float headroom, Crew* crew, std::vector<uint16_t>& out) {
  // 不透明又不用压缩的像素直接查表
  static const std::vector<uint16_t> half = [] {
    std::vector<uint16_t> t(4097);
    for (size_t i = 0; i < t.size(); ++i) t[i] = Half(EncodeRoot()[i]);
    return t;
  }();
  constexpr uint16_t kOne = 0x3C00;
  Wipe(out, width, height, area);
  Highest highest;
  const auto line = [&](size_t first, size_t last, float& peak) {
    const float* p = &canvas[first * 2];
    for (size_t at = first; at < last; at += 4, p += 8) {
      if (p[3] > 0.9995f && std::max({p[0], p[1], p[2]}) <= (p[7] > 0.0f ? kShoulder : 1.0f)) {
        int32_t i[4];
        (Sqrt(Clamp(F4::Load(p), 0.0f, 1.0f)) * 4096.0f + 0.5f).StoreInt(i);
        out[at] = half[static_cast<size_t>(i[2])], out[at + 1] = half[static_cast<size_t>(i[1])], out[at + 2] = half[static_cast<size_t>(i[0])], out[at + 3] = kOne;
        continue;
      }
      if (Empty(p)) continue;
      if (F4 c[3] = {0.0f, 0.0f, 0.0f}, a = 0.0f, back = 0.0f; at + 16 <= last && Shown4(p, headroom, peak, c, a, back)) {
        float v[4][4];
        Turn(c[2], c[1], c[0], a);
        c[2].Store(v[0]), c[1].Store(v[1]), c[0].Store(v[2]), a.Store(v[3]);
        for (size_t i = 0; i < 4; ++i) {
          uint16_t* o = &out[at + i * 4];
          for (int j = 0; j < 3; ++j) o[j] = Half(v[i][j]);
          o[3] = v[i][3] >= 1.0f ? kOne : Half(v[i][3]);
        }
        at += 12, p += 24;
        continue;
      }
      float v[4];
      peak = std::max(peak, Shown(p, headroom, v));
      out[at] = Half(v[2]), out[at + 1] = Half(v[1]), out[at + 2] = Half(v[0]), out[at + 3] = p[3] >= 1.0f ? kOne : Half(p[3]);
    }
  };
  Rows(crew, area.y0, area.y1, [&](int first, int last) {
    float peak = 0.0f;
    for (int y = first; y < last; ++y) {
      const int from = std::max(area.x0, rows[static_cast<size_t>(y)].first), to = std::min({width, area.x1, rows[static_cast<size_t>(y)].second});
      const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
      if (to > from) line((row + static_cast<size_t>(from)) * 4, (row + static_cast<size_t>(to)) * 4, peak);
    }
    highest.Add(peak);
  });
  return highest.value;
}

template void SceneRenderer::Compose(const Scene&, float, bool, std::vector<uint8_t>&);
template void SceneRenderer::Compose(const Scene&, float, bool, std::vector<float>&);
template void SceneRenderer::Cap(const Scene&, std::vector<uint8_t>&);

}  // namespace suzu::render
