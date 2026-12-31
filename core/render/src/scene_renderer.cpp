#include "suzu/render/scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "scene_environment.h"
#include "scene_glow.h"
#include "scene_internal.h"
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
  const size_t p = static_cast<size_t>(y) * stride_ + x;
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
    const size_t row = static_cast<size_t>(y) * stride_;
    std::fill(&surface_.rough[row] + fx0, &surface_.rough[row] + fx1, m.roughness);
    std::fill(&surface_.alpha[row] + fx0, &surface_.alpha[row] + fx1, 1.0f);
    std::fill(&surface_.top[row] + fx0, &surface_.top[row] + fx1, index);
    std::fill(&surface_.flat[row] + fx0, &surface_.flat[row] + fx1, m.lit ? 0.0f : 1.0f);
    if (reflects) {
      std::fill(&surface_.metal[row] + fx0, &surface_.metal[row] + fx1, finish.metal);
      std::fill(&surface_.mirror[row] + fx0, &surface_.mirror[row] + fx1, finish.mirror);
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
        const size_t p = static_cast<size_t>(y) * stride_ + x;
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
          const size_t p = static_cast<size_t>(y) * stride_ + x;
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
  if (model.mesh == nullptr || !(model.radius > 0.0f)) return;
  const Mesh& mesh = *model.mesh;
  const int samples = samples_;
  std::vector<Vec3> pos, nrm;
  PoseVertices(mesh, model, pos, nrm);
  float ex = 1.0f, ey = 1.0f;  // 离中心最远到哪，按半径算
  if (model.tight) {
    ex = ey = 0.0f;
    for (const Vec3& v : pos) ex = std::max(ex, std::fabs(v.x)), ey = std::max(ey, std::fabs(v.y));
  }
  const int x0 = std::max(0, static_cast<int>(std::floor(model.x - model.radius * ex)));
  const int y0 = std::max(0, static_cast<int>(std::floor(model.y - model.radius * ey)));
  const int x1 = std::min(s.width, static_cast<int>(std::ceil(model.x + model.radius * ex)));
  const int y1 = std::min(s.height, static_cast<int>(std::ceil(model.y + model.radius * ey)));
  if (x1 <= x0 || y1 <= y0) return;
  for (Vec3& v : pos) v = Vec3{(model.x + v.x * model.radius - x0) * samples, (model.y - v.y * model.radius - y0) * samples, v.z};

  struct Sample {
    float z = -1e9f, nx = 0.0f, ny = 0.0f;
    int part = -1;
  };
  const int tw = (x1 - x0) * samples, th = (y1 - y0) * samples;
  std::vector<Sample> tile(static_cast<size_t>(tw) * th);
  std::vector<char> hit(static_cast<size_t>(x1 - x0) * (y1 - y0), 0);  // 中间空着的框，大半像素什么也没有
  for (size_t pi = 0; pi < mesh.parts.size(); ++pi) {
    const Mesh::Part& part = mesh.parts[pi];
    for (uint32_t i = part.first_index; i + 2 < part.first_index + part.index_count; i += 3) {
      const uint32_t ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
      const Vec3 a = pos[ia], b = pos[ib], c = pos[ic];
      const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
      if (std::fabs(area) < 1e-6f) continue;
      Vec3 na, nb, nc;
      if (!nrm.empty()) {
        na = nrm[ia], nb = nrm[ib], nc = nrm[ic];
      } else {
        const float k = 1.0f / (samples * model.radius);  // 屏幕坐标还原到模型尺度，y 翻回向上
        const Vec3 u{(b.x - a.x) * k, -(b.y - a.y) * k, b.z - a.z};
        const Vec3 v{(c.x - a.x) * k, -(c.y - a.y) * k, c.z - a.z};
        na = nb = nc = Vec3{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
      }
      const int tx0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
      const int ty0 = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
      const int tx1 = std::min(tw - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
      const int ty1 = std::min(th - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
      const float slope[3] = {(b.y - c.y) / area, (c.y - a.y) / area, (a.y - b.y) / area};
      for (int y = ty0; y <= ty1; ++y) {
        const float py = y + 0.5f;
        // 先求这一行落在三角形里的一段，细长的三角形不必逐格试整个外框；两头各多留一格，由下面的判断定夺
        float from = static_cast<float>(tx0), to = static_cast<float>(tx1);
        const float at0[3] = {(b.x * (c.y - py) - (b.y - py) * c.x) / area, (c.x * (a.y - py) - (c.y - py) * a.x) / area,
                              (a.x * (b.y - py) - (a.y - py) * b.x) / area};
        for (int e = 0; e < 3; ++e) {
          if (std::fabs(slope[e] * area) < 0.25f) continue;  // 近乎水平的边定不出准确的交点
          const float cross = -at0[e] / slope[e] - 0.5f;
          if (slope[e] > 0.0f) from = std::max(from, cross - 1.0f);
          else to = std::min(to, cross + 1.0f);
        }
        const int span0 = static_cast<int>(std::floor(std::min(from, static_cast<float>(tx1) + 1.0f)));
        const int span1 = static_cast<int>(std::ceil(std::max(to, static_cast<float>(tx0) - 1.0f)));
        for (int x = std::max(tx0, span0); x <= std::min(tx1, span1); ++x) {
          const float px = x + 0.5f;
          const float wa = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
          const float wb = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
          const float wc = 1.0f - wa - wb;
          if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
          Sample& t = tile[static_cast<size_t>(y) * tw + x];
          const float z = wa * a.z + wb * b.z + wc * c.z;
          if (z <= t.z) continue;
          Vec3 n{na.x * wa + nb.x * wb + nc.x * wc, na.y * wa + nb.y * wb + nc.y * wc,
                 na.z * wa + nb.z * wb + nc.z * wc};
          const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
          if (!(len > 1e-12f)) continue;
          const float inv = (n.z < 0.0f ? -1.0f : 1.0f) / len;  // 双面：法线总朝向观察者
          hit[static_cast<size_t>(y / samples) * (x1 - x0) + static_cast<size_t>(x / samples)] = 1;
          t = Sample{z, n.x * inv, -n.y * inv, static_cast<int>(pi)};
        }
      }
    }
  }

  Emitter* light = Glows(model) ? &AddEmitter(std::max(2.0f, model.radius), x0, y0, x1, y1) : nullptr;
  const int top = model.z < 0.0f ? -1 : static_cast<int>(s.elements.size());
  ModelCover& covered = model_cover_[static_cast<size_t>(index)];
  covered = ModelCover{Box{x0, y0, x1, y1}, std::vector<float>(static_cast<size_t>(x1 - x0) * (y1 - y0), 0.0f)};
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      if (hit[static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0)] == 0) continue;
      LinearColor base{}, glow{};
      float nx = 0.0f, ny = 0.0f, rough = 0.0f, metal = 0.0f, k = 0.0f;
      int hits = 0;
      for (int sy = 0; sy < samples; ++sy) {
        for (int sx = 0; sx < samples; ++sx) {
          const Sample& t = tile[static_cast<size_t>((y - y0) * samples + sy) * tw +
                                 (x - x0) * samples + sx];
          if (t.part < 0) continue;
          const SurfaceMaterial& m = mesh.parts[static_cast<size_t>(t.part)].material;
          const float lit = m.opacity * model.bright;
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
      if (k <= 0.0f) continue;
      const float inv = 1.0f / k;
      const float cover = k * model.opacity / static_cast<float>(samples * samples);
      covered.k[static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0)] = cover;
      Cover(x, y, cover, LinearColor{base.r * inv * model.tint.r, base.g * inv * model.tint.g, base.b * inv * model.tint.b}, nx * inv, ny * inv,
            Finish{rough * inv, metal * inv, kGlaze + kGemMirror * model.gem, model.lit}, top, hits * 2 > samples * samples);
      if (light != nullptr) AddScaled(light->At(x, y), glow, model.opacity / static_cast<float>(samples * samples));
    }
  }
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

void SceneRenderer::Bake(const Scene& s) {
  stride_ = (s.width + 3) / 4 * 4;
  surface_.Reset(static_cast<size_t>(stride_) * s.height, s.environment.intensity > 0.0f);
  emitters_.clear();
  model_cover_.assign(s.models.size(), ModelCover{});
  for (int i : order_.models) {
    if (order_.behind[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  for (size_t i = 0; i < s.elements.size(); ++i) RasterElement(s, static_cast<int>(i), Box{0, 0, s.width, s.height});
  for (int i : order_.models) {
    if (!order_.behind[static_cast<size_t>(i)] && !order_.separate[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  Spread(s);
  Occlude(s, Box{0, 0, stride_, s.height});
  SaveBehindModels(s);
  for (int i : order_.models) {
    if (order_.separate[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  Resolve(s, Box{0, 0, stride_, s.height});
}

// 只有几个形状挪了位置，又没有模型和自发光牵连别处：重算它们原来和现在碰得到的一块。
// 选中框滑动时每帧都走这里。画不了时返回 false
bool SceneRenderer::RebakePart(const Scene& s) {
  if (!s.models.empty() || !emitters_.empty()) return false;
  RectF dirty{};
  for (size_t i = 0; i < s.elements.size(); ++i) {
    const SceneElement &a = s.elements[i], &b = baked_.elements[i];
    if (Same(a, b) && a.elevation == b.elevation) continue;
    const auto glows = [](const SurfaceMaterial& m) { return Luma(m.emission) > 0.0f || Luma(m.emission_end) > 0.0f; };
    if (glows(a.material) || glows(b.material)) return false;
    for (const SceneElement* e : {&a, &b}) {
      const float m = 2.0f + (s.contact > 0.0f ? ContactReach(*e) : 0.0f);
      const RectF r{e->rect.left - m, e->rect.top - m, e->rect.right + m, e->rect.bottom + m};
      dirty = dirty.Empty() ? r : RectF{std::min(dirty.left, r.left), std::min(dirty.top, r.top), std::max(dirty.right, r.right), std::max(dirty.bottom, r.bottom)};
    }
  }
  const Box area{std::clamp(static_cast<int>(dirty.left), 0, s.width) / 4 * 4, std::clamp(static_cast<int>(dirty.top), 0, s.height),
                 (std::clamp(static_cast<int>(dirty.right) + 1, 0, s.width) + 3) / 4 * 4, std::clamp(static_cast<int>(dirty.bottom) + 1, 0, s.height)};
  for (int y = area.y0; y < area.y1; ++y) surface_.Clear(static_cast<size_t>(y) * stride_ + area.x0, static_cast<size_t>(y) * stride_ + area.x1);
  for (size_t i = 0; i < s.elements.size(); ++i) RasterElement(s, static_cast<int>(i), Box{area.x0, area.y0, std::min(area.x1, s.width), area.y1});
  Occlude(s, area);
  Resolve(s, area);
  return true;
}

// 记下可单独重画的模型盖住之前的表面。四周多留一些，模型轻微浮动时不必重来
void SceneRenderer::SaveBehindModels(const Scene& s) {
  under_ = Box{};
  RectF u{};
  bool any = false;
  for (size_t i = 0; i < s.models.size(); ++i) {
    if (!order_.separate[i]) continue;
    const SceneModel& m = s.models[i];
    const float r = m.radius * 1.4f + 2.0f;
    const RectF b{m.x - r, m.y - r, m.x + r, m.y + r};
    u = any ? RectF{std::min(u.left, b.left), std::min(u.top, b.top), std::max(u.right, b.right),
                    std::max(u.bottom, b.bottom)}
            : b;
    any = true;
  }
  if (!any) return;
  under_ = Box{std::clamp(static_cast<int>(u.left), 0, s.width) / 4 * 4, std::clamp(static_cast<int>(u.top), 0, s.height),
               (std::clamp(static_cast<int>(u.right) + 1, 0, s.width) + 3) / 4 * 4,
               std::clamp(static_cast<int>(u.bottom) + 1, 0, s.height)};
  under_surface_.clear();
  under_top_.clear();
  under_light_.clear();
  for (int y = under_.y0; y < under_.y1; ++y) {
    const size_t row = static_cast<size_t>(y) * stride_;
    surface_.EachChannel([&](std::vector<float>& v) {
      under_surface_.insert(under_surface_.end(), v.begin() + row + under_.x0, v.begin() + row + under_.x1);
    });
    under_top_.insert(under_top_.end(), surface_.top.begin() + row + under_.x0, surface_.top.begin() + row + under_.x1);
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
    if (!order_.separate[i] || a.mesh != b.mesh || a.radius != b.radius ||
        a.x - a.radius < under_.x0 || a.x + a.radius > under_.x1 || a.y - a.radius < under_.y0 ||
        a.y + a.radius > under_.y1) {
      return false;
    }
  }
  size_t at = 0, at_top = 0, at_light = 0;
  const size_t n = static_cast<size_t>(under_.x1 - under_.x0);
  for (int y = under_.y0; y < under_.y1; ++y) {
    const size_t row = static_cast<size_t>(y) * stride_ + under_.x0;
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
      int reach = 2;  // 双线性放大多取一格
      for (int r : BoxBlurRadii(sigma * height / kLow)) reach += r;
      reach *= kLow;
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
  for (int y = area.y0; y < area.y1; ++y) {
    const size_t row = static_cast<size_t>(y) * stride_;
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

  const int reach_x0 = std::max(reach_.x0, area.x0), reach_x1 = std::min(reach_.x1, area.x1);
  const int reach_y0 = std::max(reach_.y0, area.y0), reach_y1 = std::min(reach_.y1, area.y1);
  if (reach_x1 > reach_x0) {
    LowRow irr_row(irradiance_, lw, lh), glare_row(glare_, lw, lh);
    for (int y = reach_y0; y < reach_y1; ++y) {
      irr_row.Seek(y);
      if (s.glare > 0.0f) glare_row.Seek(y);
      for (int x = reach_x0; x < reach_x1; ++x) {
        const size_t p = static_cast<size_t>(y) * stride_ + x;
        if (f.alpha[p] <= 0.0f) continue;
        const LinearColor e = irr_row.At(x);
        LinearColor c{f.r[p] * e.r, f.g[p] * e.g, f.b[p] * e.b};
        // 倾斜的边缘掠射反光，越光滑越明显
        const float rim = std::sqrt(f.nx[p] * f.nx[p] + f.ny[p] * f.ny[p]) * (f.alpha[p] - f.rough[p]) * 0.3f;
        AddScaled(c, e, std::max(0.0f, rim));
        if (s.glare > 0.0f) AddScaled(c, glare_row.At(x), f.alpha[p]);
        for (const Emitter& em : emitters_) {
          if (em.Contains(x, y)) AddScaled(c, em.At(x, y), 1.0f);
        }
        steady_r_[p] += c.r;
        steady_g_[p] += c.g;
        steady_b_[p] += c.b;
      }
    }
  }

  // 表面数据换算成光照直接可用的形式，之后每帧不再重复
  for (int y = area.y0; y < area.y1; ++y) {
    const size_t row = static_cast<size_t>(y) * stride_;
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
  Reflect(s, area);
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
  rebaked_ = !still || !(Same(s.models, baked_.models) || RepaintModels(s));
  if (rebaked_) {
    valid_ = false;
    if (still || !same || !RebakePart(s)) Bake(s);
    baked_ = s;
    valid_ = true;
  } else {
    baked_.models = s.models;
  }

  const size_t n_li = s.lights.size();
  float total = Luma(s.ambient);
  for (const SceneLight& l : s.lights) total += Luma(l.color);
  const size_t n_cast = std::max<size_t>(1, n_li);  // 投影的来源；没有灯时是天光
  // 只有环境光时亮度不会超过底色，不需要压缩亮部，颜色与指定的完全相同
  const bool exact = n_li == 0 && emitters_.empty() && s.glows.empty() && !(s.environment.intensity > 0.0f) && std::max({s.ambient.r, s.ambient.g, s.ambient.b}) <= 1.0f;

  const Surface& f = surface_;
  const std::vector<float>& encode = EncodeTable();
  const size_t stride = static_cast<size_t>(stride_);
  std::vector<float> lit(stride * n_cast), cast(stride), drop(stride);
  out.assign(static_cast<size_t>(s.width) * s.height * 4, 0);
  CastSoftShadows(s);
  const bool blooms = StartBloom(s);
  std::vector<float> bloom_row(blooms ? stride : 0);
  const float dither = hard_ ? 0.0f : 0.5f;  // 之后还要分级，抖动会在交界处留下碎点
  NearLight near(s, soft_shadow_);
  for (int y = 0; y < s.height; ++y) {
    const size_t row = static_cast<size_t>(y) * stride;
    const float py = y + 0.5f;

    // 投影：lit 是形状落在下层表面上的遮挡；drop 是落在窗口背后的，只能以黑色加透明度表示
    std::fill(drop.begin(), drop.end(), 0.0f);
    std::fill(lit.begin(), lit.end(), 1.0f);
    for (size_t j = 0; j < n_cast; ++j) {
      const SceneLight* light = n_li > 0 ? &s.lights[j] : nullptr;
      bool any = false;
      for (size_t i = 0; i < s.elements.size(); ++i) {
        const SceneElement& e = s.elements[i];
        if (e.elevation <= 0.0f || e.shadow.on) continue;
        const Shadow sh = MakeShadow(e, light);
        if (py < sh.bounds.top || py > sh.bounds.bottom) continue;
        if (!any) std::fill(cast.begin(), cast.end(), 0.0f);
        any = true;
        const int x0 = std::clamp(static_cast<int>(sh.bounds.left), 0, s.width) / 4 * 4;
        const int x1 = std::min(s.width, static_cast<int>(sh.bounds.right) + 1);
        // 离左右两端够远的中段，浓度只由所在行决定（倒角、圆角都影响不到，或已完全落在影子里）
        const float inset = std::max(2.0f * sh.sigma, std::max(std::min(e.corner, std::min(e.rect.Width(), e.rect.Height()) * 0.5f), e.clip_corner) + sh.sigma);
        // 一圈的边框，中段取挖空的那部分
        const bool ring = !e.hole.Empty();
        const float from = ring ? e.hole.left + e.hole_left : e.rect.left, to = ring ? e.hole.right - e.hole_right : e.rect.right;
        const int mid0 = static_cast<int>(std::ceil((from + sh.dx + inset) / 4.0f)) * 4;
        const int mid1 = static_cast<int>(std::floor((to + sh.dx - inset) / 4.0f)) * 4;
        const F4 mid = ShadowAt(e, sh, sh.dx + (from + to) * 0.5f, py) * e.material.opacity;
        const bool mid_empty = !AnyGt(mid, 0.0f);
        for (int x = x0; x < x1; x += 4) {
          const bool flat = x >= mid0 && x < mid1;
          if (flat && mid_empty) {
            x = mid1 - 4;
            continue;
          }
          const F4 below = F4(static_cast<float>(i)) - F4::FromInt(&f.top[row + x]);  // 大于 0：表面在这个形状之下
          if (!AnyGt(below, 0.0f) && !AnyGt(1.0f, F4::Load(&f.alpha[row + x]))) continue;
          F4 k = mid;
          if (!flat) {
            const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
            k = ShadowAt(e, sh, F4::Load(xs), py) * e.material.opacity;
          }
          float* l = &lit[j * stride + x];
          SelectGt(below, 0.0f, Min(F4::Load(l), F4(1.0f) - k), F4::Load(l)).Store(l);
          float* to = &cast[static_cast<size_t>(x)];
          Max(F4::Load(to), k).Store(to);
        }
      }
      if (!any || total <= 0.0f) continue;
      const float share = light != nullptr ? Luma(light->color) / total : kSkyShare;
      for (size_t x = 0; x < stride; ++x) drop[x] += cast[x] * share;
    }

    const float* dither_row = NoiseRow(y + 5);
    near.Seek(y);
    CoverRow(s, y, near.Covered());
    const bool bloom_here = blooms && BloomRow(s, y, bloom_row);
    for (int x = 0; x < s.width; x += 4) {
      const size_t p = row + x;
      const F4 alpha = F4::Load(&f.alpha[p]);
      if (!AnyGt(alpha, 0.0f)) {
        // 没有表面的地方只有投影：黑色加透明度
        const F4 d = Min(F4::Load(&drop[static_cast<size_t>(x)]), 1.0f);
        if (!AnyGt(d, 0.0f)) continue;
        int32_t a[4];
        const F4 bias = F4::Load(&dither_row[(x + 12) & (kNoiseSide - 1)]) * dither + 0.5f;
        SelectGt(d, 0.9995f, 255.0f, SelectGt(d, 0.0f, d * 255.0f + bias, 0.0f)).StoreInt(a);
        for (int i = 0; i < std::min(4, s.width - x); ++i) {
          out[(static_cast<size_t>(y) * s.width + x + i) * 4 + 3] = static_cast<uint8_t>(a[i]);
        }
        continue;
      }
      F4 r = F4::Load(&steady_r_[p]), g = F4::Load(&steady_g_[p]), b = F4::Load(&steady_b_[p]);
      const F4 nx = F4::Load(&f.nx[p]), ny = F4::Load(&f.ny[p]), nz = F4::Load(&f.nz[p]);
      const F4 a2 = F4::Load(&f.rough[p]);
      const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
      const F4 px = F4::Load(xs);
      for (size_t j = 0; j < n_li; ++j) {
        const SceneLight& l = s.lights[j];
        // 面光源取离该像素最近的一点作代表
        const F4 dx = Clamp(px, l.position.x - l.half_w, l.position.x + l.half_w) - px;
        const F4 dy = std::clamp(py, l.position.y - l.half_h, l.position.y + l.half_h) - py;
        const F4 dz = std::max(1.0f, l.position.z);
        const F4 inv_r = F4(1.0f) / Sqrt(dx * dx + dy * dy + dz * dz);
        const F4 lx = dx * inv_r, ly = dy * inv_r, lz = dz * inv_r, lz1 = lz + 1.0f;
        const F4 nl = Max(nx * lx + ny * ly + nz * lz, 0.0f);
        const F4 inv_h = F4(1.0f) / Sqrt(lx * lx + ly * ly + lz1 * lz1);
        const F4 nh = Clamp((nx * lx + ny * ly + nz * lz1) * inv_h, 0.0f, 1.0f);
        const F4 q = nh * nh * (a2 - 1.0f) + 1.0f;
        const F4 h = F4(1.0f) - Min(lz1 * inv_h, 1.0f);
        const F4 h2 = h * h;
        const F4 fresnel = F4(0.04f) + F4(0.96f) * h2 * h2 * h;
        const F4 e = nl * lz * lz * F4::Load(&lit[j * stride + x]);
        const F4 spec = e * a2 / (q * q) * fresnel * 0.25f * alpha;
        r = r + F4(l.color.r) * (F4::Load(&f.r[p]) * e + spec);
        g = g + F4(l.color.g) * (F4::Load(&f.g[p]) * e + spec);
        b = b + F4(l.color.b) * (F4::Load(&f.b[p]) * e + spec);
      }

      if (near.Reaches(x)) {
        const NearLight::Surface at{F4::Load(&f.r[p]), F4::Load(&f.g[p]), F4::Load(&f.b[p]), nx, ny, nz, a2, alpha, F4::FromInt(&f.top[p])};
        near.Apply(x, at, r, g, b);
        near.ApplyModel(x, at, r, g, b);
      }
      if (bloom_here && AnyGt(F4::Load(&bloom_row[static_cast<size_t>(x)]), 0.0f)) {
        float lr[4], lg[4], lb[4];
        r.Store(lr), g.Store(lg), b.Store(lb);
        for (int i = 0; i < std::min(4, s.width - x); ++i) AddBrightModel(x + i, y, LinearColor{lr[i], lg[i], lb[i]}, bloom_row[static_cast<size_t>(x + i)]);
      }
      const float* noise = &dither_row[(x + 12) & (kNoiseSide - 1)];
      const F4 bias = F4::Load(noise) * dither + 0.5f;
      F4 shade = Min(F4::Load(&drop[static_cast<size_t>(x)]), 1.0f);
      if (s.see_through > 0.0f) shade = shade * Max(F4(1.0f) - alpha * (1.0f / std::max(0.05f, 1.0f - s.see_through)), 0.0f);
      const F4 cover = alpha + shade * (F4(1.0f) - alpha);
      const F4 a8 = SelectGt(cover, 0.9995f, 255.0f, SelectGt(cover, 0.0f, cover * 255.0f + bias, 0.0f));
      const F4 inv = F4::Load(&f.inv_alpha[p]), scale = alpha * 255.0f;
      auto channel = [&](F4 c, int32_t* to) {
        int32_t code[4];
        ((exact ? Clamp(c * inv, 0.0f, 1.0f) : ToneMap(c * inv)) * 4096.0f + 0.5f).StoreInt(code);
        const float v[4] = {encode[static_cast<size_t>(code[0])], encode[static_cast<size_t>(code[1])],
                            encode[static_cast<size_t>(code[2])], encode[static_cast<size_t>(code[3])]};
        Min(F4::Load(v) * scale + bias, a8).StoreInt(to);  // 恒非负，截断即取整
      };
      int32_t px_b[4], px_g[4], px_r[4], px_a[4];
      channel(b, px_b);
      channel(g, px_g);
      channel(r, px_r);
      a8.StoreInt(px_a);
      uint8_t* o = &out[(static_cast<size_t>(y) * s.width + x) * 4];
      const int n = std::min(4, s.width - x);
      for (int i = 0; i < n; ++i, o += 4) {
        o[0] = static_cast<uint8_t>(px_b[i]);
        o[1] = static_cast<uint8_t>(px_g[i]);
        o[2] = static_cast<uint8_t>(px_r[i]);
        o[3] = static_cast<uint8_t>(px_a[i]);
      }
    }
  }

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

  for (size_t i = 0; i < s.elements.size(); ++i) DrawShadow(s, static_cast<int>(i), out);
  for (size_t i = 0; i < s.elements.size(); ++i) DrawOutline(s, static_cast<int>(i), out);
  DrawSurfaceFx(s, out);
  DrawOverlays(s, glow, out);
  DrawSprites(s, false, out);
  DrawSprites(s, true, out);
  if (blooms) AddBloom(s, out);
  if (s.pixel != nullptr) pixel_.Draw(*s.pixel, s.width, s.height, out);
  else if (s.text_slide.active && !ink_.dry.empty()) CompositeSlideText(s.text_slide, ink_, s.width, s.height, out);
  DrawFrontMesh(s, out);
  DrawGlass(s, out);
  return true;
}

}  // namespace suzu::render
