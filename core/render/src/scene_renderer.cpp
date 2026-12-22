#include "suzu/render/scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "simd4.h"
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

// 像素噪声，[-1, 1]。查表比逐像素算散列快，256 像素的周期在这种幅度下看不出来
constexpr int kNoiseSide = 256;
const std::vector<float>& NoiseTable() {
  static const std::vector<float> table = [] {
    std::vector<float> t(static_cast<size_t>(kNoiseSide) * kNoiseSide);
    for (size_t i = 0; i < t.size(); ++i) {
      uint32_t h = static_cast<uint32_t>(i % kNoiseSide) * 374761393u + static_cast<uint32_t>(i / kNoiseSide) * 668265263u;
      h = (h ^ (h >> 13)) * 1274126177u;
      h ^= h >> 16;
      t[i] = static_cast<float>(h & 0xFFFFu) / 32767.5f - 1.0f;
    }
    return t;
  }();
  return table;
}
const float* NoiseRow(int y) noexcept { return &NoiseTable()[static_cast<size_t>(y & (kNoiseSide - 1)) * kNoiseSide]; }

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

F4 ToneMap(F4 v) noexcept {
  constexpr float room = 1.0f - kShoulder;
  if (!AnyGt(v, kShoulder)) return Max(v, 0.0f);
  const F4 x = (v - kShoulder) / room;
  return SelectGt(v, kShoulder, F4(kShoulder) + F4(room) * x / (F4(1.0f) + x), Max(v, 0.0f));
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

void SceneRenderer::Surface::Reset(size_t count) {
  for (std::vector<float>* v : {&r, &g, &b, &nx, &ny, &rough, &alpha}) v->assign(count, 0.0f);
  nz.resize(count);
  inv_alpha.resize(count);
  top.assign(count, -1);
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
                          float rough, int top) noexcept {
  Surface& s = surface_;
  const size_t p = static_cast<size_t>(y) * stride_ + x;
  const float keep = 1.0f - k;
  s.r[p] = s.r[p] * keep + base.r * k;
  s.g[p] = s.g[p] * keep + base.g * k;
  s.b[p] = s.b[p] * keep + base.b * k;
  s.nx[p] = s.nx[p] * keep + nx * k;
  s.ny[p] = s.ny[p] * keep + ny * k;
  s.rough[p] = s.rough[p] * keep + rough * k;
  s.alpha[p] = s.alpha[p] * keep + k;
  if (k > 0.5f) s.top[p] = top;
  for (Emitter& e : emitters_) {
    if (!e.Contains(x, y)) continue;
    LinearColor& c = e.At(x, y);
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

  const int x0 = std::max(0, static_cast<int>(std::floor(e.rect.left - 1.0f)));
  const int y0 = std::max(0, static_cast<int>(std::floor(e.rect.top - 1.0f)));
  const int x1 = std::min(s.width, static_cast<int>(std::ceil(e.rect.right + 1.0f)));
  const int y1 = std::min(s.height, static_cast<int>(std::ceil(e.rect.bottom + 1.0f)));
  if (x1 <= x0 || y1 <= y0) return;
  Emitter* light = glows ? &AddEmitter(std::max(2.0f, m.thickness), x0, y0, x1, y1) : nullptr;

  // 避开圆角的中段，到边缘的距离与倒角只由所在行决定：整行算一次，直接铺满
  const float inset = std::max(bevel, std::clamp(e.corner, 0.0f, half_short)) + 1.0f;
  const bool flat = light == nullptr && emitters_.empty() && m.opacity >= 1.0f;
  const int fx0 = std::clamp(static_cast<int>(std::ceil(e.rect.left + inset)), x0, x1);
  const int fx1 = std::clamp(static_cast<int>(std::floor(e.rect.right - inset)), fx0, x1);
  const float normal_grain = m.grain * 0.05f, base_grain = m.grain * 0.06f;
  auto fill_flat = [&](int y, float row_ny, const float* n0, const float* n1) {
    const size_t row = static_cast<size_t>(y) * stride_;
    std::fill(&surface_.rough[row] + fx0, &surface_.rough[row] + fx1, m.roughness);
    std::fill(&surface_.alpha[row] + fx0, &surface_.alpha[row] + fx1, 1.0f);
    std::fill(&surface_.top[row] + fx0, &surface_.top[row] + fx1, index);
    for (int x = fx0; x < fx1;) {
      // 按噪声表的周期分段，段内连续，编译器可以向量化
      const int c0 = x & (kNoiseSide - 1), c1 = (x + 13) & (kNoiseSide - 1);
      const int n = std::min(fx1 - x, kNoiseSide - std::max(c0, c1));
      const float *a = n0 + c0, *b = n1 + c1;
      float *r = &surface_.r[row + x], *g = &surface_.g[row + x], *bl = &surface_.b[row + x];
      float *nx = &surface_.nx[row + x], *ny = &surface_.ny[row + x];
      for (int i = 0; i < n; ++i) r[i] = m.base.r * (1.0f + a[i] * base_grain);
      for (int i = 0; i < n; ++i) g[i] = m.base.g * (1.0f + a[i] * base_grain);
      for (int i = 0; i < n; ++i) bl[i] = m.base.b * (1.0f + a[i] * base_grain);
      for (int i = 0; i < n; ++i) nx[i] = a[i] * normal_grain;
      for (int i = 0; i < n; ++i) ny[i] = row_ny + b[i] * normal_grain;
      x += n;
    }
  };
  for (int y = y0; y < y1; ++y) {
    const float *n0 = NoiseRow(y), *n1 = NoiseRow(y + 71);
    const float to_top = y + 0.5f - e.rect.top, to_bottom = e.rect.bottom - (y + 0.5f);
    const float depth = std::min(to_top, to_bottom);
    const bool flat_row = flat && fx1 > fx0 && depth >= 0.5f;
    if (flat_row) {
      const float t = Sat(1.0f - depth / bevel);
      fill_flat(y, (to_top < to_bottom ? -0.75f : 0.75f) * t * t, n0, n1);
    }
    for (int x = x0; x < x1; ++x) {
      if (flat_row && x == fx0) x = fx1;
      if (x >= x1) break;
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
        const float n = n0[x & (kNoiseSide - 1)];
        nx += n * normal_grain;
        ny += n1[(x + 13) & (kNoiseSide - 1)] * normal_grain;
        const float g = 1.0f + n * base_grain;
        base = LinearColor{base.r * g, base.g * g, base.b * g};
      }
      Cover(x, y, k, base, nx, ny, m.roughness, index);
      // 中心的发光路径更长，略亮于边缘
      if (light != nullptr) AddScaled(light->At(x, y), m.emission, k * (0.7f + 0.3f * Sat(-d / half_short)));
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

  const bool glows = std::any_of(mesh.parts.begin(), mesh.parts.end(),
                                 [](const Mesh::Part& p) { return Luma(p.material.emission) > 0.0f; });
  Emitter* light = glows ? &AddEmitter(std::max(2.0f, model.radius), x0, y0, x1, y1) : nullptr;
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
      Cover(x, y, k / (kModelSamples * kModelSamples),
            LinearColor{base.r * inv, base.g * inv, base.b * inv}, nx * inv, ny * inv, rough * inv, top);
      if (light != nullptr) AddScaled(light->At(x, y), glow, 1.0f / (kModelSamples * kModelSamples));
    }
  }
}

void SceneRenderer::Bake(const Scene& s) {
  stride_ = (s.width + 3) / 4 * 4;
  surface_.Reset(static_cast<size_t>(stride_) * s.height);
  emitters_.clear();
  for (const SceneModel& m : s.models) {
    if (m.behind) RasterModel(s, m);
  }
  for (size_t i = 0; i < s.elements.size(); ++i) RasterElement(s, static_cast<int>(i));
  for (const SceneModel& m : s.models) {
    if (!m.behind) RasterModel(s, m);
  }
  Resolve(s);
}

// 把自发光扩散到周围，并算好与灯光无关的部分
void SceneRenderer::Resolve(const Scene& s) {
  const int lw = (s.width + kLow - 1) / kLow, lh = (s.height + kLow - 1) / kLow;
  std::vector<LinearColor> irradiance, glare;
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

  const size_t count = surface_.r.size();
  steady_r_.resize(count);
  steady_g_.resize(count);
  steady_b_.resize(count);
  Surface& f = surface_;
  const F4 amb_r = s.ambient.r, amb_g = s.ambient.g, amb_b = s.ambient.b;
  for (size_t p = 0; p < count; p += 4) {
    (F4::Load(&f.r[p]) * amb_r).Store(&steady_r_[p]);
    (F4::Load(&f.g[p]) * amb_g).Store(&steady_g_[p]);
    (F4::Load(&f.b[p]) * amb_b).Store(&steady_b_[p]);
  }

  if (reach_x1 > reach_x0) {
    LowRow irr_row(irradiance, lw, lh), glare_row(glare, lw, lh);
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
  for (size_t p = 0; p < count; p += 4) {
    const F4 a = F4::Load(&f.alpha[p]);
    const F4 inv = SelectGt(a, 0.0f, F4(1.0f) / Max(a, 1e-6f), 0.0f);
    const F4 nx = F4::Load(&f.nx[p]) * inv, ny = F4::Load(&f.ny[p]) * inv;
    const F4 rough = Max(F4::Load(&f.rough[p]) * inv, 0.08f);
    inv.Store(&f.inv_alpha[p]);
    nx.Store(&f.nx[p]);
    ny.Store(&f.ny[p]);
    Sqrt(Max(F4(1.0f) - nx * nx - ny * ny, 0.05f)).Store(&f.nz[p]);
    (rough * rough * rough * rough).Store(&f.rough[p]);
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

  const size_t n_li = s.lights.size();
  float total = Luma(s.ambient);
  for (const SceneLight& l : s.lights) total += Luma(l.color);

  const Surface& f = surface_;
  const std::vector<float>& encode = EncodeTable();
  const size_t stride = static_cast<size_t>(stride_);
  std::vector<float> lit(stride * std::max<size_t>(1, n_li)), cast(stride), drop(stride);
  out.assign(static_cast<size_t>(s.width) * s.height * 4, 0);
  for (int y = 0; y < s.height; ++y) {
    const size_t row = static_cast<size_t>(y) * stride;
    const float py = y + 0.5f;

    // 投影：lit 是形状落在下层表面上的遮挡；drop 是落在窗口背后的，只能以黑色加透明度表示
    std::fill(drop.begin(), drop.end(), 0.0f);
    std::fill(lit.begin(), lit.end(), 1.0f);
    for (size_t j = 0; j < n_li; ++j) {
      bool any = false;
      for (size_t i = 0; i < s.elements.size(); ++i) {
        const SceneElement& e = s.elements[i];
        if (e.elevation <= 0.0f) continue;
        const Shadow sh = MakeShadow(e, s.lights[j]);
        if (py < sh.bounds.top || py > sh.bounds.bottom) continue;
        if (!any) std::fill(cast.begin(), cast.end(), 0.0f);
        any = true;
        const int x0 = std::max(0, static_cast<int>(sh.bounds.left));
        const int x1 = std::min(s.width, static_cast<int>(sh.bounds.right) + 1);
        for (int x = x0; x < x1; ++x) {
          const bool above = static_cast<int>(i) > f.top[row + x];
          if (!above && f.alpha[row + x] >= 1.0f) continue;
          const float k = ShadowAt(e, sh, x + 0.5f, py) * e.material.opacity;
          if (above) lit[j * stride + x] = std::min(lit[j * stride + x], 1.0f - k);
          cast[static_cast<size_t>(x)] = std::max(cast[static_cast<size_t>(x)], k);
        }
      }
      if (!any || total <= 0.0f) continue;
      const float share = Luma(s.lights[j].color) / total;
      for (size_t x = 0; x < stride; ++x) drop[x] += cast[x] * share;
    }

    const float* dither_row = NoiseRow(y + 5);
    for (int x = 0; x < s.width; x += 4) {
      const size_t p = row + x;
      const F4 alpha = F4::Load(&f.alpha[p]);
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

      const float* noise = &dither_row[(x + 12) & (kNoiseSide - 1)];
      const F4 bias = F4::Load(noise) * 0.5f + 0.5f;
      const F4 cover = alpha + Min(F4::Load(&drop[static_cast<size_t>(x)]), 1.0f) * (F4(1.0f) - alpha);
      const F4 a8 = SelectGt(cover, 0.9995f, 255.0f, SelectGt(cover, 0.0f, cover * 255.0f + bias, 0.0f));
      const F4 inv = F4::Load(&f.inv_alpha[p]), scale = alpha * 255.0f;
      auto channel = [&](F4 c, int32_t* to) {
        int32_t code[4];
        (ToneMap(c * inv) * 4096.0f + 0.5f).StoreInt(code);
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
  return true;
}

}  // namespace suzu::render
