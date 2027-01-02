// 折射的模型。从光栅化得到的表面出发，沿模型自己的三角面追踪光线：折进去、在里面来回反射、再射出来。
// 射向后方的取那里已经画好的画面，没有画面的地方让窗口背后透出来；射向前方和旁边的取环境与灯光。
// 坐标以模型的半径为 1，y 向上、z 朝观察者。一个采样点的光线数和弹射次数只看模型占多大、面有多少，同样的场景画出来总是一样。
#include "scene_refract.h"

#include "scene_crew.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <tuple>
#include <vector>

#include "scene_environment.h"
#include "scene_glow.h"
#include "scene_linear.h"
#include "surface_maps.h"

namespace suzu::render {
namespace {

constexpr float kBackdrop = 1.25f;       // 候选框的表面在模型中心后面多远
constexpr float kSpread = 0.09f;         // dispersion 为 1 时红蓝的折射率各偏多少，按 ior - 1 的比例
constexpr float kFaint = 0.04f;          // 剩下的光少于这么多就不再追
constexpr float kAgain = 0.06f;          // 射出去的光多于这么多，才看它会不会又碰到自己
constexpr float kLampGain = 5.0f, kLampSoft = 0.16f;
constexpr float kSkyGain = 0.9f;         // 没写环境时，环境光照样映得出来
constexpr float kHaze = 0.3f;            // 背后的画面拿不到，染色按这么亮的背景折算
constexpr float kPaneDepth = 0.12f;      // 薄片当作这么厚来染色
constexpr float kInnerGlow = 0.55f;      // 自发光的材质，光走过一个半径积下多少

// 一帧里所有折射的模型加起来大约花多久，毫秒。超出时逐级降低
constexpr float kBudget = 4.3f;
constexpr float kGlare = 1.6f;           // 单条光线最亮算到多少，免得一条亮线断成一串亮点
constexpr float kBrightGlare = 2.8f;     // 亮部不急着压缩时放宽一些
constexpr float kAlike = 0.06f;          // 与旁边的像素差得比这少，一条光线就够
struct Quality { int rays, bounces, block; };
constexpr std::array<Quality, 10> kQuality{{{4, 7, 1}, {3, 6, 1}, {2, 6, 1}, {2, 5, 1}, {1, 5, 1}, {1, 5, 2}, {1, 5, 3}, {1, 4, 4}, {1, 4, 6}, {1, 3, 8}}};

struct Rgb {
  float v[3] = {0.0f, 0.0f, 0.0f};
  float Most() const noexcept { return std::max({v[0], v[1], v[2]}); }
};
Rgb Of(const LinearColor& c) noexcept { return Rgb{{c.r, c.g, c.b}}; }

struct Mat3 {
  Vec3 x, y, z;  // 三行
  Vec3 operator*(const Vec3& v) const noexcept { return Vec3{Dot(x, v), Dot(y, v), Dot(z, v)}; }
  Vec3 Turn(const Vec3& v) const noexcept { return x * v.x + y * v.y + z * v.z; }  // 转置相乘
};

Vec3 Unit(const Vec3& v) noexcept {
  const float l = std::sqrt(Dot(v, v));
  return l > 1e-20f ? v * (1.0f / l) : Vec3{0.0f, 0.0f, 1.0f};
}
Vec3 Reflected(const Vec3& d, const Vec3& n) noexcept { return d - n * (2.0f * Dot(d, n)); }

// 界面上反射的比例。eta 为这一侧与那一侧折射率之比，ct 为折射角的余弦，全反射时为 0
float Fresnel(float ci, float eta, float& ct) noexcept {
  const float s2 = eta * eta * (1.0f - ci * ci);
  ct = s2 < 1.0f ? std::sqrt(1.0f - s2) : 0.0f;
  if (!(ct > 0.0f)) return 1.0f;
  const float a = (eta * ci - ct) / (eta * ci + ct), b = (ci - eta * ct) / (ci + eta * ct);
  return (a * a + b * b) * 0.5f;
}

float Smooth(float t) noexcept {
  t = Sat(t);
  return t * t * (3.0f - 2.0f * t);
}

// 一种材质在这个模型上的取值
struct Look {
  float amount = 0.0f, opacity = 1.0f, rough = 0.0f, metal = 0.0f;
  float ior[3] = {1.5f, 1.5f, 1.5f};
  bool splits = false;
  float sigma[3] = {0.0f, 0.0f, 0.0f};  // 每走一个半径吸收多少
  Rgb pane, stain, base, emission;      // 薄片的染色、进去时染一次的颜色、底色、自发光
};

Look LookOf(const SceneModel& m, const Mesh::Part& part) noexcept {
  const SceneRefract& r = m.refract;
  const Mesh::Glass& own = part.glass;
  SurfaceMaterial mat = part.material;
  if (part.maps != nullptr) {  // 光线拐了几次弯才看到的，用整张贴图的平均颜色
    const LinearColor mean = part.maps->Mean();
    mat.base = LinearColor{mat.base.r * mean.r, mat.base.g * mean.g, mat.base.b * mean.b};
  }
  Look o;
  o.amount = ClearAmount(r, *m.mesh, part), o.opacity = mat.opacity, o.metal = mat.metal;
  // 本来不透光的材质，粗糙度说的是漫反射，不能拿来当磨砂
  o.rough = own.on || o.amount <= 0.0f ? mat.roughness : 0.0f;
  const float ior = std::clamp(r.ior >= 0.0f ? r.ior : own.ior, 1.0f, 2.5f);
  const float spread = (ior - 1.0f) * kSpread * Sat(r.dispersion >= 0.0f ? r.dispersion : own.dispersion);
  o.splits = spread > 1e-5f;
  for (int i = 0; i < 3; ++i) o.ior[i] = std::max(1.0f, ior + spread * static_cast<float>(i - 1));
  const Rgb tint = Of(r.tinted ? r.tint : own.on ? own.tint : mat.base);
  o.stain = Of(r.tinted || !own.on ? LinearColor{1.0f, 1.0f, 1.0f} : own.stain);
  const float density = r.density >= 0.0f ? r.density : own.density >= 0.0f ? own.density : kDensity;
  for (int i = 0; i < 3; ++i) {
    o.sigma[i] = -std::log(std::clamp(tint.v[i], 0.004f, 1.0f)) * density;
    o.pane.v[i] = std::exp(-o.sigma[i] * kPaneDepth);
  }
  o.base = Of(LinearColor{mat.base.r * m.bright * m.tint.r, mat.base.g * m.bright * m.tint.g, mat.base.b * m.bright * m.tint.b});
  o.emission = Of(LinearColor{mat.emission.r * m.bright + m.glow.r, mat.emission.g * m.bright + m.glow.g, mat.emission.b * m.bright + m.glow.b});
  return o;
}

// 一个采样点看到的：color 为能算出颜色的光，through 为一路透到窗口背后的比例
struct Seen {
  Rgb color, through;
  bool Near(const Seen& o) const noexcept {
    for (int i = 0; i < 3; ++i) if (std::fabs(color.v[i] - o.color.v[i]) > kAlike * (0.5f + color.v[i]) || std::fabs(through.v[i] - o.through.v[i]) > kAlike) return false;
    return true;
  }
  void Add(const Seen& o, float k) noexcept {
    for (int i = 0; i < 3; ++i) color.v[i] += o.color.v[i] * k, through.v[i] += o.through.v[i] * k;
  }
};

}  // namespace

// 弯曲过的网格要按弯好的样子求交，弯的程度不变时接着用
struct SceneRenderer::RefractCache {
  struct Bent {
    std::shared_ptr<const Mesh> from;
    Vec3 squash{};
    float bend_x = 0.0f, bend_z = 0.0f;
    Mesh mesh;
    std::shared_ptr<const MeshTracer> tracer;
    bool used = false;
  };
  std::vector<std::unique_ptr<Bent>> bent;
  Quality quality = kQuality[0];
  std::tuple<std::vector<uint8_t>, std::vector<float>> behind;  // 后一份是线性的，每像素 4 个数
  std::vector<LinearColor> frost, frost_alpha;  // 抹开的颜色、不透明度（只用 r）
  std::vector<float> hide;
  std::vector<Seen> nodes;
  std::vector<char> ready;
};

class SceneRenderer::RefractPainter {
 public:
  template <class P>
  RefractPainter(const Scene& s, const SceneModel& m, const MeshTile& tile, RefractCache& cache, const std::vector<P>* out);
  // 一个采样点。shine 为表面直接映出的光，单独给出
  Seen Trace(const MeshTile::Sample& at, float px, float py, int bounces, Seen& shine) const noexcept;
  const Look& LookAt(int part) const noexcept { return looks_[static_cast<size_t>(part)]; }

 private:
  struct Path {
    Vec3 o, d;
    Rgb w;
    int skip = -1, inside = 0;
    const Look* medium = nullptr;
    bool known = false;  // hit 已经求好
    MeshTracer::Hit hit;
  };
  struct Face { Vec3 flat, smooth; };  // 朝外的法线

  Face FaceAt(const MeshTracer::Hit& h) const noexcept;
  bool Closest(const Path& p, MeshTracer::Hit& h) const noexcept {
    const Vec3 o = to_mesh_ * p.o, d = to_mesh_ * p.d;
    if (p.inside != 1 || !tracer_->Quick()) return tracer_->Closest(o, d, p.skip, h);
    return tracer_->Exit(o, d, h) && (Weigh(o + d * h.t, h), true);
  }
  // 交点在三角形里的位置，插值法线要用
  void Weigh(const Vec3& p, MeshTracer::Hit& h) const noexcept;
  void Sky(const Vec3& p, const Vec3& d, const Rgb& w, float rough, Seen& to) const noexcept;
  void Leave(const Vec3& p, const Vec3& d, const Rgb& w, float rough, Seen& to) const noexcept;
  void Behind(float x, float y, const Rgb& w, float rough, Seen& to) const noexcept;
  Rgb Matte(const Look& look, const Vec3& p, const Vec3& n, const Vec3& d) const noexcept;
  void Glint(const Look& look, const Vec3& p, const Vec3& n, Seen& to) const noexcept;
  float ScreenX(const Vec3& p) const noexcept { return m_.x + p.x * m_.radius; }
  float ScreenY(const Vec3& p) const noexcept { return m_.y - p.y * m_.radius; }

  const Scene& s_;
  const SceneModel& m_;
  const Mesh* mesh_;
  const MeshTracer* tracer_;
  Mat3 to_mesh_;
  std::vector<Look> looks_;
  Surroundings around_;
  float sky_ = kSkyGain, eye_ = 0.0f;  // eye_：眼睛离模型中心多远，0 为无穷远
  float far_z_ = -kBackdrop;
  const uint8_t* behind_ = nullptr;
  const float* linear_ = nullptr;       // 画布是线性的时用它
  Box view_;                            // behind_ 抄下来的范围
  const std::vector<LinearColor>*frost_ = nullptr, *frost_alpha_ = nullptr;
  int frost_w_ = 0, frost_h_ = 0;
};

template <class P>
SceneRenderer::RefractPainter::RefractPainter(const Scene& s, const SceneModel& m, const MeshTile& tile, RefractCache& cache, const std::vector<P>* out)
    : s_(s), m_(m), mesh_(m.mesh.get()), tracer_(m.mesh->tracer.get()), around_(s) {
  float rough = 0.0f;
  for (const Mesh::Part& p : m.mesh->parts) {
    looks_.push_back(LookOf(m, p));
    if (looks_.back().amount > 0.0f) rough = std::max(rough, looks_.back().rough);
  }
  const auto cs = [](float a) { return Vec3{std::cos(a), std::sin(a), 0.0f}; };
  const Vec3 rx = cs(m.rotation.x), ry = cs(m.rotation.y), rz = cs(m.rotation.z);
  // 旋转的三列就是转置的三行，正好是它的逆
  to_mesh_ = Mat3{Rotate(Vec3{1, 0, 0}, rx, ry, rz), Rotate(Vec3{0, 1, 0}, rx, ry, rz), Rotate(Vec3{0, 0, 1}, rx, ry, rz)};
  if (m.bend_x == 0.0f && m.bend_z == 0.0f) {
    const auto inverse = [](float v) { return 1.0f / std::max(v, 1e-3f); };
    to_mesh_.x = to_mesh_.x * inverse(m.squash.x), to_mesh_.y = to_mesh_.y * inverse(m.squash.y), to_mesh_.z = to_mesh_.z * inverse(m.squash.z);
  } else {
    const auto same = [&](const std::unique_ptr<RefractCache::Bent>& b) {
      return b->from == m.mesh && b->bend_x == m.bend_x && b->bend_z == m.bend_z && b->squash.x == m.squash.x && b->squash.y == m.squash.y && b->squash.z == m.squash.z;
    };
    auto at = std::find_if(cache.bent.begin(), cache.bent.end(), same);
    if (at == cache.bent.end()) {
      auto b = std::make_unique<RefractCache::Bent>();
      b->from = m.mesh, b->squash = m.squash, b->bend_x = m.bend_x, b->bend_z = m.bend_z;
      SceneModel still = m;
      still.rotation = Vec3{}, still.perspective = 0.0f;
      PoseVertices(*m.mesh, still, b->mesh.positions, b->mesh.normals);
      b->mesh.indices = m.mesh->indices;
      b->tracer = m.mesh->tracer->Moved(b->mesh);
      cache.bent.push_back(std::move(b)), at = cache.bent.end() - 1;
    }
    (*at)->used = true;
    mesh_ = &(*at)->mesh, tracer_ = (*at)->tracer.get();
  }
  if (s.environment.intensity > 0.0f) sky_ = s.environment.intensity;
  if (m.perspective > 0.0f) eye_ = 1.0f / (m.perspective * 0.6f);
  // 压扁、拉长之后，表面要留在模型后面
  far_z_ = -kBackdrop * std::max(0.5f, std::min(2.0f, std::max({m.squash.x, m.squash.y, m.squash.z}) * 0.5f + 0.5f));
  if (out == nullptr) return;
  const float reach = m.radius * kRefractReach;
  view_ = Box{std::max(0, std::min(tile.box.x0, static_cast<int>(m.x - reach))), std::max(0, std::min(tile.box.y0, static_cast<int>(m.y - reach))),
              std::min(s.width, std::max(tile.box.x1, static_cast<int>(m.x + reach))), std::min(s.height, std::max(tile.box.y1, static_cast<int>(m.y + reach)))};
  const size_t w = static_cast<size_t>(view_.x1 - view_.x0), h = static_cast<size_t>(view_.y1 - view_.y0);
  std::vector<P>& behind = std::get<std::vector<P>>(cache.behind);
  behind.resize(w * h * 4);
  for (size_t y = 0; y < h; ++y) {
    const P* from = &(*out)[((static_cast<size_t>(view_.y0) + y) * static_cast<size_t>(s.width) + static_cast<size_t>(view_.x0)) * kSpan<P>];
    if constexpr (std::is_same_v<P, float>) {
      for (size_t x = 0; x < w; ++x) std::copy_n(from + x * kSpan<P>, 4, &behind[(y * w + x) * 4]);
    } else {
      std::copy_n(from, w * 4, &behind[y * w * 4]);
    }
  }
  if constexpr (std::is_same_v<P, float>) linear_ = behind.data();
  else behind_ = behind.data();
  if (!(rough > 0.1f)) return;
  // 磨砂的玻璃后面是糊的：缩小四倍再抹开
  frost_w_ = (view_.x1 - view_.x0 + kLow - 1) / kLow, frost_h_ = (view_.y1 - view_.y0 + kLow - 1) / kLow;
  std::vector<LinearColor> low(static_cast<size_t>(frost_w_) * static_cast<size_t>(frost_h_)), open(low.size());
  for (size_t y = 0; y < h; ++y) {
    for (size_t x = 0; x < w; ++x) {
      const P* p = &behind[(y * w + x) * 4];
      constexpr float k = 1.0f / (kLow * kLow);
      const size_t at = y / kLow * static_cast<size_t>(frost_w_) + x / kLow;
      AddScaled(low[at], LinearColor{static_cast<float>(p[2]), static_cast<float>(p[1]), static_cast<float>(p[0])}, k);
      open[at].r += static_cast<float>(p[3]) * k;
    }
  }
  const float sigma = std::max(0.5f, rough * m.radius * 0.35f / kLow);
  cache.frost = Blurred(low, frost_w_, frost_h_, sigma), cache.frost_alpha = Blurred(open, frost_w_, frost_h_, sigma);
  frost_ = &cache.frost, frost_alpha_ = &cache.frost_alpha;
}

void SceneRenderer::RefractPainter::Weigh(const Vec3& p, MeshTracer::Hit& h) const noexcept {
  const size_t at = static_cast<size_t>(h.tri) * 3;
  const Vec3 &a = mesh_->positions[mesh_->indices[at]], e1 = mesh_->positions[mesh_->indices[at + 1]] - a, e2 = mesh_->positions[mesh_->indices[at + 2]] - a, s = p - a;
  const float d11 = Dot(e1, e1), d12 = Dot(e1, e2), d22 = Dot(e2, e2), s1 = Dot(s, e1), s2 = Dot(s, e2), inv = 1.0f / std::max(1e-20f, d11 * d22 - d12 * d12);
  h.u = Sat((d22 * s1 - d12 * s2) * inv), h.v = std::min(1.0f - h.u, Sat((d11 * s2 - d12 * s1) * inv));
}

SceneRenderer::RefractPainter::Face SceneRenderer::RefractPainter::FaceAt(const MeshTracer::Hit& h) const noexcept {
  const size_t at = static_cast<size_t>(h.tri) * 3;
  const uint32_t ia = mesh_->indices[at], ib = mesh_->indices[at + 1], ic = mesh_->indices[at + 2];
  const Vec3& a = mesh_->positions[ia];
  Vec3 flat = Cross(mesh_->positions[ib] - a, mesh_->positions[ic] - a);
  if (tracer_->Flipped(h.tri)) flat = flat * -1.0f;
  Face f;
  f.flat = Unit(to_mesh_.Turn(flat)), f.smooth = f.flat;
  if (mesh_->normals.size() == mesh_->positions.size()) {
    const Vec3 n = mesh_->normals[ia] * (1.0f - h.u - h.v) + mesh_->normals[ib] * h.u + mesh_->normals[ic] * h.v;
    if (Dot(n, n) > 1e-12f) {
      f.smooth = Unit(to_mesh_.Turn(n));
      const float side = Dot(f.smooth, f.flat);
      if (side < 0.0f) f.smooth = f.smooth * -1.0f;
      if (std::fabs(side) < 0.2f) f.smooth = f.flat;  // 法线和面对不上，信面
    }
  }
  return f;
}

// 朝 d 看出去的环境与灯光
void SceneRenderer::RefractPainter::Sky(const Vec3& p, const Vec3& d, const Rgb& w, float rough, Seen& to) const noexcept {
  const float soft = 0.07f + s_.environment.soft + rough * 0.6f;
  const Surroundings::Light at = around_.Toward(d.x, -d.y, soft, soft);
  float up[4], down[4], lamp[4];
  at.up.Store(up), at.down.Store(down), at.lamp.Store(lamp);
  const SceneEnvironment& e = s_.environment;
  const Rgb sky = Of(e.sky), ground = Of(e.ground), window = Of(e.window), amb = Of(s_.ambient);
  Rgb sum;
  for (int i = 0; i < 3; ++i) sum.v[i] = (up[0] * sky.v[i] + down[0] * ground.v[i] + lamp[0] * window.v[i]) * sky_ * 0.8f + amb.v[i] * 0.12f;
  if (m_.lit && d.z > 0.05f) {
    const float x = ScreenX(p), y = ScreenY(p), z = p.z * m_.radius;
    for (const SceneLight& l : s_.lights) {
      const float rise = std::max(1.0f, l.position.z - z), k = rise / d.z, wide = (kLampSoft + rough * 0.5f) * rise;
      const float dx = std::fabs(x + d.x * k - l.position.x) - l.half_w, dy = std::fabs(y - d.y * k - l.position.y) - l.half_h;
      const float ox = std::max(0.0f, dx) / wide, oy = std::max(0.0f, dy) / wide, far = 1.0f - (ox * ox + oy * oy) * 0.25f;
      if (far <= 0.0f) continue;
      const float g = far * far * far * kLampGain / (1.0f + rough * 6.0f);
      sum.v[0] += l.color.r * g, sum.v[1] += l.color.g * g, sum.v[2] += l.color.b * g;
    }
  }
  for (int i = 0; i < 3; ++i) to.color.v[i] += w.v[i] * sum.v[i];
}

// 画面上一点已经画好的颜色。没有画面的部分透出去
void SceneRenderer::RefractPainter::Behind(float x, float y, const Rgb& w, float rough, Seen& to) const noexcept {
  if ((behind_ == nullptr && linear_ == nullptr) || !(x >= 0.0f) || !(y >= 0.0f) || x >= static_cast<float>(s_.width) || y >= static_cast<float>(s_.height)) {
    for (int i = 0; i < 3; ++i) to.through.v[i] += w.v[i];
    return;
  }
  const int vw = view_.x1 - view_.x0, vh = view_.y1 - view_.y0;
  const float fx = std::clamp(x - 0.5f - static_cast<float>(view_.x0), 0.0f, static_cast<float>(vw - 1)), fy = std::clamp(y - 0.5f - static_cast<float>(view_.y0), 0.0f, static_cast<float>(vh - 1));
  const int ix = static_cast<int>(fx), iy = static_cast<int>(fy), jx = std::min(ix + 1, vw - 1), jy = std::min(iy + 1, vh - 1);
  const float u = fx - static_cast<float>(ix), v = fy - static_cast<float>(iy);
  float got[4];
  const auto take = [&](const auto* from) {
    const auto texel = [&](int px, int py) { return from + (static_cast<size_t>(py) * static_cast<size_t>(vw) + static_cast<size_t>(px)) * 4; };
    const auto *a = texel(ix, iy), *b = texel(jx, iy), *c = texel(ix, jy), *d = texel(jx, jy);
    for (int i = 0; i < 4; ++i) got[i] = (a[i] * (1.0f - u) + b[i] * u) * (1.0f - v) + (c[i] * (1.0f - u) + d[i] * u) * v;
  };
  if (linear_ != nullptr) take(linear_);
  else take(behind_);
  if (frost_ != nullptr && rough > 0.1f) {
    const float lx = std::clamp(fx / kLow - 0.375f, 0.0f, static_cast<float>(frost_w_ - 1)), ly = std::clamp(fy / kLow - 0.375f, 0.0f, static_cast<float>(frost_h_ - 1));
    const int kx = static_cast<int>(lx), ky = static_cast<int>(ly), mx = std::min(kx + 1, frost_w_ - 1), my = std::min(ky + 1, frost_h_ - 1);
    const float p = lx - static_cast<float>(kx), q = ly - static_cast<float>(ky), k = Sat((rough - 0.1f) * 4.0f);
    const auto blend = [&](const std::vector<LinearColor>& from) {
      const auto cell = [&](int cx, int cy) { return from[static_cast<size_t>(cy) * static_cast<size_t>(frost_w_) + static_cast<size_t>(cx)]; };
      return Mix(Mix(cell(kx, ky), cell(mx, ky), p), Mix(cell(kx, my), cell(mx, my), p), q);
    };
    const LinearColor m = blend(*frost_);
    const float soft[4] = {m.b, m.g, m.r, blend(*frost_alpha_).r};
    for (int i = 0; i < 4; ++i) got[i] += (soft[i] - got[i]) * k;
  }
  const float alpha = linear_ != nullptr ? got[3] : got[3] * (1.0f / 255.0f), open = 1.0f - alpha;
  for (int i = 0; i < 3; ++i) {
    if (linear_ != nullptr) to.color.v[i] += w.v[i] * got[2 - i];
    else if (alpha > 0.004f) to.color.v[i] += w.v[i] * alpha * DecodeSrgb(got[2 - i] / alpha);
    to.through.v[i] += w.v[i] * open;
  }
}

// 光线离开模型。越是朝后越看得到后面的画面，越是朝旁边越看得到环境
void SceneRenderer::RefractPainter::Leave(const Vec3& p, const Vec3& d, const Rgb& w, float rough, Seen& to) const noexcept {
  const float back = Smooth((-d.z - 0.08f) / 0.34f);
  if (back < 1.0f) Sky(p, d, Rgb{{w.v[0] * (1.0f - back), w.v[1] * (1.0f - back), w.v[2] * (1.0f - back)}}, rough, to);
  if (back <= 0.0f) return;
  const Vec3 at = p + d * std::max(0.0f, (far_z_ - p.z) / d.z);
  const float near = eye_ > 0.0f ? eye_ / (eye_ - at.z) : 1.0f;
  Behind(m_.x + at.x * near * m_.radius, m_.y - at.y * near * m_.radius, Rgb{{w.v[0] * back, w.v[1] * back, w.v[2] * back}}, rough, to);
}

// 不透光的地方：底色受环境光和灯光照亮，金属映出环境
Rgb SceneRenderer::RefractPainter::Matte(const Look& look, const Vec3& p, const Vec3& n, const Vec3& d) const noexcept {
  Rgb light = Of(s_.ambient), o;
  if (!m_.lit) light = Rgb{{1.0f, 1.0f, 1.0f}};
  const float x = ScreenX(p), y = ScreenY(p);
  for (size_t i = 0; m_.lit && i < s_.lights.size(); ++i) {
    const SceneLight& l = s_.lights[i];
    const Vec3 to = Unit(Vec3{std::clamp(x, l.position.x - l.half_w, l.position.x + l.half_w) - x, y - std::clamp(y, l.position.y - l.half_h, l.position.y + l.half_h), std::max(1.0f, l.position.z)});
    const float e = std::max(0.0f, Dot(n, to)) * to.z * to.z;
    light.v[0] += l.color.r * e, light.v[1] += l.color.g * e, light.v[2] += l.color.b * e;
  }
  Seen shine;
  if (look.metal > 0.0f && m_.lit) Sky(p, Reflected(d, n), look.base, look.rough, shine);
  for (int i = 0; i < 3; ++i) o.v[i] = look.base.v[i] * light.v[i] * (1.0f - look.metal * 0.55f) + shine.color.v[i] * look.metal * 0.6f + look.emission.v[i];
  return o;
}

// 旁边的流星照过来：表面闪一下，光也透进里面
void SceneRenderer::RefractPainter::Glint(const Look& look, const Vec3& p, const Vec3& n, Seen& to) const noexcept {
  const float x = ScreenX(p), y = ScreenY(p);
  for (const SceneGlow& l : s_.glows) {
    if (!(l.around > 0.0f)) continue;
    float dx = l.position.x - x, dy = l.position.y - y, flat = dx * dx + dy * dy, k = l.around;
    for (size_t i = 0; i < static_cast<size_t>(l.tail_count); ++i) {
      const SceneGlow::Point& q = l.tail[i];
      const float tx = q.x - x, ty = q.y - y, d2 = tx * tx + ty * ty;
      if (d2 < flat) dx = tx, dy = ty, flat = d2, k = q.around;
    }
    const float fade = 1.0f - flat / (l.reach * l.reach);
    if (fade <= 0.0f) continue;
    const float z = l.position.z * 0.6f, wide = l.position.z * 1.6f, inv = 1.0f / std::sqrt(flat + z * z);
    const float facing = n.x * dx * inv - n.y * dy * inv + n.z * z * inv, shine = std::max(0.0f, facing), shine4 = shine * shine * shine * shine;
    const float e = k * kOnModel * fade * fade / (1.0f + flat / (wide * wide)), spec = shine4 * shine4 * shine4 * 0.7f, soak = std::max(0.0f, facing * 0.6f + 0.4f) * 0.7f;
    const Rgb c = Of(l.color);
    for (int i = 0; i < 3; ++i) to.color.v[i] += c.v[i] * e * (spec + soak * std::exp(-look.sigma[i] * 0.5f));
  }
}

Seen SceneRenderer::RefractPainter::Trace(const MeshTile::Sample& at, float px, float py, int bounces, Seen& shine) const noexcept {
  Seen seen;
  std::array<Path, 4> waiting;
  size_t held = 0;
  Path now;
  // 从眼睛出发，落点直接在光栅化选中的那个面上算
  const float vx = (px - m_.x) / m_.radius, vy = (m_.y - py) / m_.radius;
  now.o = eye_ > 0.0f ? Vec3{0.0f, 0.0f, eye_} : Vec3{vx, vy, 4.0f};
  now.d = eye_ > 0.0f ? Unit(Vec3{vx, vy, -eye_}) : Vec3{0.0f, 0.0f, -1.0f};
  now.w = Rgb{{1.0f, 1.0f, 1.0f}};
  {
    const size_t i = static_cast<size_t>(at.tri) * 3;
    const Vec3 &a = mesh_->positions[mesh_->indices[i]], e1 = mesh_->positions[mesh_->indices[i + 1]] - a, e2 = mesh_->positions[mesh_->indices[i + 2]] - a;
    const Vec3 o = to_mesh_ * now.o, d = to_mesh_ * now.d, p = Cross(d, e2), s = o - a, q = Cross(s, e1);
    const float det = Dot(e1, p), inv = std::fabs(det) > 1e-14f ? 1.0f / det : 0.0f;
    now.hit = MeshTracer::Hit{Dot(e2, q) * inv, Sat(Dot(s, p) * inv), Sat(Dot(d, q) * inv), at.tri};
    if (now.hit.u + now.hit.v > 1.0f) now.hit.u = 1.0f - now.hit.v;
    now.known = true;
    if (!(now.hit.t > 0.0f) || !(now.hit.t < 1e3f)) now.hit.t = now.o.z - at.z;
  }
  const auto scaled = [](const Rgb& w, float k) { return Rgb{{w.v[0] * k, w.v[1] * k, w.v[2] * k}}; };
  bool primary = true;
  int left = bounces;
  for (;;) {
    bool done = false;
    while (!done) {
      const float rough = now.medium != nullptr ? now.medium->rough : 0.0f;
      if (!now.known && (left-- <= 0 || !Closest(now, now.hit))) {
        Leave(now.o, now.d, now.w, rough, seen);
        break;
      }
      now.known = false;
      const MeshTracer::Hit& h = now.hit;
      const Look& look = LookAt(tracer_->Part(h.tri));
      const Vec3 p = now.o + now.d * h.t;
      if (now.inside > 0) {
        for (int i = 0; i < 3; ++i) {
          seen.color.v[i] += now.w.v[i] * now.medium->emission.v[i] * std::min(h.t, 3.0f) * kInnerGlow;
          now.w.v[i] *= std::exp(-now.medium->sigma[i] * h.t);
        }
      }
      const bool first = primary;
      primary = false;
      now.o = p, now.skip = h.tri;
      const Face face = FaceAt(h);
      const float toward = Dot(now.d, face.flat);
      if (look.amount <= 0.0f) {
        const Rgb c = Matte(look, p, toward > 0.0f ? face.smooth * -1.0f : face.smooth, now.d);
        for (int i = 0; i < 3; ++i) seen.color.v[i] += now.w.v[i] * c.v[i];
        break;
      }
      const bool solid = tracer_->Solid(h.tri);
      if (solid && now.inside > 0 && toward < 0.0f) {  // 几块实心叠在一起，当作一整块
        ++now.inside;
        continue;
      }
      if (solid && toward >= 0.0f && now.inside != 1) {
        now.inside = std::max(0, now.inside - 1);
        continue;
      }
      if (!solid || now.inside == 0) {  // 从外面碰到
        const Vec3 n = toward > 0.0f ? face.smooth * -1.0f : face.smooth, g = toward > 0.0f ? face.flat * -1.0f : face.flat;
        Vec3 use = n;
        float ci = -Dot(now.d, use), ct = 0.0f;
        if (ci < 0.02f) use = g, ci = std::max(1e-3f, -Dot(now.d, use));
        float f = Fresnel(ci, 1.0f / look.ior[1], ct);
        if (!solid) f = 2.0f * f / (1.0f + f);
        if (now.inside == 0) {
          Seen& into = first ? shine : seen;
          const Vec3 r = Reflected(now.d, use);
          Sky(p, r, scaled(now.w, f), look.rough, into);
          if (first && m_.lit) Glint(look, p, use, into);
        }
        now.w = scaled(now.w, 1.0f - f);
        if (look.amount < 1.0f) {  // 不完全透光：余下的照底色漫反射
          const Rgb c = Matte(look, p, n, now.d);
          for (int i = 0; i < 3; ++i) seen.color.v[i] += now.w.v[i] * c.v[i] * (1.0f - look.amount);
          now.w = scaled(now.w, look.amount);
        }
        for (int i = 0; i < 3; ++i) now.w.v[i] *= look.stain.v[i];
        if (!solid) {
          const float slant = 1.0f / std::max(0.35f, ct);
          for (int i = 0; i < 3; ++i) {
            if (now.inside == 0) seen.color.v[i] += now.w.v[i] * look.emission.v[i] * 0.5f;
            now.w.v[i] *= slant > 1.05f ? std::exp(-look.sigma[i] * kPaneDepth * slant) : look.pane.v[i];
          }
          continue;
        }
        const float eta = 1.0f / look.ior[1];
        Vec3 d = now.d * eta + use * (eta * ci - ct);
        if (Dot(d, g) > -1e-3f) {
          const float cg = std::max(1e-3f, -Dot(now.d, g));
          Fresnel(cg, eta, ct), d = now.d * eta + g * (eta * cg - ct);
        }
        now.d = Unit(d), now.inside = 1, now.medium = &look;
        continue;
      }
      // 从里面碰到边界
      const Look& in = *now.medium;
      Vec3 use = face.smooth;
      float ci = Dot(now.d, use);
      if (ci < 0.02f) use = face.flat, ci = std::max(1e-3f, toward);
      bool again = false;
      Rgb keep;  // 每种颜色反射回去多少
      const int kinds = in.splits ? 3 : 1;
      // 凹进去的、带孔的，出去之后可能又碰到自己。三种颜色方向差得不多，只按中间那种查一次
      if (!tracer_->Convex() && left > 0 && held < waiting.size()) {
        float ct = 0.0f;
        const float f = Fresnel(ci, in.ior[1], ct), open = now.w.Most() * (1.0f - f);
        Path out;
        out.o = p, out.skip = h.tri, out.d = Unit(now.d * in.ior[1] - use * (in.ior[1] * ci - ct));
        if (open > kAgain && Dot(out.d, face.flat) > 1e-3f) {
          --left;
          if (Closest(out, out.hit)) {
            out.known = true, out.w = scaled(now.w, 1.0f - f), waiting[held++] = out;
            again = true, keep = Rgb{{f, f, f}};
          }
        }
      }
      for (int c = 0; c < kinds && !again; ++c) {
        float ct = 0.0f;
        const float eta = in.ior[in.splits ? c : 1], f = Fresnel(ci, eta, ct);
        keep.v[c] = f;
        if (kinds == 1) keep.v[1] = keep.v[2] = f;
        if (f >= 1.0f) continue;
        Vec3 d = now.d * eta - use * (eta * ci - ct);
        if (Dot(d, face.flat) < 1e-3f) d = d + face.flat * (1e-3f - Dot(d, face.flat));
        Rgb w;
        for (int i = 0; i < 3; ++i) w.v[i] = kinds == 1 || i == c ? now.w.v[i] * (1.0f - f) : 0.0f;
        Leave(p, Unit(d), w, rough, seen);
      }
      for (int i = 0; i < 3; ++i) now.w.v[i] *= keep.v[i];
      Vec3 back = Reflected(now.d, use);
      if (Dot(back, face.flat) > -1e-3f) back = Reflected(now.d, face.flat);
      now.d = Unit(back);
      if (now.w.Most() < kFaint) {
        Sky(p, now.d, now.w, rough, seen);
        done = true;
      }
    }
    if (held == 0) break;
    now = waiting[--held];
  }
  return seen;
}

// 估一估工作量，定下这一帧用哪一级。只看大小和形状，不看转到了哪个角度，所以转起来不会忽高忽低
void SceneRenderer::PlanRefraction(const Scene& s) {
  float load = 0.0f;
  for (size_t i = 0; i < s.models.size() && i < model_cover_.size(); ++i) {
    const std::shared_ptr<MeshTile>& tile = model_cover_[i].tile;
    if (tile == nullptr) continue;
    // 各个角度看去的平均面积是表面积的四分之一
    const SceneModel& m = s.models[i];
    const float pixels = (m.mesh->surface > 0.0f ? std::min(m.mesh->surface * 0.25f, 3.1415927f) : 3.1415927f) * m.radius * m.radius * std::max({m.squash.x * m.squash.y, m.squash.y * m.squash.z, m.squash.z * m.squash.x});
    const MeshTracer& tracer = *m.mesh->tracer;
    const float faces = static_cast<float>(tracer.Count()), query = tracer.Quick() ? 20.0f + faces * 0.4f : 45.0f + 25.0f * std::log2(std::max(1.0f, faces / 4.0f));
    const bool splits = m.refract.dispersion > 0.0f || (m.refract.dispersion < 0.0f && std::any_of(m.mesh->parts.begin(), m.mesh->parts.end(), [](const Mesh::Part& p) { return p.glass.dispersion > 0.0f; }));
    load += pixels * (query + (splits ? 130.0f : 70.0f)) * (tracer.Convex() ? 0.8f : tracer.Nested() ? 2.2f : 1.1f) * 1e-6f;
  }
  if (!(load > 0.0f)) {
    refract_ = nullptr;
    return;
  }
  if (refract_ == nullptr) refract_ = std::make_shared<RefractCache>();
  for (const Quality& q : kQuality) {
    refract_->quality = q;
    const float rays = 1.0f + static_cast<float>(q.rays - 1) * 0.5f;  // 要补的像素约占一半
    if (load * rays * 0.8f * (1.5f + static_cast<float>(q.bounces) * 0.35f) <= kBudget * static_cast<float>(q.block * q.block)) break;
  }
  if (hard_) refract_->quality.rays = refract_->quality.block = 1;
  std::vector<std::unique_ptr<RefractCache::Bent>>& bent = refract_->bent;
  bent.erase(std::remove_if(bent.begin(), bent.end(), [](const auto& b) { return !b->used; }), bent.end());
  for (const auto& b : bent) b->used = false;
}

template <class P>
void SceneRenderer::DrawRefraction(const Scene& s, int index, std::vector<P>& out) {
  const size_t self = static_cast<size_t>(index);
  const SceneModel& m = s.models[self];
  const std::shared_ptr<MeshTile> tile = model_cover_[self].tile;
  if (tile == nullptr || refract_ == nullptr || tile->box.Meet(near_view_).Empty()) return;
  RefractCache& cache = *refract_;
  const bool under = m.z < 0.0f;
  const Box& box = tile->box;
  const size_t w = static_cast<size_t>(box.x1 - box.x0), h = static_cast<size_t>(box.y1 - box.y0);

  // 更靠前的不透光模型已经在画面上了，不能盖住它们
  cache.hide.clear();
  const auto place = [&](int i) { return std::find(order_.models.begin(), order_.models.end(), i) - order_.models.begin(); };
  for (size_t i = 0; i < s.models.size(); ++i) {
    const ModelCover& c = model_cover_[i];
    if (i == self || under || s.models[i].z < 0.0f || c.k.empty() || place(static_cast<int>(i)) < place(index)) continue;
    const int x0 = std::max(box.x0, c.box.x0), x1 = std::min(box.x1, c.box.x1), y0 = std::max(box.y0, c.box.y0), y1 = std::min(box.y1, c.box.y1);
    if (x1 <= x0 || y1 <= y0) continue;
    if (cache.hide.empty()) cache.hide.assign(w * h, 0.0f);
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        float& to = cache.hide[static_cast<size_t>(y - box.y0) * w + static_cast<size_t>(x - box.x0)];
        to += (1.0f - to) * std::min(1.0f, c.k[static_cast<size_t>(y - c.box.y0) * static_cast<size_t>(c.box.x1 - c.box.x0) + static_cast<size_t>(x - c.box.x0)]);
      }
    }
  }

  const RefractPainter painter(s, m, *tile, cache, under ? nullptr : &out);
  const int n = tile->samples, tw = (box.x1 - box.x0) * n;
  const float step = 1.0f / static_cast<float>(n);
  const std::vector<char> clear = ClearParts(m);
  const auto sample = [&](int x, int y, int i) -> const MeshTile::Sample* {
    const MeshTile::Sample& t = tile->at[static_cast<size_t>((y - box.y0) * n + i / n) * static_cast<size_t>(tw) + static_cast<size_t>((x - box.x0) * n + i % n)];
    return t.part >= 0 && clear[static_cast<size_t>(t.part)] ? &t : nullptr;
  };
  const auto spot = [&](int at, int i) { return static_cast<float>(at) + (static_cast<float>(i) + 0.5f) * step; };

  const auto trace = [&](int x, int y, int i) {
    Seen shine, one = painter.Trace(*sample(x, y, i), spot(x, i % n), spot(y, i / n), cache.quality.bounces, shine);
    one.Add(shine, 1.0f);
    for (float& v : one.color.v) v = std::min(v, std::is_same_v<P, float> ? kBrightGlare : kGlare);
    return one;
  };

  // 先每个像素追一条，再给与旁边不一样的像素补几条：切面的交界处才看得出锯齿。
  // 降级时隔几个像素才追一条，中间的按距离取平均
  const Quality q = cache.quality;
  const int gw = q.block > 1 ? static_cast<int>(w) / q.block + 2 : static_cast<int>(w);
  if (q.block == 1) {
    cache.nodes.assign(w * h, Seen{});
    cache.ready.assign(w * h, 0);
    Rows(crew_.get(), box.y0, box.y1, [&](int first, int last) {
      for (size_t at = static_cast<size_t>(first - box.y0) * w; at < static_cast<size_t>(last - box.y0) * w; ++at) {
        if (tile->clear[at] <= 0.0f) continue;
        const int x = box.x0 + static_cast<int>(at % w), y = box.y0 + static_cast<int>(at / w);
        // 正中间的优先
        int pick = n * n / 2;
        for (int i = 0; i < n * n && sample(x, y, pick) == nullptr; ++i) pick = i;
        if (sample(x, y, pick) == nullptr) continue;
        cache.nodes[at] = trace(x, y, pick), cache.ready[at] = 1;
      }
    });
  } else {
    const int gh = static_cast<int>(h) / q.block + 2;
    cache.nodes.assign(static_cast<size_t>(gw) * static_cast<size_t>(gh), Seen{});
    cache.ready.assign(cache.nodes.size(), 0);
    Rows(crew_.get(), 0, gh, [&](int first, int last) {
      for (int gy = first; gy < last; ++gy) {
        for (int gx = 0; gx < gw; ++gx) {
          const int x = std::min(box.x0 + gx * q.block, box.x1 - 1), y = std::min(box.y0 + gy * q.block, box.y1 - 1);
          const MeshTile::Sample* t = sample(x, y, n * n / 2);
          if (t == nullptr) continue;
          const size_t at = static_cast<size_t>(gy) * static_cast<size_t>(gw) + static_cast<size_t>(gx);
          cache.nodes[at] = trace(x, y, n * n / 2);
          cache.ready[at] = 1;
        }
      }
    });
  }

  const std::vector<float>& encode = EncodeTable();
  const float tint[3] = {m.tint.r * m.bright, m.tint.g * m.bright, m.tint.b * m.bright};
  const bool blooms = m.bloom > 0.0f && !under && bright_w_ > 0;
  touched_.Add(box);
  Rows(crew_.get(), box.y0, box.y1, [&](int first, int last) {
    std::array<int, 64> mine{};
    for (int y = first; y < last; ++y) {
      const float* noise = NoiseRow(y + 5);
      for (int x = box.x0; x < box.x1; ++x) {
        const size_t at = static_cast<size_t>(y - box.y0) * w + static_cast<size_t>(x - box.x0);
        float cover = std::min(1.0f, tile->clear[at]);
        if (!cache.hide.empty()) cover *= 1.0f - cache.hide[at];
        if (cover <= 0.0f) continue;
        Seen sum;
        bool near = false;
        if (q.block > 1) {
          const int gx = (x - box.x0) / q.block, gy = (y - box.y0) / q.block;
          const float u = static_cast<float>((x - box.x0) % q.block) / static_cast<float>(q.block), v = static_cast<float>((y - box.y0) % q.block) / static_cast<float>(q.block);
          const float part[4] = {(1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v};
          float all = 0.0f;
          for (int i = 0; i < 4; ++i) {
            const size_t node = static_cast<size_t>(gy + i / 2) * static_cast<size_t>(gw) + static_cast<size_t>(gx + i % 2);
            if (part[i] > 0.0f && cache.ready[node]) sum.Add(cache.nodes[node], part[i]), all += part[i];
          }
          near = all > 0.05f && (q.block > 2 || tile->clear[at] >= m.opacity * 0.999f);
          // 相差大的格子里有一条分界线，照样逐像素追
          for (int i = 1; i < 4 && near && q.block == 2; ++i) {
            const size_t a = static_cast<size_t>(gy) * static_cast<size_t>(gw) + static_cast<size_t>(gx), b = a + static_cast<size_t>(i / 2) * static_cast<size_t>(gw) + static_cast<size_t>(i % 2);
            if (cache.ready[a] && cache.ready[b] && !cache.nodes[a].Near(cache.nodes[b])) near = false;
          }
          if (near) for (int i = 0; i < 3; ++i) sum.color.v[i] /= all, sum.through.v[i] /= all;
        } else if (cache.ready[at]) {
          sum = cache.nodes[at], near = true;
          const auto differs = [&](bool in, size_t to) { return in && cache.ready[to] && !sum.Near(cache.nodes[to]); };
          if (tile->clear[at] < m.opacity * 0.999f || (q.rays > 1 && (differs(x > box.x0, at - 1) || differs(x + 1 < box.x1, at + 1) || differs(y > box.y0, at - w) || differs(y + 1 < box.y1, at + w)))) near = false;
        }
        if (!near) {
          int count = 0;
          for (int i = 0; i < n * n; ++i) if (sample(x, y, i) != nullptr) mine[static_cast<size_t>(count++)] = i;
          if (count == 0) continue;
          // 已经追过的算一条，其余的在透光的采样点中均匀地挑。位置固定，不随时间抖动
          const int have = q.block == 1 ? 1 : 0, rays = std::max(1, std::min(count, count < n * n && q.block <= 2 ? std::max(3, q.rays) : q.rays) - have);  // 轮廓上总要多取几条
          if (have == 0) sum = Seen{};
          for (int i = 0; i < rays; ++i) sum.Add(trace(x, y, mine[static_cast<size_t>((i * 2 + 1) * count / (rays * 2))]), 1.0f);
          const float k = 1.0f / static_cast<float>(rays + have);
          for (int i = 0; i < 3; ++i) sum.color.v[i] *= k, sum.through.v[i] *= k;
        }
        Rgb light;
        for (int i = 0; i < 3; ++i) light.v[i] = sum.color.v[i] * tint[i];
        // 透到窗口背后的部分只能用一个不透明度表示：三种颜色里最少的那份透出去，其余的折成颜色
        const float through = std::min({sum.through.v[0] * tint[0], sum.through.v[1] * tint[1], sum.through.v[2] * tint[2]});
        for (int i = 0; i < 3; ++i) light.v[i] += std::max(0.0f, sum.through.v[i] * tint[i] - through) * kHaze;
        if (blooms) AddBrightModel(x, y, LinearColor{light.v[0], light.v[1], light.v[2]}, m.bloom * cover);
        if constexpr (std::is_same_v<P, float>) {
          const float most = Encode(light.Most()), solid = std::max(1.0f - std::sqrt(Sat(through)), std::min(1.0f, most));
          if (!(solid > 0.0f)) continue;
          // 半透明处光不随透明度变淡：折成预乘之后正好是它的颜色
          const auto fit = [&](float v) { return solid >= 1.0f ? v : Decode(Encode(v) / solid); };
          const LinearColor c{fit(light.v[0]), fit(light.v[1]), fit(light.v[2])};
          float* o = &out[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * kSpan<P>];
          const float keep = under ? 1.0f : 1.0f - cover, k = (under ? (1.0f - o[3]) * cover : cover) * solid;
          o[0] = o[0] * keep + c.b * k, o[1] = o[1] * keep + c.g * k, o[2] = o[2] * keep + c.r * k;
          o[3] = o[3] * keep + k, o[7] = o[7] * keep + k;
          continue;
        } else {
          float lit[4], code[3];
          ToneMap(F4::Load(std::array<float, 4>{light.v[2], light.v[1], light.v[0], 0.0f}.data())).Store(lit);
          for (int i = 0; i < 3; ++i) code[i] = encode[static_cast<size_t>(std::min(1.0f, lit[i]) * 4096.0f + 0.5f)];
          const float alpha = std::max({1.0f - std::sqrt(Sat(through)), code[0], code[1], code[2]});
          uint8_t* o = &out[(static_cast<size_t>(y) * static_cast<size_t>(s.width) + static_cast<size_t>(x)) * 4];
          const float room = under ? (1.0f - static_cast<float>(o[3]) / 255.0f) * cover : cover, keep = under ? 1.0f : 1.0f - cover;
          const float bias = hard_ ? 0.5f : noise[(x + 12) & (kNoiseSide - 1)] * 0.4f + 0.5f;
          o[3] = static_cast<uint8_t>(std::min(255.0f, static_cast<float>(o[3]) * keep + alpha * 255.0f * room + bias));
          for (int i = 0; i < 3; ++i) o[i] = static_cast<uint8_t>(std::min(static_cast<float>(o[3]), static_cast<float>(o[i]) * keep + code[i] * 255.0f * room + bias));
        }
      }
    }
  });
}

template void SceneRenderer::DrawRefraction(const Scene&, int, std::vector<uint8_t>&);
template void SceneRenderer::DrawRefraction(const Scene&, int, std::vector<float>&);

}  // namespace suzu::render
