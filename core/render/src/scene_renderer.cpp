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
// 网格每轴超采样数：模型合计占的像素多时少取几个，免得每帧太久
constexpr int kModelSamples = 3;
constexpr float kFineModelPixels = 200e3f, kFairModelPixels = 600e3f;
// 一帧里所有光环加起来最多算多少次像素距离，超出时收窄柔光
constexpr float kRingBudget = 16e6f;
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

// 像素噪声，[-1, 1)。查表比逐像素算散列快，256 像素的周期在这种幅度下看不出来
constexpr int kNoiseSide = 256;
const std::vector<float>& NoiseTable() {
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

// 金属的底色随高度变化：t 从上到下 0 到 1，streak 为这一行的拉丝噪声。
// 深色也要看得出反光，所以除了按比例变化，还按底色的色相加一点亮度
LinearColor Metal(const LinearColor& c, float metal, float t, float streak) noexcept {
  const float sky = 0.5f + 0.5f * std::cos(3.14159265f * Sat(t));
  const float mul = 1.0f + metal * (0.7f * sky - 0.35f + 0.08f * streak);
  const float add = metal * (0.045f * sky + 0.006f * (1.0f + streak)) / std::max({c.r, c.g, c.b, 1e-3f});
  return LinearColor{c.r * (mul + add), c.g * (mul + add), c.b * (mul + add)};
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

// 没有灯时的投影：正上方偏后的一大片柔光
constexpr float kSkySlope = 0.3f, kSkySoftness = 1.0f, kSkyShare = 0.3f;

// light 为空表示没有灯
Shadow MakeShadow(const SceneElement& e, const SceneLight* light) noexcept {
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
F4 ShadowAt(const SceneElement& e, const Shadow& s, F4 px, float py) noexcept {
  const float hw = e.rect.Width() * 0.5f, hh = e.rect.Height() * 0.5f;
  const float c = std::clamp(e.corner, 0.0f, std::min(hw, hh));
  const F4 ax = Abs(px - (s.dx + e.rect.left + hw));
  const float ay = std::fabs(py - s.dy - (e.rect.top + hh));
  F4 d = 0.0f;
  if (e.shape == ShapeKind::kChamferRect) {
    d = Max(Max(ax - hw, ay - hh), (ax + (ay - (hw + hh - c))) * 0.70710678f);
  } else {
    const F4 qx = ax - (hw - c);
    const float qy = ay - (hh - c), oy = std::max(qy, 0.0f);
    const F4 ox = Max(qx, 0.0f);
    d = Sqrt(ox * ox + oy * oy) + Min(Max(qx, qy), 0.0f) - c;
  }
  const F4 t = Clamp(F4(0.5f) - d / (4.0f * s.sigma), 0.0f, 1.0f);
  return t * t * (F4(3.0f) - t * 2.0f);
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
  return a.gradient == b.gradient && a.gradient_angle == b.gradient_angle && Same(a.base_end, b.base_end) &&
         Same(a.emission_end, b.emission_end) && a.dot_spacing == b.dot_spacing && a.dot_radius == b.dot_radius &&
         a.dot_strength == b.dot_strength && Same(a.base, b.base) && a.opacity == b.opacity && a.roughness == b.roughness &&
         Same(a.emission, b.emission) && a.thickness == b.thickness && a.grain == b.grain && a.metal == b.metal;
}
bool Same(const SceneElement& a, const SceneElement& b) noexcept {
  return a.shape == b.shape && a.rect.left == b.rect.left && a.rect.top == b.rect.top &&
         a.rect.right == b.rect.right && a.rect.bottom == b.rect.bottom && a.corner == b.corner &&
         Same(a.material, b.material);
}
bool Same(const SceneModel& a, const SceneModel& b) noexcept {
  return a.mesh == b.mesh && a.x == b.x && a.y == b.y && a.radius == b.radius &&
         a.rotation.x == b.rotation.x && a.rotation.y == b.rotation.y &&
         a.rotation.z == b.rotation.z;
}
bool Same(const SceneHalo& a, const SceneHalo& b) noexcept {
  return a.x == b.x && a.y == b.y && a.rx == b.rx && a.ry == b.ry && a.opacity == b.opacity &&
         a.color.r == b.color.r && a.color.g == b.color.g && a.color.b == b.color.b;
}
template <class T>
bool Same(const std::vector<T>& a, const std::vector<T>& b) noexcept {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](const T& x, const T& y) { return Same(x, y); });
}

bool Glows(const SceneModel& m) noexcept {
  return m.mesh != nullptr && std::any_of(m.mesh->parts.begin(), m.mesh->parts.end(), [](const Mesh::Part& p) {
           return Luma(p.material.emission) > 0.0f;
         });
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
LinearColor Mix(const LinearColor& a, const LinearColor& b, float t) noexcept {
  return LinearColor{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

// 叠加层直接在 8 位输出上按显示空间混合，与平台后端画文字的方式一致。bias 为 [0, 1) 抖动
void BlendOver(uint8_t* o, const Rgba& c, float k, float bias) noexcept {
  const float keep = 1.0f - k, a = k * 255.0f;
  o[0] = static_cast<uint8_t>(std::min(255.0f, o[0] * keep + c.b * k + bias));
  o[1] = static_cast<uint8_t>(std::min(255.0f, o[1] * keep + c.g * k + bias));
  o[2] = static_cast<uint8_t>(std::min(255.0f, o[2] * keep + c.r * k + bias));
  o[3] = static_cast<uint8_t>(std::min(255.0f, o[3] * keep + a + bias));
  for (int i = 0; i < 3; ++i) o[i] = std::min(o[i], o[3]);
}
void BlendUnder(uint8_t* o, const Rgba& c, float k, float bias) noexcept {
  const float room = (255 - o[3]) / 255.0f * k;
  if (room <= 0.0f) return;
  o[3] = static_cast<uint8_t>(std::min(255.0f, o[3] + room * 255.0f + bias));
  o[0] = static_cast<uint8_t>(std::min<float>(o[3], o[0] + c.b * room + bias));
  o[1] = static_cast<uint8_t>(std::min<float>(o[3], o[1] + c.g * room + bias));
  o[2] = static_cast<uint8_t>(std::min<float>(o[3], o[2] + c.r * room + bias));
}

// 画在两层表面之间：below 是这个像素里位于它下面的表面还露出的比例。
// 为 0 时等于垫在后面，等于 o 的不透明度时等于盖在上面
void BlendBetween(uint8_t* o, const Rgba& c, float k, float below, float bias) noexcept {
  const float t = o[3] / 255.0f, b = std::clamp(below, 0.0f, t);
  const float keep = t > 0.0f ? 1.0f - k * b / t : 1.0f, room = (1.0f - t + b) * k;
  if (room <= 0.0f) return;
  o[3] = static_cast<uint8_t>(std::min(255.0f, o[3] * keep + room * 255.0f + bias));
  o[0] = static_cast<uint8_t>(std::min<float>(o[3], o[0] * keep + c.b * room + bias));
  o[1] = static_cast<uint8_t>(std::min<float>(o[3], o[1] * keep + c.g * room + bias));
  o[2] = static_cast<uint8_t>(std::min<float>(o[3], o[2] * keep + c.r * room + bias));
}

Vec3 Rotate(Vec3 v, const Vec3& cs_x, const Vec3& cs_y, const Vec3& cs_z) noexcept {
  v = Vec3{v.x, v.y * cs_x.x - v.z * cs_x.y, v.y * cs_x.y + v.z * cs_x.x};
  v = Vec3{v.x * cs_y.x + v.z * cs_y.y, v.y, -v.x * cs_y.y + v.z * cs_y.x};
  return Vec3{v.x * cs_z.x - v.y * cs_z.y, v.x * cs_z.y + v.y * cs_z.x, v.z};
}

// 光环每一段怎么走：步长随线的粗细放宽，但折线偏离圆弧不超过 0.1 像素
struct RingSteps {
  int per_segment = 1;  // 每段弧分成几步
  int drawn = 1;        // 实际画几步：一段长过相邻两段的间隔时，后面的部分被下一段盖住，不必画
};
RingSteps PlanRing(const SceneRing& r, float glow) noexcept {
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
float RingWork(const SceneRing& r, float glow) noexcept {
  const float pad = 2.0f * (r.width * 0.5f + 0.5f + glow) + 1.0f;
  const RingSteps steps = PlanRing(r, glow);
  const float reach = r.radial > 0.0f ? r.radial : r.arc * std::max(r.rx, r.ry) / static_cast<float>(steps.per_segment);
  const float strokes = static_cast<float>(r.count) * static_cast<float>(r.radial > 0.0f ? 1 : steps.drawn);
  return strokes * (pad + reach) * (pad + reach);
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
  float m = lights.empty() ? e.elevation * kSkySlope + 2.0f * std::max(0.5f, e.elevation * kSkySoftness) : 0.0f;
  for (const SceneLight& l : lights) {
    m = std::max(m, e.elevation * kMaxSlope + 2.0f * std::max(0.5f, e.elevation * ShadowSoftness(l)));
  }
  return e.elevation > 0.0f ? std::ceil(m) : 0.0f;
}

void SceneRingExtent(const SceneRing& r, float& half_w, float& half_h) noexcept {
  const float c = std::cos(r.tilt), s = std::sin(r.tilt);
  const float pad = std::max(r.width, r.radial) * 0.5f + r.glow + 1.0f;
  half_w = std::sqrt(r.rx * c * r.rx * c + r.ry * s * r.ry * s) + pad;
  half_h = std::sqrt(r.rx * s * r.rx * s + r.ry * c * r.ry * c) + pad;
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
                          float rough, int top, bool on_top) noexcept {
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
  if (on_top) s.top[p] = top;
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
  const bool glows = Luma(m.emission) > 0.0f || (m.gradient && Luma(m.emission_end) > 0.0f);
  const Ramp ramp(e.rect, m.gradient_angle);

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
  std::vector<float> mix(m.gradient && flat ? static_cast<size_t>(x1 - x0) : 0);
  LinearColor from = m.base, to_end = m.base_end;  // 这一行的底色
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
      if (m.gradient) {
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
    if (m.metal > 0.0f) {
      const float t = to_top / e.rect.Height(), streak = n1[7];
      from = Metal(m.base, m.metal, t, streak);
      to_end = Metal(m.base_end, m.metal, t, streak);
    }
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
      const float shape = Sat(0.5f - d), k = shape * m.opacity;
      if (k <= 0.0f) continue;
      float nx = 0.0f, ny = 0.0f;
      if (d > -bevel) {
        const float t = Sat(1.0f + d / bevel);
        const float tilt = 0.75f * t * t;
        nx = (ShapeDistance(e, px + 0.5f, py) - ShapeDistance(e, px - 0.5f, py)) * tilt;
        ny = (ShapeDistance(e, px, py + 0.5f) - ShapeDistance(e, px, py - 0.5f)) * tilt;
      }
      const float at = m.gradient ? ramp.At(px, py) : 0.0f;
      LinearColor base = m.gradient ? Mix(from, to_end, at) : from;
      if (m.grain > 0.0f) {
        const float n = n0[x & (kNoiseSide - 1)];
        nx += n * normal_grain;
        ny += n1[(x + 13) & (kNoiseSide - 1)] * normal_grain;
        const float g = 1.0f + n * base_grain;
        base = LinearColor{base.r * g, base.g * g, base.b * g};
      }
      // 谁在最上面只看形状盖住多少，与材质透明多少无关：半透明的底板也不该被自己的投影压暗
      Cover(x, y, k, base, nx, ny, m.roughness, index, shape > 0.5f);
      // 中心的发光路径更长，略亮于边缘
      if (light != nullptr) {
        AddScaled(light->At(x, y), m.gradient ? Mix(m.emission, m.emission_end, at) : m.emission,
                  k * (0.7f + 0.3f * Sat(-d / half_short)));
      }
    }
  }

  if (m.dot_spacing < 2.0f || m.dot_strength <= 0.0f) return;
  const float r = m.dot_radius + 0.5f;
  for (float cy = e.rect.top + m.dot_spacing * 0.5f; cy < e.rect.bottom; cy += m.dot_spacing) {
    for (float cx = e.rect.left + m.dot_spacing * 0.5f; cx < e.rect.right; cx += m.dot_spacing) {
      for (int y = std::max(y0, static_cast<int>(cy - r)); y < std::min(y1, static_cast<int>(cy + r) + 1); ++y) {
        for (int x = std::max(x0, static_cast<int>(cx - r)); x < std::min(x1, static_cast<int>(cx + r) + 1); ++x) {
          const size_t p = static_cast<size_t>(y) * stride_ + x;
          if (surface_.top[p] != index) continue;
          const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
          const float add = Sat(r - std::sqrt(dx * dx + dy * dy)) * m.dot_strength * surface_.alpha[p];
          surface_.r[p] += add, surface_.g[p] += add, surface_.b[p] += add;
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
    pos[i] = Vec3{(model.x + v.x * model.radius - x0) * samples,
                  (model.y - v.y * model.radius - y0) * samples, v.z};
  }
  for (size_t i = 0; i < nrm.size(); ++i) nrm[i] = Rotate(mesh.normals[i], rx, ry, rz);

  struct Sample {
    float z = -1e9f, nx = 0.0f, ny = 0.0f;
    int part = -1;
  };
  const int tw = (x1 - x0) * samples, th = (y1 - y0) * samples;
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
          t = Sample{z, n.x * inv, -n.y * inv, static_cast<int>(pi)};
        }
      }
    }
  }

  const bool glows = std::any_of(mesh.parts.begin(), mesh.parts.end(),
                                 [](const Mesh::Part& p) { return Luma(p.material.emission) > 0.0f; });
  Emitter* light = glows ? &AddEmitter(std::max(2.0f, model.radius), x0, y0, x1, y1) : nullptr;
  const int top = model.z < 0.0f ? -1 : static_cast<int>(s.elements.size());
  ModelCover& covered = model_cover_[static_cast<size_t>(index)];
  covered = ModelCover{Box{x0, y0, x1, y1}, std::vector<float>(static_cast<size_t>(x1 - x0) * (y1 - y0), 0.0f)};
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      LinearColor base{}, glow{};
      float nx = 0.0f, ny = 0.0f, rough = 0.0f, k = 0.0f;
      int hits = 0;
      for (int sy = 0; sy < samples; ++sy) {
        for (int sx = 0; sx < samples; ++sx) {
          const Sample& t = tile[static_cast<size_t>((y - y0) * samples + sy) * tw +
                                 (x - x0) * samples + sx];
          if (t.part < 0) continue;
          const SurfaceMaterial& m = mesh.parts[static_cast<size_t>(t.part)].material;
          AddScaled(base, m.base, m.opacity);
          AddScaled(glow, m.emission, m.opacity);
          nx += t.nx * m.opacity;
          ny += t.ny * m.opacity;
          rough += m.roughness * m.opacity;
          k += m.opacity;
          ++hits;
        }
      }
      if (k <= 0.0f) continue;
      const float inv = 1.0f / k;
      const float cover = k / static_cast<float>(samples * samples);
      covered.k[static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0)] = cover;
      Cover(x, y, cover, LinearColor{base.r * inv, base.g * inv, base.b * inv}, nx * inv, ny * inv, rough * inv, top,
            hits * 2 > samples * samples);
      if (light != nullptr) AddScaled(light->At(x, y), glow, 1.0f / static_cast<float>(samples * samples));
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
  surface_.Reset(static_cast<size_t>(stride_) * s.height);
  emitters_.clear();
  model_cover_.assign(s.models.size(), ModelCover{});
  for (int i : order_.models) {
    if (order_.behind[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  for (size_t i = 0; i < s.elements.size(); ++i) RasterElement(s, static_cast<int>(i));
  for (int i : order_.models) {
    if (!order_.behind[static_cast<size_t>(i)] && !order_.separate[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  Spread(s);
  SaveBehindModels(s);
  for (int i : order_.models) {
    if (order_.separate[static_cast<size_t>(i)]) RasterModel(s, i);
  }
  Resolve(s, Box{0, 0, stride_, s.height});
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
    for (const std::vector<float>* v : {&surface_.r, &surface_.g, &surface_.b, &surface_.nx, &surface_.ny,
                                        &surface_.rough, &surface_.alpha}) {
      under_surface_.insert(under_surface_.end(), v->begin() + row + under_.x0, v->begin() + row + under_.x1);
    }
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
    for (std::vector<float>* v : {&surface_.r, &surface_.g, &surface_.b, &surface_.nx, &surface_.ny, &surface_.rough,
                                  &surface_.alpha}) {
      std::copy_n(under_surface_.begin() + at, n, v->begin() + row);
      at += n;
    }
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
      (F4::Load(&f.r[p]) * amb_r).Store(&steady_r_[p]);
      (F4::Load(&f.g[p]) * amb_g).Store(&steady_g_[p]);
      (F4::Load(&f.b[p]) * amb_b).Store(&steady_b_[p]);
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
      Sqrt(Max(F4(1.0f) - nx * nx - ny * ny, 0.05f)).Store(&f.nz[p]);
      (rough * rough * rough * rough).Store(&f.rough[p]);
    }
  }
}

void SceneRenderer::DrawOutline(const Scene& s, int index, std::vector<uint8_t>& out) const {
  const SceneElement& e = s.elements[static_cast<size_t>(index)];
  const SceneOutline& o = e.outline;
  if (o.count <= 0 || o.opacity <= 0.0f || e.rect.Empty() || !(o.segmented ? o.stroke.Visible() : o.width > 0.0f)) return;
  const Ramp ramp(e.rect, o.angle);
  auto paint = [&](int x, int y, float px, float py, float k, float noise) {
    const float at = ramp.At(px, py) * static_cast<float>(o.count - 1);
    const int i = std::min(static_cast<int>(at), std::max(0, o.count - 2)), j = std::min(i + 1, o.count - 1);
    const float t = at - i;
    const Rgba &a = o.colors[static_cast<size_t>(i)], &b = o.colors[static_cast<size_t>(j)];
    auto lerp = [t](uint8_t u, uint8_t v) { return static_cast<uint8_t>(u + (v - u) * t + 0.5f); };
    BlendOver(&out[(static_cast<size_t>(y) * s.width + x) * 4], Rgba{lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), 255}, k,
              noise * 0.4f + 0.5f);
  };
  if (o.segmented) {
    const int left = std::max(0, static_cast<int>(std::floor(e.rect.left))), right = std::min(s.width, static_cast<int>(std::ceil(e.rect.right)));
    const int top = std::max(0, static_cast<int>(std::floor(e.rect.top))), bottom = std::min(s.height, static_cast<int>(std::ceil(e.rect.bottom)));
    std::vector<float> cover;
    RasterizeLoops(BuildSegmentedStroke(e.rect, e.corner, e.shape == ShapeKind::kChamferRect, o.stroke), left, top, right - left, bottom - top, cover);
    for (int y = top; y < bottom && right > left; ++y) {
      const float* noise = NoiseRow(y + 41);
      const float* row = &cover[static_cast<size_t>(y - top) * static_cast<size_t>(right - left)];
      for (int x = left; x < right; ++x) {
        const float k = row[x - left] * o.opacity;
        if (k <= 0.002f || surface_.top[static_cast<size_t>(y) * stride_ + x] > index) continue;
        paint(x, y, x + 0.5f, y + 0.5f, k, noise[x & (kNoiseSide - 1)]);
      }
    }
    return;
  }
  // 只走边缘一圈，跳过形状内部
  const float half_short = std::min(e.rect.Width(), e.rect.Height()) * 0.5f;
  const float corner = std::clamp(e.corner, 0.0f, half_short) + o.width + 1.0f;
  const int x0 = std::max(0, static_cast<int>(e.rect.left - 1.0f)), x1 = std::min(s.width, static_cast<int>(e.rect.right) + 2);
  const int y0 = std::max(0, static_cast<int>(e.rect.top - 1.0f)), y1 = std::min(s.height, static_cast<int>(e.rect.bottom) + 2);
  for (int y = y0; y < y1; ++y) {
    const float py = y + 0.5f, depth = std::min(py - e.rect.top, e.rect.bottom - py);
    const float side = depth < o.width + 1.0f ? e.rect.Width() : depth < corner ? corner : o.width + 1.0f;
    const int left_end = std::min(x1, static_cast<int>(e.rect.left + side) + 1);
    const int right_begin = std::max(left_end, static_cast<int>(e.rect.right - side));
    const float* noise = NoiseRow(y + 41);
    for (int x = x0; x < x1; ++x) {
      if (x == left_end) x = right_begin;
      if (x >= x1) break;
      if (surface_.top[static_cast<size_t>(y) * stride_ + x] > index) continue;  // 被更上层的形状或模型挡住
      const float px = x + 0.5f, d = ShapeDistance(e, px, py);
      const float k = (Sat(0.5f - d) - Sat(0.5f - d - o.width)) * o.opacity;
      if (k <= 0.0f) continue;
      paint(x, y, px, py, k, noise[x & (kNoiseSide - 1)]);
    }
  }
}

void SceneRenderer::Blend(const Overlay& how, size_t at, uint8_t* o, const Rgba& c, float k, float bias) noexcept {
  if (how.show != nullptr) {
    BlendBetween(o, c, k, how.show[at] * how.through[at], bias);
  } else if (how.under) {
    BlendUnder(o, c, k, bias);
  } else if (how.hide != nullptr && how.hide[at] > 0.0f) {
    BlendBetween(o, c, k, o[3] / 255.0f - how.hide[at], bias);
  } else {
    BlendOver(o, c, k, bias);
  }
  if (how.through != nullptr) how.through[at] *= 1.0f - k;
}

void SceneRenderer::DrawHalo(const SceneHalo& h, int w, int ht, const Overlay& how, std::vector<uint8_t>& out) {
  if (!(h.rx > 0.0f) || !(h.ry > 0.0f) || h.opacity <= 0.0f) return;
  const int y0 = std::max(0, static_cast<int>(h.y - h.ry)), y1 = std::min(ht, static_cast<int>(h.y + h.ry) + 1);
  for (int y = y0; y < y1; ++y) {
    const float v = (y + 0.5f - h.y) / h.ry, v2 = v * v;
    if (v2 >= 1.0f) continue;
    const float half = h.rx * std::sqrt(1.0f - v2);
    const int x0 = std::max(0, static_cast<int>(h.x - half)), x1 = std::min(w, static_cast<int>(h.x + half) + 1);
    const float* noise = NoiseRow(y + 23);
    for (int x = x0; x < x1; ++x) {
      const float u = (x + 0.5f - h.x) / h.rx, d = u * u + v2;
      if (d >= 1.0f) continue;
      const float k = (1.0f - std::sqrt(d)) * h.opacity;
      const float bias = noise[x & (kNoiseSide - 1)] * 0.4f + 0.5f;
      const size_t at = static_cast<size_t>(y) * w + x;
      Blend(how, at, &out[at * 4], h.color, k, bias);
    }
  }
}

// 深度为 depth 的光环或光斑是不是夹在模型之间。是的话写出每个像素的比例：
// 在前面时为被更靠前的模型挡住的部分，在后面时为更靠后的模型露出来的部分
bool SceneRenderer::Mixed(const Scene& s, float depth, std::vector<float>& mask) const {
  const bool under = depth < 0.0f;
  auto beyond = [&](size_t i) { return under ? s.models[i].z < depth : s.models[i].z >= depth; };
  bool any = false;
  for (size_t i = 0; i < s.models.size(); ++i) any = any || (beyond(i) && !model_cover_[i].k.empty());
  if (!any) return false;
  const size_t w = static_cast<size_t>(s.width);
  mask.assign(w * s.height, 0.0f);
  auto each = [&](size_t i, auto&& f) {
    const ModelCover& c = model_cover_[i];
    size_t at = 0;
    for (int y = c.k.empty() ? c.box.y1 : c.box.y0; y < c.box.y1; ++y) {
      for (int x = c.box.x0; x < c.box.x1; ++x, ++at) f(x, y, mask[static_cast<size_t>(y) * w + x], c.k[at]);
    }
  };
  for (size_t i = 0; i < s.models.size(); ++i) {
    if (beyond(i)) each(i, [](int, int, float& to, float k) { to += (1.0f - to) * k; });
  }
  if (!under) return true;
  for (size_t i = 0; i < s.models.size(); ++i) {
    if (!beyond(i)) each(i, [](int, int, float& to, float k) { to *= 1.0f - k; });
  }
  // 候选框自己挡住的部分。只算模型的范围；几个模型重叠时不能重复算
  std::vector<char> done(mask.size(), 0);
  for (size_t i = 0; i < s.models.size(); ++i) {
    if (!beyond(i)) continue;
    each(i, [&](int x, int y, float& to, float) {
      char& seen = done[static_cast<size_t>(y) * w + x];
      if (seen || to <= 0.0f) return;
      seen = 1;
      for (const SceneElement& e : s.elements) {
        if (!e.rect.Empty()) to *= 1.0f - Sat(0.5f - ShapeDistance(e, x + 0.5f, y + 0.5f)) * e.material.opacity;
      }
    });
  }
  return true;
}

// 光环和光斑：候选框后面的由近及远垫进去，前面的由远及近盖上来
void SceneRenderer::DrawOverlays(const Scene& s, float glow, std::vector<uint8_t>& out) {
  struct Item {
    float depth = 0.0f;
    const SceneHalo* halo = nullptr;
    const SceneRing* ring = nullptr;
    bool front = false;  // 光环的前半圈
  };
  // 深度相同时光斑在光环后面，不动的光斑在会动的后面
  std::vector<Item> items;
  for (const bool moving : {false, true}) {
    for (const SceneHalo& h : s.halos) {
      if (h.moving == moving) items.push_back(Item{h.z, &h});
    }
  }
  for (const SceneRing& r : s.rings) {
    items.push_back(Item{r.z - kRingReach, nullptr, &r, false});
    items.push_back(Item{r.z + kRingReach, nullptr, &r, true});
  }
  std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.depth < b.depth; });
  const size_t split = static_cast<size_t>(std::find_if(items.begin(), items.end(), [](const Item& i) { return i.depth >= 0.0f; }) - items.begin());

  std::vector<float> mask, through;
  const auto deepest = [&](float depth) {
    return std::any_of(s.models.begin(), s.models.end(), [&](const SceneModel& m) { return m.z < depth; });
  };
  // 最后面那些不动的光斑合成一层留着用
  size_t still = 0;
  while (still < split && items[still].halo != nullptr && !items[still].halo->moving && !deepest(items[still].depth)) ++still;
  if (split > still && deepest(items[split - 1].depth)) through.assign(static_cast<size_t>(s.width) * s.height, 1.0f);

  auto draw = [&](const Item& i, const Overlay& how) {
    if (i.halo != nullptr) DrawHalo(*i.halo, s.width, s.height, how, out);
    else DrawRing(s, *i.ring, i.ring->glow * glow, i.front, how, out);
  };
  for (size_t i = split; i-- > still;) {
    const bool mixed = Mixed(s, items[i].depth, mask);
    draw(items[i], Overlay{true, nullptr, mixed ? mask.data() : nullptr, through.empty() ? nullptr : through.data()});
  }
  if (still > 0) {
    std::vector<SceneHalo> key;
    for (size_t i = 0; i < still; ++i) key.push_back(*items[i].halo);
    if (halo_layer_.size() != out.size() || rebaked_ || !Same(key, halo_key_)) {
      halo_layer_.assign(out.size(), 0);
      for (const SceneHalo& h : key) DrawHalo(h, s.width, s.height, Overlay{}, halo_layer_);
      halo_key_ = key;
    }
    uint8_t* o = out.data();
    const uint8_t* b = halo_layer_.data();
    for (size_t i = 0; i < out.size(); i += 4) {
      const uint32_t room = 255u - o[i + 3];
      if (room == 0 || b[i + 3] == 0) continue;
      for (size_t c = 0; c < 4; ++c) o[i + c] = static_cast<uint8_t>(o[i + c] + (b[i + c] * room + 127u) / 255u);
    }
  }
  for (size_t i = split; i < items.size(); ++i) {
    draw(items[i], Overlay{false, Mixed(s, items[i].depth, mask) ? mask.data() : nullptr});
  }
}

void SceneRenderer::DrawRing(const Scene& s, const SceneRing& r, float glow, bool front, const Overlay& how, std::vector<uint8_t>& out) {
  const float opacity = front ? r.front : r.back;
  if (!(r.rx > 0.0f) || !(r.ry > 0.0f) || r.count <= 0 || opacity <= 0.0f) return;
  const int stride = (s.width + 3) / 4 * 4;
  coverage_.resize(static_cast<size_t>(stride) * s.height, 0.0f);
  spans_.assign(static_cast<size_t>(s.height), {stride, 0});
  int top = s.height, bottom = 0;
  const float ct = std::cos(r.tilt), st = std::sin(r.tilt);
  auto place = [&](float lx, float ly) { return Vec3{r.x + lx * ct - ly * st, r.y + lx * st + ly * ct, 0.0f}; };
  // 各段在接头处重叠，取最大值而不是相加，否则接头会变亮
  auto stroke = [&](const Vec3& a, const Vec3& b, float half, float k) {
    const float pad = half + 0.5f + glow;
    const int x0 = std::max(0, static_cast<int>(std::min(a.x, b.x) - pad)) / 4 * 4, x1 = std::min(s.width, static_cast<int>(std::max(a.x, b.x) + pad) + 1);
    const int y0 = std::max(0, static_cast<int>(std::min(a.y, b.y) - pad)), y1 = std::min(s.height, static_cast<int>(std::max(a.y, b.y) + pad) + 1);
    if (x1 <= x0 || y1 <= y0) return;
    const float ux = b.x - a.x, uy = b.y - a.y, len2 = std::max(1e-6f, ux * ux + uy * uy);
    // 细于一个像素时按宽度减淡
    const float core = k * std::min(1.0f, half * 2.0f);
    const float reach = std::max(half, 0.5f);
    const float along_x = ux / len2, along_y = uy / len2, limit = reach + std::max(1.0f, glow), limit2 = limit * limit;
    const float inv_glow = glow > 0.0f ? 1.0f / glow : 0.0f, soft = glow > 0.0f ? 0.5f * k : 0.0f;
    top = std::min(top, y0), bottom = std::max(bottom, y1);
    for (int y = y0; y < y1; ++y) {
      auto& span = spans_[static_cast<size_t>(y)];
      span.first = std::min(span.first, x0), span.second = std::max(span.second, x1);
      float* row = &coverage_[static_cast<size_t>(y) * stride];
      const float vy = y + 0.5f - a.y;
      for (int x = x0; x < x1; x += 4) {
        const float xs[4] = {x + 0.5f, x + 1.5f, x + 2.5f, x + 3.5f};
        const F4 vx = F4::Load(xs) - a.x;
        const F4 t = Clamp(vx * along_x + vy * along_y, 0.0f, 1.0f);
        const F4 dx = vx - t * ux, dy = F4(vy) - t * uy;
        const F4 d2 = dx * dx + dy * dy;
        if (!AnyGt(limit2, d2)) continue;
        const F4 d = Sqrt(d2) - reach;
        const F4 g = Max(F4(1.0f) - Max(d, 0.0f) * inv_glow, 0.0f);
        const F4 c = Max(Clamp(F4(0.5f) - d, 0.0f, 1.0f) * core, g * g * soft);
        Max(F4::Load(row + x), c).Store(row + x);
      }
    }
  };

  const float half = r.width * 0.5f;
  const RingSteps steps = PlanRing(r, glow);
  const float dir = r.trail > 0.0f ? -1.0f : 1.0f;
  for (int i = 0; i < r.count; ++i) {
    const float head = r.start + 6.2831853f * static_cast<float>(i) / static_cast<float>(r.count);
    if (r.radial > 0.0f) {
      const float c = std::cos(head), sn = std::sin(head);
      if ((sn >= 0.0f) != front) continue;
      const float nx = c * r.ry, ny = sn * r.rx, k = r.radial * 0.5f / std::max(1e-3f, std::sqrt(nx * nx + ny * ny));
      stroke(place(c * r.rx - nx * k, sn * r.ry - ny * k), place(c * r.rx + nx * k, sn * r.ry + ny * k), half, opacity);
      continue;
    }
    float c0 = std::cos(head), s0 = std::sin(head);
    for (int j = 0; j < steps.drawn; ++j) {
      const float a1 = head + dir * r.arc * static_cast<float>(j + 1) / static_cast<float>(steps.per_segment);
      const float c1 = std::cos(a1), s1 = std::sin(a1);
      if ((s0 + s1 >= 0.0f) == front) {
        const float left = r.trail == 0.0f ? 1.0f : 1.0f - static_cast<float>(j) / static_cast<float>(steps.per_segment);
        stroke(place(c0 * r.rx, s0 * r.ry), place(c1 * r.rx, s1 * r.ry), half * (0.35f + 0.65f * left), opacity * left * left);
      }
      c0 = c1, s0 = s1;
    }
  }
  for (int y = top; y < bottom; ++y) {
    const auto [x0, x1] = spans_[static_cast<size_t>(y)];
    if (x1 <= x0) continue;
    const float* noise = NoiseRow(y);
    float* row = &coverage_[static_cast<size_t>(y) * stride];
    for (int x = x0; x < std::min(x1, s.width); ++x) {
      if (row[x] <= 0.0f) continue;
      const float bias = noise[x & (kNoiseSide - 1)] * 0.4f + 0.5f;
      const size_t at = static_cast<size_t>(y) * s.width + x;
      Blend(how, at, &out[at * 4], r.color, row[x], bias);
    }
    std::fill(row + x0, row + std::min(stride, (x1 + 3) / 4 * 4), 0.0f);
  }
}

bool SceneRenderer::Render(const Scene& s, std::vector<uint8_t>& out) {
  if (s.width <= 0 || s.height <= 0 || s.width > kMaxSide || s.height > kMaxSide) return false;
  float model_pixels = 0.0f;
  for (const SceneModel& m : s.models) {
    // 层层叠叠的模型同一处要涂很多遍，按面积算；球的面积正好对应 4
    model_pixels += std::max(4.0f, m.mesh ? m.mesh->surface / 3.1415927f : 0.0f) * m.radius * m.radius;
  }
  samples_ = model_pixels <= kFineModelPixels ? kModelSamples : model_pixels <= kFairModelPixels ? 2 : 1;
  Order order = Sort(s);
  const bool same = valid_ && order == order_ && s.width == baked_.width && s.height == baked_.height &&
                    s.glare == baked_.glare && Same(s.ambient, baked_.ambient) &&
                    Same(s.elements, baked_.elements) && s.models.size() == baked_.models.size();
  order_ = std::move(order);
  rebaked_ = !same || (!Same(s.models, baked_.models) && !RepaintModels(s));
  if (!rebaked_) baked_.models = s.models;
  if (rebaked_) {
    valid_ = false;
    Bake(s);
    baked_ = s;
    valid_ = true;
  }

  const size_t n_li = s.lights.size();
  float total = Luma(s.ambient);
  for (const SceneLight& l : s.lights) total += Luma(l.color);
  const size_t n_cast = std::max<size_t>(1, n_li);  // 投影的来源；没有灯时是天光
  // 只有环境光时亮度不会超过底色，不需要压缩亮部，颜色与指定的完全相同
  const bool exact = n_li == 0 && emitters_.empty() && std::max({s.ambient.r, s.ambient.g, s.ambient.b}) <= 1.0f;

  const Surface& f = surface_;
  const std::vector<float>& encode = EncodeTable();
  const size_t stride = static_cast<size_t>(stride_);
  std::vector<float> lit(stride * n_cast), cast(stride), drop(stride);
  out.assign(static_cast<size_t>(s.width) * s.height * 4, 0);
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
        if (e.elevation <= 0.0f) continue;
        const Shadow sh = MakeShadow(e, light);
        if (py < sh.bounds.top || py > sh.bounds.bottom) continue;
        if (!any) std::fill(cast.begin(), cast.end(), 0.0f);
        any = true;
        const int x0 = std::clamp(static_cast<int>(sh.bounds.left), 0, s.width) / 4 * 4;
        const int x1 = std::min(s.width, static_cast<int>(sh.bounds.right) + 1);
        // 离左右两端够远的中段，浓度只由所在行决定（倒角、圆角都影响不到，或已完全落在影子里）
        const float inset = std::max(2.0f * sh.sigma, std::min(e.corner, std::min(e.rect.Width(), e.rect.Height()) * 0.5f) + sh.sigma);
        const int mid0 = static_cast<int>(std::ceil((e.rect.left + sh.dx + inset) / 4.0f)) * 4;
        const int mid1 = static_cast<int>(std::floor((e.rect.right + sh.dx - inset) / 4.0f)) * 4;
        const F4 mid = ShadowAt(e, sh, sh.dx + (e.rect.left + e.rect.right) * 0.5f, py) * e.material.opacity;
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
    for (int x = 0; x < s.width; x += 4) {
      const size_t p = row + x;
      const F4 alpha = F4::Load(&f.alpha[p]);
      if (!AnyGt(alpha, 0.0f)) {
        // 没有表面的地方只有投影：黑色加透明度
        const F4 d = Min(F4::Load(&drop[static_cast<size_t>(x)]), 1.0f);
        if (!AnyGt(d, 0.0f)) continue;
        int32_t a[4];
        const F4 bias = F4::Load(&dither_row[(x + 12) & (kNoiseSide - 1)]) * 0.5f + 0.5f;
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

      const float* noise = &dither_row[(x + 12) & (kNoiseSide - 1)];
      const F4 bias = F4::Load(noise) * 0.5f + 0.5f;
      const F4 cover = alpha + Min(F4::Load(&drop[static_cast<size_t>(x)]), 1.0f) * (F4(1.0f) - alpha);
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

  for (size_t i = 0; i < s.elements.size(); ++i) DrawOutline(s, static_cast<int>(i), out);
  DrawOverlays(s, glow, out);
  return true;
}

}  // namespace suzu::render
