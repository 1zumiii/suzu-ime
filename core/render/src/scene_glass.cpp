// 盖在文字前面的玻璃：边缘鼓起，折弯底下的字和底板，再叠上自己映出的光。
// 形状不变时，每个像素往哪里取样、加多少光都不变，只算一次；之后每帧只是照着搬。
#include <algorithm>
#include <cmath>
#include <cstring>

#include "scene_crew.h"
#include "scene_environment.h"
#include "scene_linear.h"

namespace suzu::render {
namespace {

constexpr float kIndex = 1.5f;  // 玻璃的折射率
constexpr float kSplit = 0.3f;  // dispersion 为 1 时红蓝的折射率各偏多少。真玻璃只有百分之一，在候选框这么小的边缘上看不出来

bool Same(const SceneGlass& a, const SceneGlass& b) noexcept {
  return a.thickness == b.thickness && a.bend == b.bend && a.dispersion == b.dispersion && a.shine == b.shine && a.soft == b.soft && a.tint == b.tint && render::Same(a.color, b.color);
}
// 取样的位置：往回 k 倍的偏移，不出玻璃的范围
struct Spot {
  size_t at = 0;
  float u = 0.0f, v = 0.0f;
};
inline Spot SpotAt(const GlassPixel& p, float k, size_t x, size_t y, size_t w, size_t h, size_t row, size_t n) noexcept {
  const float sx = std::clamp(static_cast<float>(x) - p.dx * k, 0.0f, static_cast<float>(w - 1)), sy = std::clamp(static_cast<float>(y) - p.dy * k, 0.0f, static_cast<float>(h - 1));
  const size_t ix = static_cast<size_t>(sx), iy = static_cast<size_t>(sy);
  return Spot{iy * row + ix * n, sx - static_cast<float>(ix), sy - static_cast<float>(iy)};
}

// 高动态画布上的一个像素
inline void ThroughGlass(const GlassPixel& p, const float* below, size_t row, size_t w, size_t h, size_t x, size_t y, const float tint[3], float* o) noexcept {
  const auto sample = [&](float k, F4& front, F4& back) {
    const Spot at = SpotAt(p, k, x, y, w, h, row, 8);
    const float* q = below + at.at;
    const auto mix = [&](const float* q) {
      const F4 a = F4::Load(q) + (F4::Load(q + 8) - F4::Load(q)) * at.u, b = F4::Load(q + row) + (F4::Load(q + row + 8) - F4::Load(q + row)) * at.u;
      return a + (b - a) * at.v;
    };
    front = mix(q), back = mix(q + 4);
  };
  float stain[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  for (size_t i = 0; i < 3; ++i) stain[i] = ShadeLinear(1.0f + (tint[i] - 1.0f) * p.tint * p.cover);
  F4 front = F4::Load(o), back = F4::Load(o + 4), seen = front, seen_back = back;  // 平的地方不折弯，底下就是原处
  if (p.dx != 0.0f || p.dy != 0.0f) {
    sample(1.0f, seen, seen_back);
    if (p.split != 0.0f) {  // 蓝和红各按自己的折射率取
      F4 side = 0.0f, side_back = 0.0f;
      float a[4], b[4], c[4], d[4];
      seen.Store(a), seen_back.Store(b);
      for (const int i : {0, 2}) {
        sample(i == 0 ? 1.0f + p.split : 1.0f - p.split, side, side_back);
        side.Store(c), side_back.Store(d);
        a[i] = c[i], b[i] = d[i];
      }
      seen = F4::Load(a), seen_back = F4::Load(b);
    }
  }
  ((front + (seen - front) * p.cover) * F4::Load(stain)).Store(o);
  ((back + (seen_back - back) * p.cover) * F4::Load(stain)).Store(o + 4);
  LayLight(o, p.light, 1.0f);
  // 光比底下还实的地方，透明度跟着提，颜色仍是预乘的
  o[3] = std::max(o[3], std::min(1.0f, Encode(std::max({o[0], o[1], o[2]}))));
}

// 8 位画面上的四个像素
inline void ThroughGlass4(const GlassPixel* p, const uint8_t* below, size_t row, size_t w, size_t h, size_t x, size_t y, const float tint[3], const float* encode, uint8_t* o) noexcept {
  static_assert(sizeof(GlassPixel) == 8 * sizeof(float));
  const float* f = &p->dx;
  F4 dx = F4::Load(f), dy = F4::Load(f + 8), cover = F4::Load(f + 16), depth = F4::Load(f + 24);
  F4 split = F4::Load(f + 4), red = F4::Load(f + 12), green = F4::Load(f + 20), blue = F4::Load(f + 28);
  Turn(dx, dy, cover, depth), Turn(split, red, green, blue);
  F4 c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  Unpack(o, c[0], c[1], c[2], c[3]);
  F4 seen[4] = {c[0], c[1], c[2], c[3]};  // 平的地方不折弯，底下就是原处
  if (AnyGt(Abs(dx) + Abs(dy), 0.0f)) {
    const auto sample = [&](F4 k, F4 (&to)[4]) {
      static constexpr float kStep[4] = {0.0f, 1.0f, 2.0f, 3.0f};
      const F4 sx = Clamp(F4(static_cast<float>(x)) + F4::Load(kStep) - dx * k, 0.0f, static_cast<float>(w - 1)), sy = Clamp(F4(static_cast<float>(y)) - dy * k, 0.0f, static_cast<float>(h - 1));
      int32_t ix[4], iy[4];
      sx.StoreInt(ix), sy.StoreInt(iy);
      const F4 u = sx - F4::FromInt(ix), v = sy - F4::FromInt(iy);
      uint8_t near[4][16];  // 左上、右上、左下、右下
      for (size_t i = 0; i < 4; ++i) {
        const uint8_t* q = below + static_cast<size_t>(iy[i]) * row + static_cast<size_t>(ix[i]) * 4;
        std::memcpy(&near[0][i * 4], q, 4), std::memcpy(&near[1][i * 4], q + 4, 4), std::memcpy(&near[2][i * 4], q + row, 4), std::memcpy(&near[3][i * 4], q + row + 4, 4);
      }
      F4 q[4][4] = {{0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 0.0f}};
      for (int i = 0; i < 4; ++i) Unpack(near[i], q[i][0], q[i][1], q[i][2], q[i][3]);
      for (int i = 0; i < 4; ++i) {
        const F4 a = q[0][i] + (q[1][i] - q[0][i]) * u, b = q[2][i] + (q[3][i] - q[2][i]) * u;
        to[i] = Whole(a + (b - a) * v + 0.5f);
      }
    };
    sample(1.0f, seen);
    if (AnyGt(Abs(split), 0.0f)) {
      F4 side[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      sample(F4(1.0f) + split, side), seen[0] = side[0];
      sample(F4(1.0f) - split, side), seen[2] = side[2];
    }
  }
  const F4 light[3] = {blue, green, red};
  F4 next[4] = {0.0f, 0.0f, 0.0f, 0.0f}, most = 0.0f;
  for (int i = 0; i < 3; ++i) {
    const F4 stained = (c[i] + (seen[i] - c[i]) * cover) * (F4(1.0f) + F4(tint[i] - 1.0f) * depth * cover);
    const F4 lit = Lookup(encode, Min(DecodeSrgb(stained) + light[i], 1.0f) * 4096.0f) * 255.0f;
    most = Max(most, lit);
    next[i] = Whole(lit + 0.5f);
  }
  next[3] = Whole(Max(c[3] + (seen[3] - c[3]) * cover, most));
  for (int i = 0; i < 3; ++i) next[i] = Min(next[i], next[3]);
  for (int i = 0; i < 4; ++i) c[i] = SelectGt(cover, 0.0f, next[i], c[i]);
  Pack(c[0], c[1], c[2], c[3], o);
}

}  // namespace

// 边缘是四分之一圆，往里是平的；厚到半个高度就成了一根圆管
void SceneRenderer::ShapeGlass(const Scene& s, const SceneElement& e, GlassShell& shell) {
  const SceneGlass& g = e.glass;
  const Box box{std::clamp(static_cast<int>(e.rect.left) - 1, 0, s.width) / 4 * 4, std::clamp(static_cast<int>(e.rect.top) - 1, 0, s.height),
                (std::clamp(static_cast<int>(e.rect.right) + 2, 0, s.width) + 3) / 4 * 4, std::clamp(static_cast<int>(e.rect.bottom) + 2, 0, s.height)};
  shell.from = e, shell.env = s.environment, shell.width = s.width, shell.height = s.height, shell.unit = s.bloom_unit, shell.box = box;
  const size_t w = static_cast<size_t>(std::max(0, box.x1 - box.x0));
  shell.at.assign(w * static_cast<size_t>(std::max(0, box.y1 - box.y0)), GlassPixel{});
  const float deep = std::clamp(g.thickness, 1.0f, std::max(1.0f, std::min(e.rect.Width(), e.rect.Height()) * 0.5f));
  const Surroundings around(s);
  const float soft = std::max(0.01f, g.soft + s.environment.soft);
  const LinearColor &sky = s.environment.sky, &ground = s.environment.ground, &win = s.environment.window;
  for (int y = box.y0; y < box.y1; ++y) {
    const float py = y + 0.5f;
    for (int x = box.x0; x < box.x1; x += 4) {
      const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
      const F4 px = F4::Load(xs), d = ShapeDistance4(e, px, py);
      if (!AnyGt(0.5f, d)) continue;
      const F4 gx = ShapeDistance4(e, px + 0.5f, py) - ShapeDistance4(e, px - 0.5f, py);
      const F4 gy = ShapeDistance4(e, px, py + 0.5f) - ShapeDistance4(e, px, py - 0.5f);
      // out：从平顶往边缘走了多远，也就是法线倾角的正弦
      const F4 out = Clamp(F4(1.0f) + d / deep, 0.0f, 0.985f), up = Sqrt(F4(1.0f) - out * out);
      // 竖直看下去的光线进玻璃后折向里侧，走过这一处的厚度时偏开多少
      const auto shifted = [&](float index) {
        const F4 in = out / index, in_up = Sqrt(F4(1.0f) - in * in);
        return up * deep * (out * in_up - up * in) / Max(up * in_up + out * in, 0.05f) * g.bend;
      };
      const F4 shift = shifted(kIndex);
      float vs[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      if (g.dispersion > 0.0f) ((shifted(kIndex + kSplit * g.dispersion) - shifted(kIndex - kSplit * g.dispersion)) * 0.5f / Max(shift, 1e-3f)).Store(vs);
      F4 nv = 1.0f;
      const Surroundings::Light at = around.At(px, py, gx * out, gy * out, up, soft, soft, nv);
      const F4 edge = F4(1.0f) - Min(nv, 1.0f), e2 = edge * edge, k = (F4(kGlaze) + F4(1.0f - kGlaze) * e2 * e2 * edge) * g.shine;
      const F4 cover = Clamp(F4(0.5f) - d, 0.0f, 1.0f);
      float vx[4], vy[4], vk[4], vc[4], vr[4], vg[4], vb[4], vp[4];
      (gx * shift).Store(vx), (gy * shift).Store(vy), Min(k, 1.0f).Store(vk), cover.Store(vc);
      Max(at.up * sky.r + at.down * ground.r + at.lamp * win.r - FacingLight(sky.r, ground.r), 0.0f).Store(vr);
      Max(at.up * sky.g + at.down * ground.g + at.lamp * win.g - FacingLight(sky.g, ground.g), 0.0f).Store(vg);
      Max(at.up * sky.b + at.down * ground.b + at.lamp * win.b - FacingLight(sky.b, ground.b), 0.0f).Store(vb);
      // 越靠边，光在玻璃里走得越远，颜色越重
      (F4(g.tint) * (F4(0.35f) + out * out * 0.65f)).Store(vp);
      for (int i = 0; i < 4; ++i) {
        if (vc[i] <= 0.0f || x + i >= s.width) continue;
        shell.at[static_cast<size_t>(y - box.y0) * w + static_cast<size_t>(x - box.x0 + i)] =
            GlassPixel{vx[i], vy[i], vc[i], vp[i], vs[i], LinearColor{vr[i] * vk[i] * vc[i], vg[i] * vk[i] * vc[i], vb[i] * vk[i] * vc[i]}};
      }
    }
  }
}

bool SceneRenderer::StillFits(const Scene& s, const SceneElement& e, const GlassShell& g) noexcept {
  return g.width == s.width && g.height == s.height && g.unit == s.bloom_unit && SameShape(g.from, e) && Same(g.from.glass, e.glass) && render::Same(g.env, s.environment);
}

template <class P>
void SceneRenderer::DrawGlass(const Scene& s, std::vector<P>& out) {
  size_t used = 0;
  constexpr size_t n = kSpan<P>;
  std::vector<P>& below = std::get<std::vector<P>>(under_glass_);
  const std::vector<float>& encode = EncodeTable();
  for (const SceneElement& e : s.elements) {
    if (!(e.glass.thickness > 0.0f) || e.rect.Empty()) continue;
    // 换选时形状的先后会变，外形多半没变：从上一帧剩下的里面找
    const auto ready = std::find_if(glass_.begin() + static_cast<std::ptrdiff_t>(used), glass_.end(), [&](const GlassShell& g) { return StillFits(s, e, g); });
    if (ready == glass_.end()) {
      glass_.emplace_back();
      ShapeGlass(s, e, glass_.back());
      std::swap(glass_[used], glass_.back());
    } else {
      std::iter_swap(glass_.begin() + static_cast<std::ptrdiff_t>(used), ready);
    }
    const GlassShell& g = glass_[used++];
    // 取样的位置都在玻璃底下，先抄一份再改
    const Box& b = g.box;
    const size_t w = static_cast<size_t>(std::max(0, b.x1 - b.x0)), h = static_cast<size_t>(std::max(0, b.y1 - b.y0)), row = (w + 1) * n;
    if (w == 0 || h == 0) continue;
    touched_.Add(b);
    below.assign(row * (h + 1), P{});
    const size_t have = static_cast<size_t>(std::min(b.x1, s.width) - b.x0) * n;
    for (size_t y = 0; y < h; ++y) std::copy_n(&out[((static_cast<size_t>(b.y0) + y) * s.width + b.x0) * n], have, &below[y * row]);
    const LinearColor& c = g.from.glass.color;
    const float tint[3] = {c.b, c.g, c.r};
    Rows(crew_.get(), std::max(b.y0, near_view_.y0), std::min(b.y1, near_view_.y1), [&](int first, int last) {
      for (size_t y = static_cast<size_t>(first - b.y0); y < static_cast<size_t>(last - b.y0); ++y) {
        const auto place = [&, y](size_t x) { return &out[((static_cast<size_t>(b.y0) + y) * s.width + b.x0 + x) * n]; };
        for (size_t x = 0; x < w; x += 4) {
          const GlassPixel* p = &g.at[y * w + x];
          if (std::max({p[0].cover, p[1].cover, p[2].cover, p[3].cover}) <= 0.0f) continue;
          if constexpr (std::is_same_v<P, float>) {
            for (size_t i = 0; i < 4; ++i) {
              if (p[i].cover > 0.0f) ThroughGlass(p[i], &below[0], row, w, h, x + i, y, tint, place(x + i));
            }
          } else if ((x + 4) * n <= have) {
            ThroughGlass4(p, &below[0], row, w, h, x, y, tint, encode.data(), place(x));
          } else {  // 右边不满四个
            uint8_t last[16] = {};
            std::copy_n(place(x), have - x * n, last);
            ThroughGlass4(p, &below[0], row, w, h, x, y, tint, encode.data(), last);
            std::copy_n(last, have - x * n, place(x));
          }
        }
      }
    });
  }
  glass_.resize(used);
}

template void SceneRenderer::DrawGlass(const Scene&, std::vector<uint8_t>&);
template void SceneRenderer::DrawGlass(const Scene&, std::vector<float>&);

}  // namespace suzu::render
