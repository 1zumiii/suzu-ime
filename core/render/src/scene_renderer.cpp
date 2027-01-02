#include "suzu/render/scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "scene_crew.h"
#include "scene_environment.h"
#include "scene_glow.h"
#include "scene_linear.h"
#include "scene_refract.h"
#include "scene_surface.h"
#include "scene_texture.h"

namespace suzu::render {

LinearColor ToLinear(Rgba c) noexcept {
  auto f = [](uint8_t v) {
    const float s = static_cast<float>(v) / 255.0f;
    return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
  };
  return LinearColor{f(c.r), f(c.g), f(c.b)};
}

float SceneElementMargin(const SceneElement& e, const std::vector<SceneLight>& lights) noexcept {
  if (e.shadow.on) return std::ceil(std::max(0.0f, std::max(std::fabs(e.shadow.dx), std::fabs(e.shadow.dy)) + e.shadow.blur + e.shadow.spread + 1.0f));
  float m = lights.empty() ? e.elevation * kSkySlope + 2.0f * std::max(0.5f, e.elevation * kSkySoftness) : 0.0f;
  for (const SceneLight& l : lights) {
    m = std::max(m, e.elevation * kMaxSlope + 2.0f * std::max(0.5f, e.elevation * ShadowSoftness(l)));
  }
  return e.elevation > 0.0f ? std::ceil(m) : 0.0f;
}

RectF SceneRingBounds(const SceneRing& r, bool turning) noexcept {
  constexpr float kTurn = 6.2831853f;
  const float c = std::cos(r.tilt), s = std::sin(r.tilt);
  const float pad = std::max(r.width, r.radial) * 0.5f + r.glow + 1.0f;
  const float half_w = std::sqrt(r.rx * c * r.rx * c + r.ry * s * r.ry * s), half_h = std::sqrt(r.rx * s * r.rx * s + r.ry * c * r.ry * c);
  RectF box{-half_w, -half_h, half_w, half_h};
  if (!turning && r.radial <= 0.0f && r.count > 0 && r.arc * static_cast<float>(r.count) < kTurn) {
    // 每段弧的两端，加上落在弧上的上下左右四个顶点
    const float across = std::atan2(-r.ry * s, r.rx * c), down = std::atan2(r.ry * c, r.rx * s);
    const float tips[4] = {across, across + kTurn * 0.5f, down, down + kTurn * 0.5f};
    bool first = true;
    auto add = [&](float a) {
      const float lx = r.rx * std::cos(a), ly = r.ry * std::sin(a), x = lx * c - ly * s, y = lx * s + ly * c;
      box = first ? RectF{x, y, x, y} : RectF{std::min(box.left, x), std::min(box.top, y), std::max(box.right, x), std::max(box.bottom, y)};
      first = false;
    };
    for (int i = 0; i < r.count; ++i) {
      const float head = r.start + kTurn * static_cast<float>(i) / static_cast<float>(r.count);
      const float from = r.trail > 0.0f ? head - r.arc : head;
      add(from);
      add(from + r.arc);
      for (float tip : tips) {
        const float ahead = std::fmod(tip - from, kTurn);
        if ((ahead < 0.0f ? ahead + kTurn : ahead) < r.arc) add(tip);
      }
    }
  }
  return RectF{box.left - pad, box.top - pad, box.right + pad, box.bottom + pad};
}

void SceneRenderer::Surface::Reset(size_t count, bool reflects) {
  for (std::vector<float>* v : {&r, &g, &b, &nx, &ny, &rough, &alpha, &flat}) v->assign(count, 0.0f);
  nz.resize(count);
  inv_alpha.resize(count);
  top.assign(count, -1);
  metal.assign(reflects ? count : 0, 0.0f);
  mirror.assign(reflects ? count : 0, 0.0f);
}

void SceneRenderer::Surface::Clear(size_t from, size_t to) {
  EachChannel([&](std::vector<float>& v) { std::fill(v.begin() + from, v.begin() + to, 0.0f); });
  std::fill(top.begin() + from, top.begin() + to, -1);
}

SceneRenderer::Emitter& SceneRenderer::AddEmitter(float height, int x0, int y0, int x1, int y1) {
  Emitter e;
  e.height = height;
  e.x0 = x0, e.y0 = y0, e.x1 = x1, e.y1 = y1;
  e.light.resize(static_cast<size_t>(x1 - x0) * (y1 - y0));
  emitters_.push_back(std::move(e));
  return emitters_.back();
}

void SceneRenderer::Cover(int x, int y, float k, const LinearColor& base, float nx, float ny,
                          const Finish& finish, int top, bool on_top) noexcept {
  Surface& s = surface_;
  const size_t p = SurfaceAt(x, y);
  const float keep = 1.0f - k;
  s.r[p] = s.r[p] * keep + base.r * k;
  s.g[p] = s.g[p] * keep + base.g * k;
  s.b[p] = s.b[p] * keep + base.b * k;
  s.nx[p] = s.nx[p] * keep + nx * k;
  s.ny[p] = s.ny[p] * keep + ny * k;
  s.rough[p] = s.rough[p] * keep + finish.rough * k;
  s.alpha[p] = s.alpha[p] * keep + k;
  s.flat[p] = s.flat[p] * keep + (finish.lit ? 0.0f : k);
  if (!s.metal.empty()) {
    s.metal[p] = s.metal[p] * keep + finish.metal * k;
    s.mirror[p] = s.mirror[p] * keep + finish.mirror * k;
  }
  if (on_top) s.top[p] = top;
  for (Emitter& e : emitters_) {
    if (!e.Contains(x, y)) continue;
    LinearColor& c = e.At(x, y);
    c = LinearColor{c.r * keep, c.g * keep, c.b * keep};
  }
}

void SceneRenderer::RasterElement(const Scene& s, int index, Box area) {
  const SceneElement& e = s.elements[static_cast<size_t>(index)];
  const SurfaceMaterial& m = e.material;
  if (e.rect.Empty() || m.opacity <= 0.0f) return;
  const float half_short = std::min(e.rect.Width(), e.rect.Height()) * 0.5f;
  // 一圈的边框，倒角最多到最细那条边的一半
  float narrow = half_short;
  if (!e.hole.Empty()) {
    for (float w : {e.hole.left - e.rect.left, e.hole.top - e.rect.top, e.rect.right - e.hole.right, e.rect.bottom - e.hole.bottom}) narrow = w > 0.0f ? std::min(narrow, w * 0.5f) : narrow;
  }
  const float bevel = std::clamp(m.thickness, 1.0f, std::max(1.0f, narrow));
  const bool glows = Luma(m.emission) > 0.0f || (m.gradient && Luma(m.emission_end) > 0.0f);
  const Ramp ramp(e.rect, m.gradient_angle);
  const bool reflects = !surface_.metal.empty();
  const Finish finish{m.roughness, m.metal, MirrorOf(m), m.lit};
  const Crown crown(e, reflects);

  const int x0 = std::max(area.x0, static_cast<int>(std::floor(e.rect.left - 1.0f)));
  const int y0 = std::max(area.y0, static_cast<int>(std::floor(e.rect.top - 1.0f)));
  const int x1 = std::min(area.x1, static_cast<int>(std::ceil(e.rect.right + 1.0f)));
  const int y1 = std::min(area.y1, static_cast<int>(std::ceil(e.rect.bottom + 1.0f)));
  if (x1 <= x0 || y1 <= y0) return;
  Emitter* light = glows ? &AddEmitter(std::max(2.0f, m.thickness), x0, y0, x1, y1) : nullptr;

  // 避开圆角的中段，到边缘的距离与倒角只由所在行决定：整行算一次，直接铺满
  const float inset = std::max({bevel, std::clamp(e.corner, 0.0f, half_short), e.clip_corner}) + 1.0f;
  const bool flat = e.hole.Empty() && !crown.sideways && light == nullptr && emitters_.empty() && m.opacity >= 1.0f;
  const int fx0 = std::clamp(static_cast<int>(std::ceil(e.rect.left + inset)), x0, x1);
  const int fx1 = std::clamp(static_cast<int>(std::floor(e.rect.right - inset)), fx0, x1);
  const float normal_grain = m.grain * 0.05f, base_grain = m.grain * 0.06f;
  std::vector<float> mix(m.gradient && flat ? static_cast<size_t>(x1 - x0) : 0);
  LinearColor from = m.base, to_end = m.base_end;  // 这一行的底色
  std::array<LinearColor, 4> row_stops = m.stop_base;
  const bool many = m.gradient && m.stops > 1;
  auto fill_flat = [&](int y, float row_ny, const float* n0, const float* n1) {
    const size_t row = SurfaceRow(y);
    std::fill(surface_.rough.data() + (row + fx0), surface_.rough.data() + (row + fx1), m.roughness);
    std::fill(surface_.alpha.data() + (row + fx0), surface_.alpha.data() + (row + fx1), 1.0f);
    std::fill(surface_.top.data() + (row + fx0), surface_.top.data() + (row + fx1), index);
    std::fill(surface_.flat.data() + (row + fx0), surface_.flat.data() + (row + fx1), m.lit ? 0.0f : 1.0f);
    if (reflects) {
      std::fill(surface_.metal.data() + (row + fx0), surface_.metal.data() + (row + fx1), finish.metal);
      std::fill(surface_.mirror.data() + (row + fx0), surface_.mirror.data() + (row + fx1), finish.mirror);
    }
    for (int x = fx0; x < fx1;) {
      // 按噪声表的周期分段，段内连续，编译器可以向量化
      const int c0 = x & (kNoiseSide - 1), c1 = (x + 13) & (kNoiseSide - 1);
      const int n = std::min(fx1 - x, kNoiseSide - std::max(c0, c1));
      const float *a = n0 + c0, *b = n1 + c1;
      float *r = &surface_.r[row + x], *g = &surface_.g[row + x], *bl = &surface_.b[row + x];
      float *nx = &surface_.nx[row + x], *ny = &surface_.ny[row + x];
      if (many) {
        for (int i = 0; i < n; ++i) {
          const LinearColor c = StopColor(row_stops, m.stop_at, m.stops, ramp.At(x + i + 0.5f, y + 0.5f));
          const float k = 1.0f + a[i] * base_grain;
          r[i] = c.r * k, g[i] = c.g * k, bl[i] = c.b * k;
        }
      } else if (m.gradient) {
        for (int i = 0; i < n; ++i) mix[static_cast<size_t>(i)] = ramp.At(x + i + 0.5f, y + 0.5f);
        auto blend = [&](float* to, float start, float end) {
          for (int i = 0; i < n; ++i) to[i] = (start + (end - start) * mix[static_cast<size_t>(i)]) * (1.0f + a[i] * base_grain);
        };
        blend(r, from.r, to_end.r);
        blend(g, from.g, to_end.g);
        blend(bl, from.b, to_end.b);
      } else {
        for (int i = 0; i < n; ++i) r[i] = from.r * (1.0f + a[i] * base_grain);
        for (int i = 0; i < n; ++i) g[i] = from.g * (1.0f + a[i] * base_grain);
        for (int i = 0; i < n; ++i) bl[i] = from.b * (1.0f + a[i] * base_grain);
      }
      for (int i = 0; i < n; ++i) nx[i] = a[i] * normal_grain;
      for (int i = 0; i < n; ++i) ny[i] = row_ny + b[i] * normal_grain;
      x += n;
    }
  };
  for (int y = y0; y < y1; ++y) {
    const float *n0 = NoiseRow(y), *n1 = NoiseRow(y + 71);
    const float to_top = y + 0.5f - e.rect.top, to_bottom = e.rect.bottom - (y + 0.5f);
    const float depth = std::min(to_top, to_bottom);
    if (m.metal > 0.0f && !reflects) {
      const float t = to_top / e.rect.Height(), streak = m.reflect > 0.0f ? 0.4f * n1[7] : n1[7];
      from = Metal(m.base, m.metal, t, streak);
      to_end = Metal(m.base_end, m.metal, t, streak);
      if (m.reflect > 0.0f) from = Polish(from, m.metal, t), to_end = Polish(to_end, m.metal, t);
      for (size_t i = 0; many && i < static_cast<size_t>(m.stops); ++i) {
        row_stops[i] = Metal(m.stop_base[i], m.metal, t, streak);
        if (m.reflect > 0.0f) row_stops[i] = Polish(row_stops[i], m.metal, t);
      }
    }
    const bool flat_row = flat && fx1 > fx0 && depth >= 0.5f;
    if (flat_row) {
      const float t = Sat(1.0f - depth / bevel);
      fill_flat(y, (to_top < to_bottom ? -0.75f : 0.75f) * t * t + crown.Row(y + 0.5f, n1[7]), n0, n1);
    }
    for (int x = x0; x < x1; ++x) {
      if (flat_row && x == fx0) x = fx1;
      if (x >= x1) break;
      const float px = x + 0.5f, py = y + 0.5f;
      const float d = ShapeDistance(e, px, py);
      const float shape = Sat(0.5f - d), k = shape * m.opacity;
      if (k <= 0.0f) continue;
      float nx = 0.0f, ny = 0.0f;
      if (d > -bevel) {
        const float t = Sat(1.0f + d / bevel);
        const float tilt = 0.75f * t * t;
        nx = (ShapeDistance(e, px + 0.5f, py) - ShapeDistance(e, px - 0.5f, py)) * tilt;
        ny = (ShapeDistance(e, px, py + 0.5f) - ShapeDistance(e, px, py - 0.5f)) * tilt;
      }
      if (crown.any) nx += crown.Column(px), ny += crown.Row(py, n1[7]);
      const float at = m.gradient ? ramp.At(px, py) : 0.0f;
      LinearColor base = many ? StopColor(row_stops, m.stop_at, m.stops, at) : m.gradient ? Mix(from, to_end, at) : from;
      if (m.grain > 0.0f) {
        const float n = n0[x & (kNoiseSide - 1)];
        nx += n * normal_grain;
        ny += n1[(x + 13) & (kNoiseSide - 1)] * normal_grain;
        const float g = 1.0f + n * base_grain;
        base = LinearColor{base.r * g, base.g * g, base.b * g};
      }
      // 谁在最上面只看形状盖住多少，与材质透明多少无关：半透明的底板也不该被自己的投影压暗
      Cover(x, y, k, base, nx, ny, finish, index, shape > 0.5f);
      // 中心的发光路径更长，略亮于边缘
      if (light != nullptr) {
        AddScaled(light->At(x, y), many ? StopColor(m.stop_glow, m.stop_at, m.stops, at) : m.gradient ? Mix(m.emission, m.emission_end, at) : m.emission,
                  k * (0.7f + 0.3f * Sat(-d / half_short)));
      }
    }
  }

  if (m.dot_spacing < 2.0f || m.dot_strength <= 0.0f || m.texture_front) return;
  const LinearColor tint = ToLinear(m.dot_color);
  auto mark = [&](size_t p, float k) {
    if (!m.dot_tint) {
      surface_.r[p] += k, surface_.g[p] += k, surface_.b[p] += k;
      return;
    }
    surface_.r[p] += (tint.r - surface_.r[p]) * k, surface_.g[p] += (tint.g - surface_.g[p]) * k, surface_.b[p] += (tint.b - surface_.b[p]) * k;
  };
  if (m.texture != SurfaceTexture::kDots) {
    const float mid_x = (e.rect.left + e.rect.right) * 0.5f, mid_y = (e.rect.top + e.rect.bottom) * 0.5f;
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        const size_t p = SurfaceAt(x, y);
        if (surface_.top[p] != index) continue;
        const float d = MeshDistance(m.texture, x + 0.5f - mid_x, y + 0.5f - mid_y, m.dot_spacing);
        // 不足一个像素宽的线按宽度变淡
        const float add = Sat(m.dot_radius + 0.5f - d) * std::min(1.0f, m.dot_radius * 2.0f) * m.dot_strength * surface_.alpha[p];
        mark(p, add);
      }
    }
    return;
  }
  const float r = m.dot_radius + 0.5f;
  for (float cy = e.rect.top + m.dot_spacing * 0.5f; cy < e.rect.bottom; cy += m.dot_spacing) {
    for (float cx = e.rect.left + m.dot_spacing * 0.5f; cx < e.rect.right; cx += m.dot_spacing) {
      for (int y = std::max(y0, static_cast<int>(cy - r)); y < std::min(y1, static_cast<int>(cy + r) + 1); ++y) {
        for (int x = std::max(x0, static_cast<int>(cx - r)); x < std::min(x1, static_cast<int>(cx + r) + 1); ++x) {
          const size_t p = SurfaceAt(x, y);
          if (surface_.top[p] != index) continue;
          const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
          const float add = Sat(r - std::sqrt(dx * dx + dy * dy)) * m.dot_strength * surface_.alpha[p];
          mark(p, add);
        }
      }
    }
  }
}

void SceneRenderer::RasterModel(const Scene& s, int index) {
  const SceneModel& model = s.models[static_cast<size_t>(index)];
  model_cover_[static_cast<size_t>(index)] = ModelCover{};
  if (model.mesh == nullptr) return;
  const Mesh& mesh = *model.mesh;
  const int samples = samples_;
  MeshTile local;
  const std::vector<char> clear = ClearParts(model);  // 透光的部分这里只记下来，打完光再画
  const std::shared_ptr<MeshTile> kept = clear.empty() ? nullptr : std::make_shared<MeshTile>();
  MeshTile& raster = kept != nullptr ? *kept : local;
  if (!RasterMesh(s, model, samples, raster, kept != nullptr ? mesh.tracer.get() : nullptr, crew_.get())) return;
  const auto [x0, y0, x1, y1] = raster.box;
  const std::vector<MeshTile::Sample>& tile = raster.at;
  const int tw = (x1 - x0) * samples;

  const bool glows = Glows(model);
  if (glows && kept != nullptr) AddEmitter(std::max(2.0f, model.radius), x0, y0, x1, y1).seen = false;
  Emitter* light = glows ? &AddEmitter(std::max(2.0f, model.radius), x0, y0, x1, y1) : nullptr;
  Emitter* unseen = glows && kept != nullptr ? light - 1 : nullptr;
  const int top = model.z < 0.0f ? -1 : static_cast<int>(s.elements.size());
  ModelCover& covered = model_cover_[static_cast<size_t>(index)];
  covered = ModelCover{Box{x0, y0, x1, y1}, {}, kept};
  if (kept != nullptr) kept->clear.assign(static_cast<size_t>(x1 - x0) * (y1 - y0), 0.0f);
  if (std::count(clear.begin(), clear.end(), char{1}) < static_cast<std::ptrdiff_t>(mesh.parts.size())) covered.k.assign(static_cast<size_t>(x1 - x0) * (y1 - y0), 0.0f);
  Rows(crew_.get(), y0, y1, [&, x0 = x0, y0 = y0, x1 = x1](int first, int last) {
    for (int y = first; y < last; ++y) {
      for (int x = x0; x < x1; ++x) {
        const size_t at = static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0);
        if (raster.hit[at] == 0) continue;
        LinearColor base{}, glow{}, inner{};
        float nx = 0.0f, ny = 0.0f, rough = 0.0f, metal = 0.0f, k = 0.0f, through = 0.0f;
        int hits = 0;
        for (int sy = 0; sy < samples; ++sy) {
          for (int sx = 0; sx < samples; ++sx) {
            const MeshTile::Sample& t = tile[static_cast<size_t>((y - y0) * samples + sy) * tw +
                                   (x - x0) * samples + sx];
            if (t.part < 0) continue;
            const SurfaceMaterial& m = mesh.parts[static_cast<size_t>(t.part)].material;
            const float lit = m.opacity * model.bright;
            if (!clear.empty() && clear[static_cast<size_t>(t.part)]) {
              through += m.opacity;
              AddScaled(inner, m.emission, lit), AddScaled(inner, model.glow, m.opacity);
              continue;
            }
            AddScaled(base, model.gem > 0.0f ? Facet(m.base, model.gem, t.nx, t.ny) : m.base, lit);
            AddScaled(glow, m.emission, lit);
            AddScaled(glow, model.glow, m.opacity);
            nx += t.nx * m.opacity;
            ny += t.ny * m.opacity;
            rough += m.roughness * m.opacity;
            metal += m.metal * m.opacity;
            k += m.opacity;
            ++hits;
          }
        }
        if (through > 0.0f) {
          kept->clear[at] = through * model.opacity / static_cast<float>(samples * samples);
          if (unseen != nullptr) AddScaled(unseen->At(x, y), inner, model.opacity / static_cast<float>(samples * samples));
        }
        if (k <= 0.0f) continue;
        const float inv = 1.0f / k;
        const float cover = k * model.opacity / static_cast<float>(samples * samples);
        covered.k[at] = cover;
        Cover(x, y, cover, LinearColor{base.r * inv * model.tint.r, base.g * inv * model.tint.g, base.b * inv * model.tint.b}, nx * inv, ny * inv,
              Finish{rough * inv, metal * inv, kGlaze + kGemMirror * model.gem, model.lit}, top, hits * 2 > samples * samples);
        if (light != nullptr) AddScaled(light->At(x, y), glow, model.opacity / static_cast<float>(samples * samples));
      }
    }
  });
}

SceneRenderer::Order SceneRenderer::Sort(const Scene& s) {
  Order o;
  const size_t n = s.models.size();
  for (size_t i = 0; i < n; ++i) {
    o.models.push_back(static_cast<int>(i));
    o.behind.push_back(s.models[i].z < 0.0f);
  }
  std::stable_sort(o.models.begin(), o.models.end(), [&](int a, int b) { return s.models[static_cast<size_t>(a)].z < s.models[static_cast<size_t>(b)].z; });
  for (const SceneModel& m : s.models) {
    // 前面还有会发光的模型时，得按顺序一起画
    o.separate.push_back(m.z >= 0.0f && !Glows(m) &&
                         std::none_of(s.models.begin(), s.models.end(), [&](const SceneModel& x) { return x.z > m.z && Glows(x); }));
  }
  return o;
}

// 一块范围收到画布里，左右对齐到 4 的倍数
SceneRenderer::Box SceneRenderer::Fit(const RectF& r, const Scene& s) noexcept {
  return Box{std::clamp(static_cast<int>(std::floor(r.left)), 0, s.width) / 4 * 4, std::clamp(static_cast<int>(std::floor(r.top)), 0, s.height),
             (std::clamp(static_cast<int>(std::ceil(r.right)), 0, s.width) + 3) / 4 * 4, std::clamp(static_cast<int>(std::ceil(r.bottom)), 0, s.height)};
}

// 所有形状和模型碰得到的范围。模型四周多留一些，轻微浮动时不必重来
SceneRenderer::Box SceneRenderer::SolidBox(const Scene& s) const {
  Box all;
  for (const SceneElement& e : s.elements) {
    if (!e.rect.Empty()) all.Add(Fit(RectF{e.rect.left - 1.0f, e.rect.top - 1.0f, e.rect.right + 1.0f, e.rect.bottom + 1.0f}, s));
  }
  for (const SceneModel& m : s.models) all.Add(ModelBox(s, m, kModelRoom, 2.0f));
  return all;
}

void SceneRenderer::Bake(const Scene& s) {
  solid_ = SolidBox(s);
  stride_ = solid_.x1 - solid_.x0;
  surface_.Reset(static_cast<size_t>(stride_) * static_cast<size_t>(solid_.y1 - solid_.y0), s.environment.intensity > 0.0f);
  Lay(s, solid_);
}

// 把形状和模型铺到 area 里，再算好与灯光无关的部分。area 里原来要是空的
void SceneRenderer::Lay(const Scene& s, const Box& area) {
  const Box clip{area.x0, area.y0, std::min(area.x1, s.width), area.y1};
  emitters_.clear();
  model_cover_.assign(s.models.size(), ModelCover{});
  for (int i : order_.models) {
    if (order_.behind[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  for (size_t i = 0; i < s.elements.size(); ++i) RasterElement(s, static_cast<int>(i), clip);
  for (int i : order_.models) {
    if (!order_.behind[static_cast<size_t>(i)] && !order_.separate[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  Spread(s);
  Occlude(s, area);
  SaveBehindModels(s);
  for (int i : order_.models) {
    if (order_.separate[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  Resolve(s, area);
}

// 只有几个形状挪了位置，又没有模型和自发光牵连别处：重算它们原来和现在碰得到的一块。
// 选中框滑动时每帧都走这里。画不了时返回 false
bool SceneRenderer::RebakePart(const Scene& s) {
  if (!s.models.empty() || !emitters_.empty() || !solid_.Holds(SolidBox(s))) return false;
  RectF dirty{};
  Box shaded;  // 投影原来和现在落到的地方
  for (size_t i = 0; i < s.elements.size(); ++i) {
    const SceneElement &a = s.elements[i], &b = baked_.elements[i];
    if (Same(a, b) && a.elevation == b.elevation) continue;
    const auto glows = [](const SurfaceMaterial& m) { return Luma(m.emission) > 0.0f || Luma(m.emission_end) > 0.0f; };
    if (glows(a.material) || glows(b.material)) return false;
    for (const SceneElement* e : {&a, &b}) {
      const float m = 2.0f + (s.contact > 0.0f ? ContactReach(*e) : 0.0f);
      if (e->elevation > 0.0f && !e->shadow.on) {
        for (size_t j = 0; j < std::max<size_t>(1, s.lights.size()); ++j) shaded.Add(Fit(MakeShadow(*e, s.lights.empty() ? nullptr : &s.lights[j]).bounds, s));
      }
      const RectF r{e->rect.left - m, e->rect.top - m, e->rect.right + m, e->rect.bottom + m};
      dirty = dirty.Empty() ? r : RectF{std::min(dirty.left, r.left), std::min(dirty.top, r.top), std::max(dirty.right, r.right), std::max(dirty.bottom, r.bottom)};
    }
  }
  const Box touched = Fit(dirty, s);
  const Box area{std::max(touched.x0, solid_.x0), std::max(touched.y0, solid_.y0), std::min(touched.x1, solid_.x1), std::min(touched.y1, solid_.y1)};
  for (int y = area.y0; y < area.y1; ++y) surface_.Clear(SurfaceAt(area.x0, y), SurfaceAt(area.x1, y));
  for (size_t i = 0; i < s.elements.size(); ++i) RasterElement(s, static_cast<int>(i), Box{area.x0, area.y0, std::min(area.x1, s.width), area.y1});
  Occlude(s, area);
  Resolve(s, area);
  changed_ = area;
  changed_.Add(shaded);
  return true;
}

// 自发光照到多远，像素
int SpreadReach(float sigma, float height) noexcept {
  int reach = 2;  // 双线性放大多取一格
  for (int r : BoxBlurRadii(sigma * height / kLow)) reach += r;
  return reach * kLow;
}

// 形状没动，只有模型换了姿态，而它们会发光，照到的地方也得跟着变：重算模型和光照得到的一块
bool SceneRenderer::RebakeModels(const Scene& s) {
  const auto shines = [](const SurfaceMaterial& m) { return Luma(m.emission) > 0.0f || Luma(m.emission_end) > 0.0f; };
  if (std::any_of(s.elements.begin(), s.elements.end(), [&](const SceneElement& e) { return shines(e.material); })) return false;
  Box area;
  for (const Scene* from : {&s, static_cast<const Scene*>(&baked_)}) {
    for (const SceneModel& m : from->models) {
      const Box room = ModelBox(s, m, kModelRoom, 2.0f), own = ModelBox(s, m);
      if (!solid_.Holds(own)) return false;
      area.Add(room);
      if (!Glows(m) || own.Empty()) continue;
      const float height = std::max(2.0f, m.radius), reach = static_cast<float>(std::max(SpreadReach(kLambertSigma[0], height), s.glare > 0.0f ? SpreadReach(kGlareSigma, height) : 0));
      area.Add(Fit(RectF{own.x0 - reach, own.y0 - reach, own.x1 + reach, own.y1 + reach}, s));
    }
  }
  area = area.Meet(solid_);
  if (area.Empty()) return false;
  for (int y = area.y0; y < area.y1; ++y) surface_.Clear(SurfaceAt(area.x0, y), SurfaceAt(area.x1, y));
  Lay(s, area);
  changed_ = area;
  return true;
}

// 记下可单独重画的模型盖住之前的表面。四周多留一些，模型轻微浮动时不必重来
void SceneRenderer::SaveBehindModels(const Scene& s) {
  under_ = Box{};
  for (size_t i = 0; i < s.models.size(); ++i) {
    if (order_.separate[i]) under_.Add(ModelBox(s, s.models[i], kModelRoom, 2.0f));
  }
  under_ = under_.Meet(solid_);  // 模型挪到边上时，留的这圈会超出已有的表面
  if (under_.Empty()) return;
  under_surface_.clear();
  under_top_.clear();
  under_light_.clear();
  for (int y = under_.y0; y < under_.y1; ++y) {
    const size_t row = SurfaceRow(y);
    surface_.EachChannel([&](std::vector<float>& v) {
      under_surface_.insert(under_surface_.end(), v.begin() + static_cast<std::ptrdiff_t>(row + under_.x0), v.begin() + static_cast<std::ptrdiff_t>(row + under_.x1));
    });
    under_top_.insert(under_top_.end(), surface_.top.begin() + static_cast<std::ptrdiff_t>(row + under_.x0), surface_.top.begin() + static_cast<std::ptrdiff_t>(row + under_.x1));
    for (const Emitter& e : emitters_) {
      for (int x = under_.x0; x < under_.x1; ++x) {
        if (e.Contains(x, y)) under_light_.push_back(e.At(x, y));
      }
    }
  }
}

// 只有可单独重画的模型换了姿态：还原它们下面的表面，重画，再只换算这一块。画不了时返回 false
bool SceneRenderer::RepaintModels(const Scene& s) {
  for (size_t i = 0; i < s.models.size(); ++i) {
    const SceneModel &a = s.models[i], &b = baked_.models[i];
    if (Same(a, b)) continue;
    if (!order_.separate[i] || a.mesh != b.mesh || a.radius != b.radius || !under_.Holds(ModelBox(s, a))) return false;
  }
  size_t at = 0, at_top = 0, at_light = 0;
  const size_t n = static_cast<size_t>(under_.x1 - under_.x0);
  for (int y = under_.y0; y < under_.y1; ++y) {
    const size_t row = SurfaceAt(under_.x0, y);
    surface_.EachChannel([&](std::vector<float>& v) {
      std::copy_n(under_surface_.begin() + at, n, v.begin() + row);
      at += n;
    });
    std::copy_n(under_top_.begin() + at_top, n, surface_.top.begin() + row);
    at_top += n;
    for (Emitter& e : emitters_) {
      for (int x = under_.x0; x < under_.x1; ++x) {
        if (e.Contains(x, y)) e.At(x, y) = under_light_[at_light++];
      }
    }
  }
  for (int i : order_.models) {
    if (order_.separate[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  Resolve(s, under_);
  changed_ = under_;
  return true;
}

// 把自发光扩散到周围
void SceneRenderer::Spread(const Scene& s) {
  const int lw = (s.width + kLow - 1) / kLow, lh = (s.height + kLow - 1) / kLow;
  std::vector<LinearColor> &irradiance = irradiance_, &glare = glare_;
  irradiance.clear();
  glare.clear();
  int reach_x0 = s.width, reach_x1 = 0, reach_y0 = s.height, reach_y1 = 0;  // 自发光能照到的范围
  if (!emitters_.empty()) {
    irradiance.assign(static_cast<size_t>(lw) * lh, LinearColor{});
    glare = irradiance;
  }
  std::vector<char> done(emitters_.size(), 0);
  for (size_t first = 0; first < emitters_.size(); ++first) {
    if (done[first]) continue;
    // 高度相同的发光体扩散核相同，合在一起模糊一次
    const float height = emitters_[first].height;
    RectF box{static_cast<float>(s.width), static_cast<float>(s.height), 0.0f, 0.0f};
    std::vector<LinearColor> low(static_cast<size_t>(lw) * lh);
    for (size_t i = first; i < emitters_.size(); ++i) {
      const Emitter& e = emitters_[i];
      if (done[i] || std::fabs(e.height - height) >= 0.5f) continue;
      done[i] = 1;
      for (int y = e.y0; y < e.y1; ++y) {
        const LinearColor* from = &e.At(e.x0, y);
        LinearColor* to = &low[static_cast<size_t>(y / kLow) * lw];
        for (int x = e.x0; x < e.x1; ++x) AddScaled(to[x / kLow], from[x - e.x0], 1.0f / (kLow * kLow));
      }
      box = RectF{std::min(box.left, static_cast<float>(e.x0)), std::min(box.top, static_cast<float>(e.y0)),
                  std::max(box.right, static_cast<float>(e.x1)), std::max(box.bottom, static_cast<float>(e.y1))};
    }
    auto spread = [&](float sigma, float weight, std::vector<LinearColor>& into) {
      const auto b = Blurred(low, lw, lh, sigma * height / kLow);
      for (size_t i = 0; i < b.size(); ++i) AddScaled(into[i], b[i], weight);
      const int reach = SpreadReach(sigma, height);
      reach_x0 = std::min(reach_x0, std::max(0, static_cast<int>(box.left) - reach));
      reach_y0 = std::min(reach_y0, std::max(0, static_cast<int>(box.top) - reach));
      reach_x1 = std::max(reach_x1, std::min(s.width, static_cast<int>(box.right) + reach));
      reach_y1 = std::max(reach_y1, std::min(s.height, static_cast<int>(box.bottom) + reach));
    };
    for (float k : kLambertSigma) spread(k, 0.25f, irradiance);
    if (s.glare > 0.0f) spread(kGlareSigma, s.glare, glare);
  }
  reach_ = Box{reach_x0, reach_y0, reach_x1, reach_y1};
}

// 算好一块范围内与灯光无关的部分。area 的左右边界是 4 的倍数
void SceneRenderer::Resolve(const Scene& s, Box area) {
  const int lw = (s.width + kLow - 1) / kLow, lh = (s.height + kLow - 1) / kLow;
  const size_t count = surface_.r.size();
  steady_r_.resize(count);
  steady_g_.resize(count);
  steady_b_.resize(count);
  Surface& f = surface_;
  const F4 amb_r = s.ambient.r, amb_g = s.ambient.g, amb_b = s.ambient.b;
  Rows(crew_.get(), area.y0, area.y1, [&](int first, int last) {
    for (int y = first; y < last; ++y) {
      const size_t row = SurfaceRow(y);
      for (size_t p = row + area.x0; p < row + area.x1; p += 4) {
        const F4 flat = F4::Load(&f.flat[p]);
        F4 r = F4::Load(&f.r[p]), g = F4::Load(&f.g[p]), b = F4::Load(&f.b[p]);
        if (AnyGt(flat, 0.0f)) {
          // 不受光的部分直接就是底色，余下的才交给后面的光照；法线归零，高光和反光也就没有了
          const F4 a = F4::Load(&f.alpha[p]), own = Min(flat * SelectGt(a, 0.0f, F4(1.0f) / Max(a, 1e-6f), 0.0f), 1.0f), rest = F4(1.0f) - own;
          const F4 r1 = r * rest, g1 = g * rest, b1 = b * rest;
          (r1 * amb_r + r * own).Store(&steady_r_[p]);
          (g1 * amb_g + g * own).Store(&steady_g_[p]);
          (b1 * amb_b + b * own).Store(&steady_b_[p]);
          r1.Store(&f.r[p]), g1.Store(&f.g[p]), b1.Store(&f.b[p]);
          (F4::Load(&f.nx[p]) * rest).Store(&f.nx[p]);
          (F4::Load(&f.ny[p]) * rest).Store(&f.ny[p]);
          continue;
        }
        (r * amb_r).Store(&steady_r_[p]);
        (g * amb_g).Store(&steady_g_[p]);
        (b * amb_b).Store(&steady_b_[p]);
      }
    }
  });

  const int reach_x0 = std::max(reach_.x0, area.x0), reach_x1 = std::min(reach_.x1, area.x1);
  const int reach_y0 = std::max(reach_.y0, area.y0), reach_y1 = std::min(reach_.y1, area.y1);
  if (reach_x1 > reach_x0) {
    Rows(crew_.get(), reach_y0, reach_y1, [&](int first, int last) {
      LowRow irr_row(irradiance_, lw, lh), glare_row(glare_, lw, lh);
      for (int y = first; y < last; ++y) {
        irr_row.Seek(y);
        if (s.glare > 0.0f) glare_row.Seek(y);
        for (int x = reach_x0; x < reach_x1; ++x) {
          const size_t p = SurfaceAt(x, y);
          if (f.alpha[p] <= 0.0f) continue;
          const LinearColor e = irr_row.At(x);
          LinearColor c{f.r[p] * e.r, f.g[p] * e.g, f.b[p] * e.b};
          // 倾斜的边缘掠射反光，越光滑越明显
          const float rim = std::sqrt(f.nx[p] * f.nx[p] + f.ny[p] * f.ny[p]) * (f.alpha[p] - f.rough[p]) * 0.3f;
          AddScaled(c, e, std::max(0.0f, rim));
          if (s.glare > 0.0f) AddScaled(c, glare_row.At(x), f.alpha[p]);
          for (const Emitter& em : emitters_) {
            if (em.seen && em.Contains(x, y)) AddScaled(c, em.At(x, y), 1.0f);
          }
          steady_r_[p] += c.r;
          steady_g_[p] += c.g;
          steady_b_[p] += c.b;
        }
      }
    });
  }

  // 表面数据换算成光照直接可用的形式，之后每帧不再重复
  Rows(crew_.get(), area.y0, area.y1, [&](int first, int last) {
    for (int y = first; y < last; ++y) {
      const size_t row = SurfaceRow(y);
      for (size_t p = row + area.x0; p < row + area.x1; p += 4) {
        const F4 a = F4::Load(&f.alpha[p]);
        const F4 inv = SelectGt(a, 0.0f, F4(1.0f) / Max(a, 1e-6f), 0.0f);
        const F4 nx = F4::Load(&f.nx[p]) * inv, ny = F4::Load(&f.ny[p]) * inv;
        const F4 rough = Max(F4::Load(&f.rough[p]) * inv, 0.08f);
        inv.Store(&f.inv_alpha[p]);
        nx.Store(&f.nx[p]);
        ny.Store(&f.ny[p]);
        (Sqrt(Max(F4(1.0f) - nx * nx - ny * ny, 0.05f)) * (F4(1.0f) - Min(F4::Load(&f.flat[p]) * inv, 1.0f))).Store(&f.nz[p]);
        (rough * rough * rough * rough).Store(&f.rough[p]);
      }
    }
  });
  Reflect(s, area);
}

void SceneRenderer::SetThreads(int n) {
  n = std::clamp(n, 1, 8);
  if (n == threads_) return;
  crew_ = nullptr;
  if (n > 1) crew_ = std::make_shared<Crew>(n - 1);
  threads_ = n;
}

// 定下这一帧画哪一块，返回是不是只画一部分
bool SceneRenderer::Frame(const Scene& s, const std::vector<uint8_t>& out) {
  const Box whole{0, 0, (s.width + 3) / 4 * 4, s.height}, asked = asked_;
  asked_ = Box{};
  view_ = near_view_ = whole;
  const size_t size = static_cast<size_t>(s.width) * static_cast<size_t>(s.height) * 4;
  // 上一帧要在、大小和格式都一样，余下的部分才留得住
  const bool ready = s.width == shown_w_ && s.height == shown_h_ && (Brightest(s) > 1.0f ? extended_.size() : out.size()) == size;
  shown_w_ = s.width, shown_h_ = s.height;
  if (asked.Empty() || !ready || hard_ || s.pixel != nullptr) return false;
  const auto fit = [&](float x0, float y0, float x1, float y1) { return Fit(RectF{x0, y0, x1, y1}, s); };
  const Box view = fit(static_cast<float>(asked.x0), static_cast<float>(asked.y0), static_cast<float>(asked.x1), static_cast<float>(asked.y1));
  view_ = view.Empty() ? Box{0, 0, 4, 1} : view;
  // 泛光散得最远；透光的模型还要看得到身后一圈
  const float pad = std::ceil(kBloomReach * s.bloom_unit) + 16.0f;
  near_view_ = fit(view_.x0 - pad, view_.y0 - pad, view_.x1 + pad, view_.y1 + pad);
  for (int pass = 0; pass < 2; ++pass) {
    for (const SceneModel& m : s.models) {
      if (!m.refract.on || ModelBox(s, m, 1.0f, 2.0f).Meet(near_view_).Empty()) continue;
      const float reach = m.radius * kRefractReach;
      near_view_.Add(fit(m.x - reach, m.y - reach, m.x + reach, m.y + reach));
      near_view_.Add(ModelBox(s, m, 1.0f, 2.0f));
    }
  }
  return true;
}

bool SceneRenderer::Render(const Scene& s, std::vector<uint8_t>& out) {
  if (s.width <= 0 || s.height <= 0 || s.width > kMaxSide || s.height > kMaxSide) return false;
  if (s.pixelate.cell > 1) return RenderCoarse(s, out);
  float model_pixels = 0.0f;
  for (const SceneModel& m : s.models) {
    // 层层叠叠的模型同一处要涂很多遍，按面积算；球的面积正好对应 4
    model_pixels += std::max(4.0f, m.mesh ? m.mesh->surface / 3.1415927f : 0.0f) * m.radius * m.radius;
  }
  samples_ = model_pixels <= kFineModelPixels ? kModelSamples : model_pixels <= kFairModelPixels ? 2 : 1;
  if (hard_) samples_ = 1;
  Order order = Sort(s);
  const bool same = valid_ && order == order_ && s.width == baked_.width && s.height == baked_.height &&
                    s.glare == baked_.glare && s.contact == baked_.contact && s.bloom_unit == baked_.bloom_unit &&
                    (Same(s.environment, baked_.environment) || std::max(s.environment.intensity, baked_.environment.intensity) <= 0.0f) && Same(s.ambient, baked_.ambient) &&
                    s.elements.size() == baked_.elements.size() && s.models.size() == baked_.models.size();
  order_ = std::move(order);
  const bool still = same && Same(s.elements, baked_.elements) && (!(s.contact > 0.0f) || SameHeights(s.elements, baked_.elements));
  changed_ = Box{};
  rebaked_ = !still || !(Same(s.models, baked_.models) || RepaintModels(s));
  if (rebaked_) {
    valid_ = false;
    if (!same || !(still ? RebakeModels(s) : RebakePart(s))) Bake(s), changed_ = Box{0, 0, (s.width + 3) / 4 * 4, s.height};
    baked_ = s;
    valid_ = true;
  } else {
    baked_.models = s.models;
  }

  // 只有环境光时亮度不会超过底色，不需要压缩亮部，颜色与指定的完全相同
  const bool exact = s.lights.empty() && emitters_.empty() && s.glows.empty() && !(s.environment.intensity > 0.0f) && std::max({s.ambient.r, s.ambient.g, s.ambient.b}) <= 1.0f;
  if (const Box whole{0, 0, (s.width + 3) / 4 * 4, s.height}; !Settled(s, exact)) Settle(s, whole, exact);
  else if (!changed_.Empty()) Settle(s, changed_, exact);

  const bool part = Frame(s, out);
  peak_ = 0.0f;
  if (!part) extended_.clear();
  if (s.linear) {
    // 上一帧画过的地方擦掉，其余本来就是空的
    const size_t size = static_cast<size_t>(s.width) * static_cast<size_t>(s.height) * 8;
    if (canvas_.size() != size || touched_.rows.size() != static_cast<size_t>(s.height)) {
      canvas_.assign(size, 0.0f);
    } else {
      Rows(crew_.get(), 0, s.height, [&](int first, int last) {
        for (int y = first; y < last; ++y) {
          const auto [x0, x1] = touched_.rows[static_cast<size_t>(y)];
          if (x1 > x0) std::fill_n(&canvas_[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x0)) * 8], static_cast<size_t>(std::min(x1, s.width) - x0) * 8, 0.0f);
        }
      });
    }
    touched_.Reset(s.height);
  } else if (part) {
    draft_.resize(static_cast<size_t>(s.width) * static_cast<size_t>(s.height) * 4);
    const size_t row = static_cast<size_t>(s.width) * 4;
    std::fill_n(&draft_[static_cast<size_t>(near_view_.y0) * row], static_cast<size_t>(near_view_.y1 - near_view_.y0) * row, uint8_t{0});
    touched_.rows.clear();
  } else {
    out.assign(static_cast<size_t>(s.width) * s.height * 4, 0);
    touched_.rows.clear();
  }
  std::vector<uint8_t>& paper = part ? draft_ : out;
  CastSoftShadows(s);
  const bool blooms = StartBloom(s);
  Shade(s, exact, blooms, paper);

  // 光环太多、柔光太宽时按同一比例收窄柔光，保证一帧画得完
  auto ring_work = [&](float k) {
    float sum = 0.0f;
    for (const SceneRing& r : s.rings) sum += RingWork(r, r.glow * k);
    return sum;
  };
  float glow = 1.0f;
  if (ring_work(1.0f) > kRingBudget) {
    float lo = 0.0f, hi = 1.0f;
    for (int i = 0; i < 12; ++i) {
      const float mid = (lo + hi) * 0.5f;
      (ring_work(mid) > kRingBudget ? hi : lo) = mid;
    }
    glow = lo;
  }

  if (s.linear) {
    Compose(s, glow, blooms, canvas_);
    Develop(s, out);
  } else {
    Compose(s, glow, blooms, paper);
    if (s.pixel != nullptr) pixel_.Draw(*s.pixel, s.width, s.height, paper);
    Cap(s, paper);
    for (int y = view_.y0; part && y < view_.y1; ++y) {
      const size_t at = (static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(view_.x0)) * 4;
      std::copy_n(&paper[at], static_cast<size_t>(std::min(view_.x1, s.width) - view_.x0) * 4, &out[at]);
    }
  }
  return true;
}

}  // namespace suzu::render
