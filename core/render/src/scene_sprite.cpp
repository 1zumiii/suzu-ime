// 贴图、表面花样和像素化
#include <algorithm>
#include <cmath>

#include "scene_linear.h"
#include "scene_surface.h"
#include "suzu/render/scene_parts.h"

namespace suzu::render {
namespace {

// 画面上的一段换算到贴图的格子：两头原样，中段拉长或重复
struct SpriteAxis {
  float half, unit, natural;
  bool stretch, repeat;
  int count, a, b;
  float squeeze = 1.0f, mid = 0.0f, period = 1.0f;

  SpriteAxis(float half_size, float cell, int n, bool on, bool tile, const std::array<int, 2>& cut)
      : half(half_size), unit(on ? cell : 2.0f * half_size / static_cast<float>(n)), natural(static_cast<float>(n) * unit), stretch(on), repeat(tile), count(n), a(cut[0]), b(cut[1]) {
    if (!stretch) return;
    const float ends = static_cast<float>(count - (b - a)) * unit, full = 2.0f * half;
    if (full < ends) squeeze = full / ends;
    mid = std::max(0.0f, full - ends);
    const float one = static_cast<float>(b - a) * unit;
    period = repeat && mid > 0.0f ? mid / std::max(1.0f, std::round(mid / one)) : std::max(mid, 1e-3f);
  }
  // v 从中心量起。落在外面时返回 -1
  int At(float v) const noexcept {
    v += half;
    if (v < 0.0f || v >= 2.0f * half) return -1;
    if (!stretch) return std::min(count - 1, static_cast<int>(v / unit));
    v /= squeeze;
    const float head = static_cast<float>(a) * unit;
    if (v < head) return std::min(a - 1, static_cast<int>(v / unit));
    if (v < head + mid) return std::min(b - 1, a + static_cast<int>(std::fmod(v - head, period) / period * static_cast<float>(b - a)));
    return std::clamp(b + static_cast<int>((v - head - mid) / unit), 0, count - 1);
  }
};

uint32_t Scramble(uint32_t x, uint32_t y, uint32_t seed) noexcept {
  uint32_t h = x * 374761393u + y * 668265263u + seed * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

uint8_t Quantized(float v, float levels) noexcept { return static_cast<uint8_t>(std::lround(std::round(v / 255.0f * levels) / levels * 255.0f)); }

}  // namespace

// 贴图和粒子按深度穿插。在后面的由近及远垫进去
template <class P>
void SceneRenderer::DrawSprites(const Scene& s, bool front, std::vector<P>& out) {
  const size_t n = s.sprites.size(), m = s.particles.size();
  for (size_t i = 0, j = 0; i + j < n + m;) {
    const SceneSprite* p = i < n ? &s.sprites[front ? i : n - 1 - i] : nullptr;
    const SceneParticles* g = j < m ? &s.particles[front ? j : m - 1 - j] : nullptr;
    const bool sprite = g == nullptr || (p != nullptr && (front ? p->z <= g->z : p->z > g->z));
    if (sprite) ++i;
    else ++j;
    if (((sprite ? p->z : g->z) >= 0.0f) != front) continue;
    if (sprite) DrawSprite(s, *p, front, out);
    else DrawParticles(s, *g, front, out);
  }
}

template <class P>
void SceneRenderer::DrawSprite(const Scene& s, const SceneSprite& p, bool front, std::vector<P>& out) {
  if (p.art == nullptr) return;
  const SpriteArt& art = *p.art;
  const std::vector<uint8_t>& frame = art.frames[static_cast<size_t>(p.frame) % art.frames.size()];
  std::vector<Rgba> colors(art.palette.size());
  std::vector<LinearColor> light(art.palette.size());
  const std::vector<float>& encode = EncodeTable();
  for (size_t c = 1; c < colors.size(); ++c) {
    const LinearColor l = ToLinear(art.palette[c]);
    light[c] = LinearColor{l.r * p.tint.r * p.bright + p.glow.r, l.g * p.tint.g * p.bright + p.glow.g, l.b * p.tint.b * p.bright + p.glow.b};
    const auto code = [&](float v) { return static_cast<uint8_t>(encode[static_cast<size_t>(Sat(v) * 4096.0f + 0.5f)] * 255.0f + 0.5f); };
    colors[c] = Rgba{code(light[c].r), code(light[c].g), code(light[c].b), 255};
  }
  const SpriteAxis ax(p.half_w, p.unit, art.width, p.stretch_x, p.repeat, p.cut_x), ay(p.half_h, p.unit, art.height, p.stretch_y, p.repeat, p.cut_y);
  const float cs = std::cos(p.angle), sn = std::sin(p.angle);
  const float rx = std::fabs(cs) * p.half_w + std::fabs(sn) * p.half_h, ry = std::fabs(sn) * p.half_w + std::fabs(cs) * p.half_h;
  // 不转的时候对齐到整像素，格子大小才一致
  const float ox = p.angle == 0.0f ? std::round(p.x - p.half_w) + p.half_w : p.x, oy = p.angle == 0.0f ? std::round(p.y - p.half_h) + p.half_h : p.y;
  const int x0 = std::max(0, static_cast<int>(std::floor(ox - rx))), x1 = std::min(s.width, static_cast<int>(std::ceil(ox + rx)));
  const int y0 = std::max(0, static_cast<int>(std::floor(oy - ry))), y1 = std::min(s.height, static_cast<int>(std::ceil(oy + ry)));
  touched_.Add(Box{x0, y0, x1, y1});
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const float dx = static_cast<float>(x) + 0.5f - ox, dy = static_cast<float>(y) + 0.5f - oy;
      const float lx = dx * cs + dy * sn, ly = dy * cs - dx * sn;
      const int cx = ax.At(p.flip ? -lx : lx), cy = ay.At(ly);
      if (cx < 0 || cy < 0) continue;
      const uint8_t c = frame[static_cast<size_t>(cy) * static_cast<size_t>(art.width) + static_cast<size_t>(cx)];
      if (c == 0) continue;
      P* o = &out[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * kSpan<P>];
      if constexpr (std::is_same_v<P, float>) {
        // 比白色还亮的才算光，其余照原色
        const float lit = Sat((std::max({light[c].r, light[c].g, light[c].b}) - 1.0f) * 4.0f);
        if (front) LayOver(o, light[c], p.opacity, lit);
        else LayUnder(o, light[c], p.opacity, lit);
      } else {
        if (front) BlendOver(o, colors[c], p.opacity, 0.5f);
        else BlendUnder(o, colors[c], p.opacity, 0.5f);
      }
      if (p.bloom > 0.0f && bright_w_ > 0) AddBrightModel(x, y, light[c], p.bloom * p.opacity);
    }
  }
}

bool SceneThemeSurfaceFx::Moves() const noexcept {
  return (line_speed != 0.0f && look.line_strength > 0.0f) || (noise_rate > 0.0f && look.noise > 0.0f) || (sweep_period > 0.0f && look.sweep > 0.0f);
}

SceneSurfaceFx SceneThemeSurfaceFx::At(float s, double t) const noexcept {
  SceneSurfaceFx o = look;
  o.line_spacing *= s, o.line_width *= s, o.noise_size = std::max(1.0f, o.noise_size * s);
  if (line_speed != 0.0f && o.line_spacing > 0.0f) o.line_shift = static_cast<float>(std::fmod(t * line_speed * s, static_cast<double>(o.line_spacing)));
  if (noise_rate > 0.0f) o.noise_seed = static_cast<uint32_t>(static_cast<uint64_t>(std::max(0.0, t) * noise_rate) % 65521u);
  // 整条光带从形状外面进来，再完全走出去
  if (sweep_period > 0.0f) o.sweep_at = static_cast<float>(std::fmod(t / sweep_period, 1.0)) * (1.0f + o.sweep_width) - o.sweep_width * 0.5f;
  return o;
}

template void SceneRenderer::DrawSprites(const Scene&, bool, std::vector<uint8_t>&);
template void SceneRenderer::DrawSprites(const Scene&, bool, std::vector<float>&);

template <class P>
void DrawSurfaceFx(const Scene& s, std::vector<P>& out) {
  for (size_t i = 0; i < s.elements.size(); ++i) {
    const SceneElement& e = s.elements[i];
    const SceneSurfaceFx& f = e.fx;
    if (!f.Any() || e.rect.Empty() || e.presence <= 0.0f) continue;
    const int x0 = std::max(0, static_cast<int>(e.rect.left) - 1), x1 = std::min(s.width, static_cast<int>(e.rect.right) + 2);
    const int y0 = std::max(0, static_cast<int>(e.rect.top) - 1), y1 = std::min(s.height, static_cast<int>(e.rect.bottom) + 2);
    const float ca = std::cos(f.sweep_angle), sa = std::sin(f.sweep_angle), w = e.rect.Width(), h = e.rect.Height();
    const float span = std::max(1.0f, std::fabs(ca) * w + std::fabs(sa) * h), mx = (e.rect.left + e.rect.right) * 0.5f, my = (e.rect.top + e.rect.bottom) * 0.5f;
    const Rgba white{255, 255, 255, 255}, black{0, 0, 0, 255};
    for (int y = y0; y < y1; ++y) {
      const float py = static_cast<float>(y) + 0.5f;
      float line = 0.0f;
      if (f.line_strength > 0.0f && f.line_spacing > 0.0f) {
        float at = std::fmod(py - 0.5f - e.rect.top - f.line_shift, f.line_spacing);
        if (at < 0.0f) at += f.line_spacing;
        line = std::clamp(std::min(f.line_width - at, 1.0f), 0.0f, 1.0f) * f.line_strength;
      }
      if (line <= 0.0f && f.noise <= 0.0f && f.sweep <= 0.0f) continue;
      for (int x = x0; x < x1; ++x) {
        const float px = static_cast<float>(x) + 0.5f, inside = Sat(0.5f - ShapeDistance(e, px, py)) * e.presence;
        P* o = &out[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * kSpan<P>];
        if (inside <= 0.0f || o[3] == 0) continue;
        const P alpha = o[3];
        float shown[3];
        bool changed = false;
        const auto load = [&]() { for (int j = 0; j < 3; ++j) shown[j] = Encode(static_cast<float>(o[j]) / alpha); };
        const auto lay = [&](const Rgba& c, float k) {
          if (k <= 0.0f) return;
          // 只改颜色，不改透明度
          if constexpr (std::is_same_v<P, float>) {
            if (!changed) load(), changed = true;
            const float to[3] = {c.b / 255.0f, c.g / 255.0f, c.r / 255.0f};
            for (int j = 0; j < 3; ++j) shown[j] += (to[j] - shown[j]) * k;
            return;
          }
          const float a = static_cast<float>(alpha) / 255.0f, to[3] = {c.b * a, c.g * a, c.r * a};
          for (int j = 0; j < 3; ++j) o[j] = static_cast<uint8_t>(static_cast<float>(o[j]) + (to[j] - static_cast<float>(o[j])) * k + 0.5f);
        };
        if (f.noise > 0.0f) {
          const uint32_t r = Scramble(static_cast<uint32_t>((px - e.rect.left) / f.noise_size + 1.0f), static_cast<uint32_t>((py - e.rect.top) / f.noise_size + 1.0f), f.noise_seed);
          const float v = static_cast<float>(r & 0xffff) / 32767.5f - 1.0f;
          lay(v > 0.0f ? white : black, std::fabs(v) * f.noise * inside);
        }
        if (f.sweep > 0.0f) {
          const float at = ((px - mx) * ca + (py - my) * sa) / span + 0.5f, d = Sat(1.0f - std::fabs(at - f.sweep_at) * 2.0f / f.sweep_width);
          lay(f.sweep_color, d * d * (3.0f - 2.0f * d) * f.sweep * inside);
        }
        lay(f.line_color, line * inside);
        if constexpr (std::is_same_v<P, float>) {
          for (int j = 0; j < 3 && changed; ++j) o[j] = alpha * Decode(shown[j]);
        }
      }
    }
  }
}

template void DrawSurfaceFx(const Scene&, std::vector<uint8_t>&);
template void DrawSurfaceFx(const Scene&, std::vector<float>&);

// 形状的边落在整格上，模型每格只取一次色，边缘就是硬的
bool SceneRenderer::RenderSmall(const Scene& s, int cell, int& w, int& h, std::vector<uint8_t>& out) {
  w = (s.width + cell - 1) / cell, h = (s.height + cell - 1) / cell;
  const float k = 1.0f / static_cast<float>(cell);
  Scene c = s;
  c.pixelate = ScenePixelate{}, c.text_slide = SceneTextSlide{}, c.pixel = nullptr;
  c.width = w, c.height = h, c.bloom_unit *= k;
  const auto snap = [&](RectF& r) {
    if (r.Empty()) return;
    r = RectF{std::round(r.left * k), std::round(r.top * k), std::round(r.right * k), std::round(r.bottom * k)};
    r.right = std::max(r.right, r.left + 1.0f), r.bottom = std::max(r.bottom, r.top + 1.0f);
  };
  for (SceneElement& e : c.elements) {
    snap(e.rect), snap(e.clip), snap(e.hole);
    for (float* v : {&e.corner, &e.clip_corner, &e.hole_left, &e.hole_right, &e.elevation, &e.material.thickness, &e.material.dot_spacing, &e.material.dot_radius, &e.material.map_size, &e.material.map_x, &e.material.map_y, &e.shadow.blur, &e.shadow.spread,
                     &e.shadow.dx, &e.shadow.dy, &e.glass.thickness}) *v *= k;
    for (float& v : e.corners) v *= k;
    const auto line = [&](float& v) { v = v > 0.0f ? std::max(1.0f, std::round(v * k)) : 0.0f; };
    line(e.outline.width);
    for (float& v : e.outline.stroke.sides) line(v);
    for (float& v : e.outline.stroke.corners) line(v);
    if (e.fx.line_strength > 0.0f) e.fx.line_spacing = std::max(2.0f, std::round(e.fx.line_spacing * k)), e.fx.line_width = std::max(1.0f, std::round(e.fx.line_width * k)), e.fx.line_shift = std::floor(e.fx.line_shift * k);
    e.fx.noise_size = std::max(1.0f, e.fx.noise_size * k);
  }
  for (SceneModel& m : c.models) m.x *= k, m.y *= k, m.radius *= k, m.lift *= k;
  for (SceneLight& l : c.lights) l.position = Vec3{l.position.x * k, l.position.y * k, l.position.z * k}, l.half_w *= k, l.half_h *= k;
  for (SceneGlow& g : c.glows) {
    g.position = Vec3{g.position.x * k, g.position.y * k, g.position.z * k}, g.reach *= k;
    for (SceneGlow::Point& p : g.tail) p.x *= k, p.y *= k;
  }
  for (SceneHalo& o : c.halos) o.x *= k, o.y *= k, o.rx *= k, o.ry *= k;
  for (SceneRing& r : c.rings) r.x *= k, r.y *= k, r.rx *= k, r.ry *= k, r.width = std::max(1.0f, r.width * k), r.radial *= k, r.glow *= k, r.lift *= k;
  for (SceneSprite& p : c.sprites) {
    p.x *= k, p.y *= k;
    // 贴图的格子凑成画面格子的整数倍
    const float unit = std::max(1.0f, std::round(p.unit * k)), fit = unit / std::max(1e-3f, p.unit);
    p.half_w = p.stretch_x ? std::round(p.half_w * k) : p.half_w * fit, p.half_h = p.stretch_y ? std::round(p.half_h * k) : p.half_h * fit;
    p.unit = unit;
  }
  for (SceneParticles& g : c.particles) {
    for (SceneParticle& p : g.all) p.x *= k, p.y *= k, p.half_w = std::max(0.5f, p.half_w * k), p.half_h = std::max(0.5f, p.half_h * k);
  }
  if (coarse_ == nullptr) coarse_ = std::make_unique<SceneRenderer>(), coarse_->hard_ = true;
  if (!coarse_->Render(c, out)) return false;
  return rebaked_ = coarse_->rebaked_, true;
}

// 先在按格子缩小的画布上画，再放大
bool SceneRenderer::RenderCoarse(const Scene& s, std::vector<uint8_t>& out) {
  const int cell = s.pixelate.cell;
  int w = 0, h = 0;
  if (!RenderSmall(s, cell, w, h, coarse_out_)) return false;
  const float levels = static_cast<float>(std::max(2, s.pixelate.levels));
  for (size_t i = 0; i < coarse_out_.size(); i += 4) {
    uint8_t* o = &coarse_out_[i];
    if (o[3] == 0) continue;
    // 只给明暗分级，色相不变；透明度也分级，投影就成了几圈
    const float a = static_cast<float>(o[3]), most = static_cast<float>(std::max({o[0], o[1], o[2]})) * 255.0f / a;
    const uint8_t alpha = Quantized(a, levels);
    const float to = most > 0.0f ? static_cast<float>(Quantized(std::min(255.0f, most), levels * 2.0f)) / most * static_cast<float>(alpha) / a : 0.0f;
    for (int j = 0; j < 3; ++j) o[j] = static_cast<uint8_t>(std::min(static_cast<float>(alpha), static_cast<float>(o[j]) * to + 0.5f));
    o[3] = alpha;
  }
  out.resize(static_cast<size_t>(s.width) * static_cast<size_t>(s.height) * 4);
  for (int y = 0; y < s.height; ++y) {
    uint8_t* row = &out[static_cast<size_t>(y) * static_cast<size_t>(s.width) * 4];
    if (y % cell != 0) {
      std::copy_n(row - static_cast<size_t>(s.width) * 4, static_cast<size_t>(s.width) * 4, row);
      continue;
    }
    const uint8_t* from = &coarse_out_[static_cast<size_t>(y / cell) * static_cast<size_t>(w) * 4];
    for (int x = 0; x < s.width; ++x) std::copy_n(from + static_cast<size_t>(x / cell) * 4, 4, row + static_cast<size_t>(x) * 4);
  }
  if (s.pixel != nullptr) pixel_.Draw(*s.pixel, s.width, s.height, out);
  else if (s.text_slide.active && !ink_.dry.empty()) CompositeSlideText(s.text_slide, ink_, s.width, s.height, out);
  return true;
}

}  // namespace suzu::render
