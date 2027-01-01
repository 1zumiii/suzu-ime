// 盖在文字前面的玻璃：边缘鼓起，折弯底下的字和底板，再叠上自己映出的光。
// 形状不变时，每个像素往哪里取样、加多少光都不变，只算一次；之后每帧只是照着搬。
#include <algorithm>
#include <cmath>

#include "scene_environment.h"
#include "scene_linear.h"

namespace suzu::render {
namespace {

constexpr float kIndex = 1.5f;  // 玻璃的折射率
constexpr float kSplit = 0.3f;  // dispersion 为 1 时红蓝的折射率各偏多少。真玻璃只有百分之一，在候选框这么小的边缘上看不出来

bool Same(const SceneGlass& a, const SceneGlass& b) noexcept {
  return a.thickness == b.thickness && a.bend == b.bend && a.dispersion == b.dispersion && a.shine == b.shine && a.soft == b.soft && a.tint == b.tint && render::Same(a.color, b.color);
}
uint8_t Mix8(const uint8_t* p, size_t stride, size_t c, float u, float v) noexcept {
  const float a = p[c] + (p[c + 4] - p[c]) * u, b = p[c + stride] + (p[c + stride + 4] - p[c + stride]) * u;
  return static_cast<uint8_t>(a + (b - a) * v + 0.5f);
}
inline uint8_t MixAt(const uint8_t* p, size_t stride, size_t c, float u, float v) noexcept { return Mix8(p, stride, c, u, v); }
inline float MixAt(const float* p, size_t stride, size_t c, float u, float v) noexcept {
  const float a = p[c] + (p[c + 8] - p[c]) * u, b = p[c + stride] + (p[c + stride + 8] - p[c + stride]) * u;
  return a + (b - a) * v;
}

}  // namespace

// 边缘是四分之一圆，往里是平的；厚到半个高度就成了一根圆管
void SceneRenderer::ShapeGlass(const Scene& s, const SceneElement& e, GlassShell& shell) {
  const SceneGlass& g = e.glass;
  const Box box{std::clamp(static_cast<int>(e.rect.left) - 1, 0, s.width) / 4 * 4, std::clamp(static_cast<int>(e.rect.top) - 1, 0, s.height),
                (std::clamp(static_cast<int>(e.rect.right) + 2, 0, s.width) + 3) / 4 * 4, std::clamp(static_cast<int>(e.rect.bottom) + 2, 0, s.height)};
  shell.from = e, shell.env = s.environment, shell.width = s.width, shell.height = s.height, shell.unit = s.bloom_unit, shell.box = box;
  const size_t w = static_cast<size_t>(std::max(0, box.x1 - box.x0));
  shell.at.assign(w * static_cast<size_t>(std::max(0, box.y1 - box.y0)), GlassShell::Pixel{});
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
            GlassShell::Pixel{vx[i], vy[i], vc[i], vp[i], vs[i], LinearColor{vr[i] * vk[i] * vc[i], vg[i] * vk[i] * vc[i], vb[i] * vk[i] * vc[i]}};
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
    below.assign(row * (h + 1), P{});
    const size_t have = static_cast<size_t>(std::min(b.x1, s.width) - b.x0) * n;
    for (size_t y = 0; y < h; ++y) std::copy_n(&out[((static_cast<size_t>(b.y0) + y) * s.width + b.x0) * n], have, &below[y * row]);
    const LinearColor& c = g.from.glass.color;
    const float tint[3] = {c.b, c.g, c.r};
    for (size_t y = 0; y < h; ++y) {
      for (size_t x = 0; x < w; ++x) {
        const GlassShell::Pixel& p = g.at[y * w + x];
        if (p.cover <= 0.0f) continue;
        P* o = &out[((static_cast<size_t>(b.y0) + y) * s.width + b.x0 + x) * n];
        const auto sample = [&](size_t c, float k) {
          const float sx = std::clamp(static_cast<float>(x) - p.dx * k, 0.0f, static_cast<float>(w - 1)), sy = std::clamp(static_cast<float>(y) - p.dy * k, 0.0f, static_cast<float>(h - 1));
          const size_t ix = static_cast<size_t>(sx), iy = static_cast<size_t>(sy);
          return MixAt(&below[iy * row + ix * n], row, c, sx - static_cast<float>(ix), sy - static_cast<float>(iy));
        };
        const float bend[4] = {1.0f + p.split, 1.0f, 1.0f - p.split, 1.0f};
        const float light[3] = {p.light.b, p.light.g, p.light.r};
        if constexpr (std::is_same_v<P, float>) {
          for (size_t i = 0; i < 3; ++i) {
            const float seen = o[i] + (sample(i, bend[i]) - o[i]) * p.cover, stain = ShadeLinear(1.0f + (tint[i] - 1.0f) * p.tint * p.cover);
            o[i] = seen * stain, o[i + 4] = (o[i + 4] + (sample(i + 4, bend[i]) - o[i + 4]) * p.cover) * stain;
          }
          for (const size_t i : {size_t{3}, size_t{7}}) o[i] += (sample(i, 1.0f) - o[i]) * p.cover;
          LayLight(o, p.light, 1.0f);
          // 光比底下还实的地方，透明度跟着提，颜色仍是预乘的
          o[3] = std::max(o[3], std::min(1.0f, Encode(std::max({o[0], o[1], o[2]}))));
          continue;
        }
        float most = 0.0f;
        for (size_t i = 0; i < 4; ++i) {
          const float seen = o[i] + (sample(i, bend[i]) - o[i]) * p.cover;
          if (i == 3) {
            o[3] = static_cast<uint8_t>(std::max(seen, most));
            break;
          }
          const float stained = seen * (1.0f + (tint[i] - 1.0f) * p.tint * p.cover);
          const float lit = encode[static_cast<size_t>(std::min(1.0f, DecodeSrgb(stained) + light[i]) * 4096.0f)] * 255.0f;
          most = std::max(most, lit);
          o[i] = static_cast<uint8_t>(lit + 0.5f);
        }
        for (int i = 0; i < 3; ++i) o[i] = std::min(o[i], o[3]);
      }
    }
  }
  glass_.resize(used);
}

template void SceneRenderer::DrawGlass(const Scene&, std::vector<uint8_t>&);
template void SceneRenderer::DrawGlass(const Scene&, std::vector<float>&);

}  // namespace suzu::render
