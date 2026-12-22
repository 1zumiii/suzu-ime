#include "suzu/render/scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "suzu/render/image_ops.h"

namespace suzu::render {
namespace {

constexpr int kMaxSide = 8192;
constexpr int kLow = 4;           // 自发光扩散在 1/4 分辨率上算
constexpr int kModelSamples = 3;  // 网格每轴超采样数
constexpr float kShoulder = 0.8f; // 超过此亮度开始压缩高光

// 高度 h 的朗伯面光源照到平面上的核 h²/(π(d²+h²)²) 恰好是高斯核的指数混合：
// ∫ h² e^{-t h²} · G(σ²=1/2t) dt。取四个等权分位点，σ = h / sqrt(-2 ln(1-u))。
constexpr std::array<float, 4> kLambertSigma{1.9350f, 1.0314f, 0.7140f, 0.4904f};
constexpr float kGlareSigma = 2.5f;

float Sat(float v) noexcept { return std::clamp(v, 0.0f, 1.0f); }
float Luma(const LinearColor& c) noexcept { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }
void AddScaled(LinearColor& a, const LinearColor& b, float k) noexcept {
  a.r += b.r * k;
  a.g += b.g * k;
  a.b += b.b * k;
}

// 像素噪声，[-1, 1]
float Noise(int x, int y) noexcept {
  uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  h ^= h >> 16;
  return static_cast<float>(h & 0xFFFFu) / 32767.5f - 1.0f;
}

const std::vector<float>& EncodeTable() {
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

float ToneMap(float v) noexcept {
  if (v <= kShoulder) return std::max(0.0f, v);
  constexpr float room = 1.0f - kShoulder;
  const float x = (v - kShoulder) / room;
  return kShoulder + room * x / (1.0f + x);
}

float ShapeDistance(const SceneElement& e, float px, float py) noexcept {
  const float hw = e.rect.Width() * 0.5f, hh = e.rect.Height() * 0.5f;
  const float c = std::clamp(e.corner, 0.0f, std::min(hw, hh));
  const float ax = std::fabs(px - (e.rect.left + hw)), ay = std::fabs(py - (e.rect.top + hh));
  if (e.shape == ShapeKind::kChamferRect) {
    return std::max({ax - hw, ay - hh, (ax + ay - (hw + hh - c)) * 0.70710678f});
  }
  const float qx = ax - (hw - c), qy = ay - (hh - c);
  const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - c;
}

// 光源越大、离得越近，投影越软
float ShadowSoftness(const SceneLight& l) noexcept {
  return std::clamp((l.half_w + l.half_h) * 0.5f / std::max(1.0f, l.position.z), 0.4f, 1.0f);
}
constexpr float kMaxSlope = 0.6f;

struct Shadow {
  float dx = 0.0f, dy = 0.0f, sigma = 1.0f;
  RectF bounds{};
};

Shadow MakeShadow(const SceneElement& e, const SceneLight& l) noexcept {
  Shadow s;
  const float z = std::max(1.0f, l.position.z);
  const float cx = (e.rect.left + e.rect.right) * 0.5f, cy = (e.rect.top + e.rect.bottom) * 0.5f;
  s.dx = std::clamp((cx - l.position.x) / z, -kMaxSlope, kMaxSlope) * e.elevation;
  s.dy = std::clamp((cy - l.position.y) / z, -kMaxSlope, kMaxSlope) * e.elevation;
  s.sigma = std::max(0.5f, e.elevation * ShadowSoftness(l));
  const float r = 2.0f * s.sigma;
  s.bounds = RectF{e.rect.left + s.dx - r, e.rect.top + s.dy - r,
                   e.rect.right + s.dx + r, e.rect.bottom + s.dy + r};
  return s;
}

float ShadowAt(const SceneElement& e, const Shadow& s, float px, float py) noexcept {
  if (px < s.bounds.left || px > s.bounds.right || py < s.bounds.top || py > s.bounds.bottom) return 0.0f;
  const float t = Sat(0.5f - ShapeDistance(e, px - s.dx, py - s.dy) / (4.0f * s.sigma));
  return t * t * (3.0f - 2.0f * t);
}

void BoxPass(const LinearColor* src, LinearColor* dst, int n, int stride, int r) noexcept {
  const float k = 1.0f / static_cast<float>(2 * r + 1);
  LinearColor sum{};
  for (int i = 0; i <= std::min(r, n - 1); ++i) AddScaled(sum, src[i * stride], 1.0f);
  for (int i = 0; i < n; ++i) {
    dst[i * stride] = LinearColor{sum.r * k, sum.g * k, sum.b * k};
    if (i + r + 1 < n) AddScaled(sum, src[(i + r + 1) * stride], 1.0f);
    if (i - r >= 0) AddScaled(sum, src[(i - r) * stride], -1.0f);
  }
}

std::vector<LinearColor> Blurred(const std::vector<LinearColor>& src, int w, int h, float sigma) {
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
    const float u = fx - x0;
    const LinearColor &a = row_[static_cast<size_t>(x0)], &b = row_[static_cast<size_t>(x0) + 1];
    return LinearColor{a.r + (b.r - a.r) * u, a.g + (b.g - a.g) * u, a.b + (b.b - a.b) * u};
  }

 private:
  const std::vector<LinearColor>& src_;
  std::vector<LinearColor> row_;
  int w_, h_;
};

bool Same(const LinearColor& a, const LinearColor& b) noexcept {
  return a.r == b.r && a.g == b.g && a.b == b.b;
}
bool Same(const SurfaceMaterial& a, const SurfaceMaterial& b) noexcept {
  return Same(a.base, b.base) && a.opacity == b.opacity && a.roughness == b.roughness &&
         Same(a.emission, b.emission) && a.thickness == b.thickness && a.grain == b.grain;
}
bool Same(const SceneElement& a, const SceneElement& b) noexcept {
  return a.shape == b.shape && a.rect.left == b.rect.left && a.rect.top == b.rect.top &&
         a.rect.right == b.rect.right && a.rect.bottom == b.rect.bottom && a.corner == b.corner &&
         Same(a.material, b.material);
}
bool Same(const SceneModel& a, const SceneModel& b) noexcept {
  return a.mesh == b.mesh && a.x == b.x && a.y == b.y && a.radius == b.radius &&
         a.rotation.x == b.rotation.x && a.rotation.y == b.rotation.y &&
         a.rotation.z == b.rotation.z && a.behind == b.behind;
}
template <class T>
bool Same(const std::vector<T>& a, const std::vector<T>& b) noexcept {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](const T& x, const T& y) { return Same(x, y); });
}

Vec3 Rotate(Vec3 v, const Vec3& cs_x, const Vec3& cs_y, const Vec3& cs_z) noexcept {
  v = Vec3{v.x, v.y * cs_x.x - v.z * cs_x.y, v.y * cs_x.y + v.z * cs_x.x};
  v = Vec3{v.x * cs_y.x + v.z * cs_y.y, v.y, -v.x * cs_y.y + v.z * cs_y.x};
  return Vec3{v.x * cs_z.x - v.y * cs_z.y, v.x * cs_z.y + v.y * cs_z.x, v.z};
}

}  // namespace

LinearColor ToLinear(Rgba c) noexcept {
  auto f = [](uint8_t v) {
    const float s = static_cast<float>(v) / 255.0f;
    return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
  };
  return LinearColor{f(c.r), f(c.g), f(c.b)};
}

float SceneElementMargin(const SceneElement& e, const std::vector<SceneLight>& lights) noexcept {
  float m = 0.0f;
  for (const SceneLight& l : lights) {
    m = std::max(m, e.elevation * kMaxSlope + 2.0f * std::max(0.5f, e.elevation * ShadowSoftness(l)));
  }
  return e.elevation > 0.0f ? std::ceil(m) : 0.0f;
}

std::vector<LinearColor>& SceneRenderer::EmittersAt(float height) {
  for (Emitters& e : emitters_) {
    if (std::fabs(e.height - height) < 0.5f) return e.full;
  }
  emitters_.push_back(Emitters{height, std::vector<LinearColor>(surface_.size())});
  return emitters_.back().full;
}

void SceneRenderer::Cover(size_t p, float k, const LinearColor& base, float nx, float ny,
                          float rough, int top) noexcept {
  Surface& s = surface_[p];
  const float keep = 1.0f - k;
  s.base = LinearColor{s.base.r * keep + base.r * k, s.base.g * keep + base.g * k,
                       s.base.b * keep + base.b * k};
  s.nx = s.nx * keep + nx * k;
  s.ny = s.ny * keep + ny * k;
  s.roughness = s.roughness * keep + rough * k;
  s.alpha = s.alpha * keep + k;
  if (k > 0.5f) s.top = top;
  for (Emitters& e : emitters_) {
    LinearColor& c = e.full[p];
    c = LinearColor{c.r * keep, c.g * keep, c.b * keep};
  }
}

void SceneRenderer::RasterElement(const Scene& s, int index) {
  const SceneElement& e = s.elements[static_cast<size_t>(index)];
  const SurfaceMaterial& m = e.material;
  if (e.rect.Empty() || m.opacity <= 0.0f) return;
  const float half_short = std::min(e.rect.Width(), e.rect.Height()) * 0.5f;
  const float bevel = std::clamp(m.thickness, 1.0f, std::max(1.0f, half_short));
  const bool glows = Luma(m.emission) > 0.0f;
  std::vector<LinearColor>* light = glows ? &EmittersAt(std::max(2.0f, m.thickness)) : nullptr;

  const int x0 = std::max(0, static_cast<int>(std::floor(e.rect.left - 1.0f)));
  const int y0 = std::max(0, static_cast<int>(std::floor(e.rect.top - 1.0f)));
  const int x1 = std::min(s.width, static_cast<int>(std::ceil(e.rect.right + 1.0f)));
  const int y1 = std::min(s.height, static_cast<int>(std::ceil(e.rect.bottom + 1.0f)));
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const float px = x + 0.5f, py = y + 0.5f;
      const float d = ShapeDistance(e, px, py);
      const float k = Sat(0.5f - d) * m.opacity;
      if (k <= 0.0f) continue;
      float nx = 0.0f, ny = 0.0f;
      if (d > -bevel) {
        const float t = Sat(1.0f + d / bevel);
        const float tilt = 0.75f * t * t;
        nx = (ShapeDistance(e, px + 0.5f, py) - ShapeDistance(e, px - 0.5f, py)) * tilt;
        ny = (ShapeDistance(e, px, py + 0.5f) - ShapeDistance(e, px, py - 0.5f)) * tilt;
      }
      LinearColor base = m.base;
      if (m.grain > 0.0f) {
        const float n = Noise(x, y);
        nx += n * m.grain * 0.05f;
        ny += Noise(y + 71, x + 13) * m.grain * 0.05f;
        const float g = 1.0f + n * m.grain * 0.06f;
        base = LinearColor{base.r * g, base.g * g, base.b * g};
      }
      const size_t p = static_cast<size_t>(y) * s.width + x;
      Cover(p, k, base, nx, ny, m.roughness, index);
      // 中心的发光路径更长，略亮于边缘
      if (light != nullptr) AddScaled((*light)[p], m.emission, k * (0.7f + 0.3f * Sat(-d / half_short)));
    }
  }
}

void SceneRenderer::RasterModel(const Scene& s, const SceneModel& model) {
  if (model.mesh == nullptr || !(model.radius > 0.0f)) return;
  const Mesh& mesh = *model.mesh;
  const int x0 = std::max(0, static_cast<int>(std::floor(model.x - model.radius)));
  const int y0 = std::max(0, static_cast<int>(std::floor(model.y - model.radius)));
  const int x1 = std::min(s.width, static_cast<int>(std::ceil(model.x + model.radius)));
  const int y1 = std::min(s.height, static_cast<int>(std::ceil(model.y + model.radius)));
  if (x1 <= x0 || y1 <= y0) return;

  auto cs = [](float a) { return Vec3{std::cos(a), std::sin(a), 0.0f}; };
  const Vec3 rx = cs(model.rotation.x), ry = cs(model.rotation.y), rz = cs(model.rotation.z);
  std::vector<Vec3> pos(mesh.positions.size()), nrm(mesh.normals.size());
  for (size_t i = 0; i < pos.size(); ++i) {
    const Vec3 v = Rotate(mesh.positions[i], rx, ry, rz);
    pos[i] = Vec3{(model.x + v.x * model.radius - x0) * kModelSamples,
                  (model.y - v.y * model.radius - y0) * kModelSamples, v.z};
  }
  for (size_t i = 0; i < nrm.size(); ++i) nrm[i] = Rotate(mesh.normals[i], rx, ry, rz);

  struct Sample {
    float z = -1e9f, nx = 0.0f, ny = 0.0f;
    int part = -1;
  };
  const int tw = (x1 - x0) * kModelSamples, th = (y1 - y0) * kModelSamples;
  std::vector<Sample> tile(static_cast<size_t>(tw) * th);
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
        const float k = 1.0f / (kModelSamples * model.radius);  // 屏幕坐标还原到模型尺度，y 翻回向上
        const Vec3 u{(b.x - a.x) * k, -(b.y - a.y) * k, b.z - a.z};
        const Vec3 v{(c.x - a.x) * k, -(c.y - a.y) * k, c.z - a.z};
        na = nb = nc = Vec3{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
      }
      const int tx0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
      const int ty0 = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
      const int tx1 = std::min(tw - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
      const int ty1 = std::min(th - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
      for (int y = ty0; y <= ty1; ++y) {
        for (int x = tx0; x <= tx1; ++x) {
          const float px = x + 0.5f, py = y + 0.5f;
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
          t = Sample{z, n.x * inv, -n.y * inv, static_cast<int>(pi)};
        }
      }
    }
  }

  std::vector<LinearColor>* light = nullptr;
  for (const Mesh::Part& p : mesh.parts) {
    if (Luma(p.material.emission) > 0.0f) light = &EmittersAt(std::max(2.0f, model.radius));
  }
  const int top = model.behind ? -1 : static_cast<int>(s.elements.size());
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      LinearColor base{}, glow{};
      float nx = 0.0f, ny = 0.0f, rough = 0.0f, k = 0.0f;
      for (int sy = 0; sy < kModelSamples; ++sy) {
        for (int sx = 0; sx < kModelSamples; ++sx) {
          const Sample& t = tile[static_cast<size_t>((y - y0) * kModelSamples + sy) * tw +
                                 (x - x0) * kModelSamples + sx];
          if (t.part < 0) continue;
          const SurfaceMaterial& m = mesh.parts[static_cast<size_t>(t.part)].material;
          AddScaled(base, m.base, m.opacity);
          AddScaled(glow, m.emission, m.opacity);
          nx += t.nx * m.opacity;
          ny += t.ny * m.opacity;
          rough += m.roughness * m.opacity;
          k += m.opacity;
        }
      }
      if (k <= 0.0f) continue;
      const float inv = 1.0f / k;
      const size_t p = static_cast<size_t>(y) * s.width + x;
      Cover(p, k / (kModelSamples * kModelSamples),
            LinearColor{base.r * inv, base.g * inv, base.b * inv}, nx * inv, ny * inv, rough * inv, top);
      if (light != nullptr) AddScaled((*light)[p], glow, 1.0f / (kModelSamples * kModelSamples));
    }
  }
}

void SceneRenderer::Bake(const Scene& s) {
  const size_t count = static_cast<size_t>(s.width) * s.height;
  surface_.assign(count, Surface{});
  emitters_.clear();
  for (const SceneModel& m : s.models) {
    if (m.behind) RasterModel(s, m);
  }
  for (size_t i = 0; i < s.elements.size(); ++i) RasterElement(s, static_cast<int>(i));
  for (const SceneModel& m : s.models) {
    if (!m.behind) RasterModel(s, m);
  }

  const int lw = (s.width + kLow - 1) / kLow, lh = (s.height + kLow - 1) / kLow;
  std::vector<LinearColor> irradiance, glare;
  if (!emitters_.empty()) {
    irradiance.assign(static_cast<size_t>(lw) * lh, LinearColor{});
    glare = irradiance;
  }
  for (const Emitters& e : emitters_) {
    std::vector<LinearColor> low(static_cast<size_t>(lw) * lh);
    for (int y = 0; y < s.height; ++y) {
      for (int x = 0; x < s.width; ++x) {
        const LinearColor& c = e.full[static_cast<size_t>(y) * s.width + x];
        if (c.r + c.g + c.b <= 0.0f) continue;
        AddScaled(low[static_cast<size_t>(y / kLow) * lw + x / kLow], c, 1.0f / (kLow * kLow));
      }
    }
    for (float k : kLambertSigma) {
      const auto b = Blurred(low, lw, lh, k * e.height / kLow);
      for (size_t i = 0; i < b.size(); ++i) AddScaled(irradiance[i], b[i], 0.25f);
    }
    if (s.glare > 0.0f) {
      const auto b = Blurred(low, lw, lh, kGlareSigma * e.height / kLow);
      for (size_t i = 0; i < b.size(); ++i) AddScaled(glare[i], b[i], s.glare);
    }
  }

  if (irradiance.empty()) irradiance.resize(1), glare.resize(1);
  LowRow irr_row(irradiance, emitters_.empty() ? 1 : lw, emitters_.empty() ? 1 : lh);
  LowRow glare_row(glare, emitters_.empty() ? 1 : lw, emitters_.empty() ? 1 : lh);
  steady_.assign(count, LinearColor{});
  for (int y = 0; y < s.height; ++y) {
    irr_row.Seek(y);
    glare_row.Seek(y);
    for (int x = 0; x < s.width; ++x) {
      const size_t p = static_cast<size_t>(y) * s.width + x;
      const Surface& f = surface_[p];
      if (f.alpha <= 0.0f) continue;
      LinearColor c{f.base.r * s.ambient.r, f.base.g * s.ambient.g, f.base.b * s.ambient.b};
      if (!emitters_.empty()) {
        const LinearColor e = irr_row.At(x);
        c.r += f.base.r * e.r;
        c.g += f.base.g * e.g;
        c.b += f.base.b * e.b;
        // 倾斜的边缘掠射反光，越光滑越明显
        const float rim = std::sqrt(f.nx * f.nx + f.ny * f.ny) * (f.alpha - f.roughness) * 0.3f;
        AddScaled(c, e, std::max(0.0f, rim));
        if (s.glare > 0.0f) AddScaled(c, glare_row.At(x), f.alpha);
        for (const Emitters& em : emitters_) AddScaled(c, em.full[p], 1.0f);
      }
      steady_[p] = c;
    }
  }
}

bool SceneRenderer::Render(const Scene& s, std::vector<uint8_t>& out) {
  if (s.width <= 0 || s.height <= 0 || s.width > kMaxSide || s.height > kMaxSide) return false;
  rebaked_ = !(valid_ && s.width == baked_.width && s.height == baked_.height &&
               s.glare == baked_.glare && Same(s.ambient, baked_.ambient) &&
               Same(s.elements, baked_.elements) && Same(s.models, baked_.models));
  if (rebaked_) {
    valid_ = false;
    Bake(s);
    baked_ = s;
    valid_ = true;
  }

  const size_t n_el = s.elements.size(), n_li = s.lights.size();
  std::vector<Shadow> shadows(n_el * n_li);
  float total = Luma(s.ambient);
  for (const SceneLight& l : s.lights) total += Luma(l.color);
  for (size_t i = 0; i < n_el; ++i) {
    for (size_t j = 0; j < n_li; ++j) shadows[i * n_li + j] = MakeShadow(s.elements[i], s.lights[j]);
  }

  std::vector<float> share(n_li);
  for (size_t j = 0; j < n_li; ++j) share[j] = total > 0.0f ? Luma(s.lights[j].color) / total : 0.0f;
  std::vector<int> casters;  // 有高度、会投影的形状
  for (size_t i = 0; i < n_el; ++i) {
    if (s.elements[i].elevation > 0.0f) casters.push_back(static_cast<int>(i));
  }

  const std::vector<float>& encode = EncodeTable();
  out.assign(static_cast<size_t>(s.width) * s.height * 4, 0);
  for (int y = 0; y < s.height; ++y) {
    for (int x = 0; x < s.width; ++x) {
      const size_t p = static_cast<size_t>(y) * s.width + x;
      const Surface& f = surface_[p];
      const float px = x + 0.5f, py = y + 0.5f;
      LinearColor c = steady_[p];
      float drop = 0.0f;  // 落在窗口背后的投影，只能以黑色加透明度表示

      float nx = 0.0f, ny = 0.0f, nz = 1.0f, a2 = 1.0f, inv_a = 0.0f;
      if (f.alpha > 0.0f) {
        inv_a = 1.0f / f.alpha;
        nx = f.nx * inv_a;
        ny = f.ny * inv_a;
        nz = std::sqrt(std::max(0.05f, 1.0f - nx * nx - ny * ny));
        const float r = std::max(0.08f, f.roughness * inv_a);
        a2 = r * r * r * r;
      }
      for (size_t j = 0; j < n_li; ++j) {
        const SceneLight& l = s.lights[j];
        float lit = 1.0f;
        float cast = 0.0f;
        for (int i : casters) {
          if (i <= f.top && f.alpha >= 1.0f) continue;
          const SceneElement& e = s.elements[static_cast<size_t>(i)];
          const float k = ShadowAt(e, shadows[static_cast<size_t>(i) * n_li + j], px, py) * e.material.opacity;
          if (i > f.top) lit = std::min(lit, 1.0f - k);
          cast = std::max(cast, k);
        }
        drop += cast * share[j];
        if (f.alpha <= 0.0f || lit <= 0.0f) continue;
        // 面光源取离该像素最近的一点作代表
        const float dx = std::clamp(px, l.position.x - l.half_w, l.position.x + l.half_w) - px;
        const float dy = std::clamp(py, l.position.y - l.half_h, l.position.y + l.half_h) - py;
        const float dz = std::max(1.0f, l.position.z);
        const float inv_r = 1.0f / std::sqrt(dx * dx + dy * dy + dz * dz);
        const float lx = dx * inv_r, ly = dy * inv_r, lz = dz * inv_r;
        const float nl = nx * lx + ny * ly + nz * lz;
        if (nl <= 0.0f) continue;
        const float inv_h = 1.0f / std::sqrt(lx * lx + ly * ly + (lz + 1.0f) * (lz + 1.0f));
        const float nh = Sat((nx * lx + ny * ly + nz * (lz + 1.0f)) * inv_h);
        const float q = nh * nh * (a2 - 1.0f) + 1.0f;
        const float g = 1.0f - Sat((lz + 1.0f) * inv_h);
        const float fresnel = 0.04f + 0.96f * g * g * g * g * g;
        const float e = nl * lz * lz * lit;
        const float spec = e * a2 / (q * q) * fresnel * 0.25f * f.alpha;
        c.r += l.color.r * (f.base.r * e + spec);
        c.g += l.color.g * (f.base.g * e + spec);
        c.b += l.color.b * (f.base.b * e + spec);
      }

      drop = Sat(drop) * (1.0f - f.alpha);
      const float alpha = f.alpha + drop;
      if (alpha <= 0.0f) continue;
      const float dither = Noise(x + 13, y + 5) * 0.5f;
      const float a8 = alpha >= 0.9995f ? 255.0f
                                        : std::floor(alpha * 255.0f + dither + 0.5f);
      uint8_t* o = &out[p * 4];
      const float rgb[3] = {c.b, c.g, c.r};
      for (int k = 0; k < 3 && f.alpha > 0.0f; ++k) {
        const float v = encode[static_cast<size_t>(ToneMap(rgb[k] * inv_a) * 4096.0f + 0.5f)];
        o[k] = static_cast<uint8_t>(std::min(v * f.alpha * 255.0f + dither + 0.5f, a8));  // 恒非负，截断即取整
      }
      o[3] = static_cast<uint8_t>(a8);
    }
  }
  return true;
}

}  // namespace suzu::render
