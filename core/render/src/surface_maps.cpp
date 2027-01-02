#include "surface_maps.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "mesh_tracer.h"
#include "scene_internal.h"

namespace suzu::render {
namespace {

Vec3 Unit(const Vec3& v, const Vec3& none) noexcept {
  const float n = Dot(v, v);
  return n > 1e-16f ? v * (1.0f / std::sqrt(n)) : none;
}

}  // namespace

SurfaceSkin SkinAt(const SurfaceMaps& m, const TextureSpot& at, float relief) noexcept {
  SurfaceSkin o;
  float v[4];
  const TextureRef* last = nullptr;
  std::optional<TextureCut> cut;
  const auto take = [&](const TextureRef& r) {
    if (last == nullptr || !last->Like(r)) cut.emplace(r, at), last = &r;
    cut->Take(*r.map).Store(v);
  };
  if (m.base) {
    take(m.base);
    o.base = LinearColor{v[0], v[1], v[2]}, o.alpha = m.blend ? v[3] : 1.0f;
  }
  if (m.finish) take(m.finish), o.rough = v[1], o.metal = v[2];
  if (m.occlusion) {
    take(m.occlusion);
    const float k = 1.0f + (v[0] - 1.0f) * m.hollow;
    o.base = LinearColor{o.base.r * k, o.base.g * k, o.base.b * k};
  }
  if (m.emission) take(m.emission), o.emission = LinearColor{v[0], v[1], v[2]};
  if (m.normal) {
    take(m.normal);
    const float strength = m.relief * relief;
    Vec3 n{(v[0] * 255.0f - 127.5f) / 127.5f, (v[1] * 255.0f - 127.5f) / 127.5f, (v[2] * 255.0f - 127.5f) / 127.5f};
    const float len = std::sqrt(Dot(n, n));  // 平均之后变短多少，就是看不清的凹凸有多少
    if (len > 0.05f) {
      if (std::fabs(n.x) < 0.006f) n.x = 0.0f;  // 8 位里没有正中间的值，平的地方要正好是平的
      if (std::fabs(n.y) < 0.006f) n.y = 0.0f;
      o.scatter = std::max(0.0f, (1.0f - len) / len - 0.02f) * strength * strength;
      o.bump = Vec3{n.x * strength, n.y * strength, std::max(n.z, 0.05f)};
    }
  }
  return o;
}

float Roughen(float rough, float scatter) noexcept {
  if (!(scatter > 0.0f)) return rough;
  const float a = rough * rough;
  return std::min(1.0f, std::sqrt(std::sqrt(a * a + std::min(0.5f, scatter))));
}

TriangleMap::TriangleMap(const Mesh& mesh, const std::vector<Vec3>& screen, int tri, float perspective, float unit) noexcept {
  const uint32_t* id = &mesh.indices[static_cast<size_t>(tri) * 3];
  const Vec3 &a = screen[id[0]], &b = screen[id[1]], &c = screen[id[2]];
  const TexCoord &ta = mesh.coords[id[0]], &tb = mesh.coords[id[1]], &tc = mesh.coords[id[2]];
  const float bx = b.x - a.x, by = b.y - a.y, cx = c.x - a.x, cy = c.y - a.y, area = bx * cy - by * cx, inv = std::fabs(area) > 1e-9f ? 1.0f / area : 0.0f;
  ax_ = a.x, ay_ = a.y;
  const auto near = [perspective](float z) { return perspective > 0.0f ? 1.0f / std::max(0.25f, 1.0f - z * perspective * 0.6f) : 1.0f; };  // 与 PoseVertices 相同
  const float qa = near(a.z), qb = near(b.z), qc = near(c.z);
  const auto plane = [&](float fa, float fb, float fc, float* out) {
    const float p = fb - fa, q = fc - fa;
    out[0] = fa, out[1] = (p * cy - q * by) * inv, out[2] = (q * bx - p * cx) * inv;
  };
  plane(ta.u * qa, tb.u * qb, tc.u * qc, u_), plane(ta.v * qa, tb.v * qb, tc.v * qc, v_), plane(qa, qb, qc, q_);
  const Vec3 e1{bx * unit, -by * unit, b.z - a.z}, e2{cx * unit, -cy * unit, c.z - a.z};
  const float u1 = tb.u - ta.u, v1 = tb.v - ta.v, u2 = tc.u - ta.u, v2 = tc.v - ta.v, det = u1 * v2 - u2 * v1;
  if (std::fabs(det) < 1e-12f) return;
  const float side = det < 0.0f ? -1.0f : 1.0f;
  along_ = (e1 * v2 - e2 * v1) * side, down_ = (e2 * u1 - e1 * u2) * side;
}

TextureSpot TriangleMap::At(float x, float y, float step) const noexcept {
  const float dx = x - ax_, dy = y - ay_, q = q_[0] + q_[1] * dx + q_[2] * dy, inv = 1.0f / std::max(q, 1e-4f);
  TextureSpot o;
  o.u = (u_[0] + u_[1] * dx + u_[2] * dy) * inv, o.v = (v_[0] + v_[1] * dx + v_[2] * dy) * inv;
  const float k = inv * step;
  o.ux = (u_[1] - o.u * q_[1]) * k, o.uy = (u_[2] - o.u * q_[2]) * k;
  o.vx = (v_[1] - o.v * q_[1]) * k, o.vy = (v_[2] - o.v * q_[2]) * k;
  return o;
}

Vec3 TriangleMap::Bend(const Vec3& n, const Vec3& bump) const noexcept {
  if (bump.x == 0.0f && bump.y == 0.0f) return n;
  const Vec3 none{};
  const Vec3 t = Unit(along_ - n * Dot(along_, n), none), b = Unit(down_ - n * Dot(down_, n), none);
  Vec3 o = t * bump.x - b * bump.y + n * bump.z;
  o = Unit(o, n);
  if (o.z < 0.02f) o = Unit(Vec3{o.x, o.y, 0.02f}, n);  // 看得见的面不会背过去
  return o;
}

PixelSkins::Look PixelSkins::At(int i, const Mesh& mesh, const SceneModel& model, const std::vector<Vec3>& screen, int samples) const noexcept {
  const Spot& s = spots[static_cast<size_t>(i)];
  const Mesh::Part& part = mesh.parts[static_cast<size_t>(s.part)];
  const SurfaceMaterial& m = part.material;
  const float mean = 1.0f / static_cast<float>(s.hits);
  const TriangleMap map(mesh, screen, s.tri, model.perspective, 1.0f / (static_cast<float>(samples) * model.radius));
  const SurfaceSkin skin = SkinAt(*part.maps, map.At(s.x * mean, s.y * mean, static_cast<float>(samples)), model.relief);
  const float nx = s.nx * mean, ny = -s.ny * mean;  // 采样点里的 y 向下
  const Vec3 n = map.Bend(Vec3{nx, ny, std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny))}, skin.bump);
  Look o;
  o.base = LinearColor{m.base.r * skin.base.r, m.base.g * skin.base.g, m.base.b * skin.base.b};
  o.emission = LinearColor{m.emission.r * skin.emission.r, m.emission.g * skin.emission.g, m.emission.b * skin.emission.b};
  o.nx = n.x, o.ny = -n.y;
  o.rough = Roughen(m.roughness * skin.rough, skin.scatter), o.metal = m.metal * skin.metal;
  o.weight = static_cast<float>(s.hits) * m.opacity * skin.alpha;
  return o;
}

bool UseSurfaceMaps(const Mesh& mesh, SurfaceMaterial& out) noexcept {
  for (const Mesh::Part& p : mesh.parts) {
    if (p.maps == nullptr) continue;
    out.maps = p.maps;
    return true;
  }
  return false;
}

SlabMap::SlabMap(const SceneElement& e, int x0, int y0, int x1, int y1, SheetRoom* room) : maps_(e.material.maps.get()), x0_(x0), y0_(y0) {
  if (maps_ == nullptr) return;
  const SurfaceMaterial& m = e.material;
  const TextureRef& shape = maps_->base ? maps_->base : maps_->normal ? maps_->normal : maps_->finish ? maps_->finish : maps_->occlusion ? maps_->occlusion : maps_->emission;
  const float tall = shape ? static_cast<float>(shape.map->levels[0].w) / static_cast<float>(shape.map->levels[0].h) : 1.0f;
  du_ = 1.0f / std::max(1.0f, m.map_size), dv_ = du_ * tall;
  x_ = static_cast<float>(x0) - e.rect.left - m.map_x, y_ = static_cast<float>(y0) - e.rect.top - m.map_y, relief_ = m.map_relief, rough_ = m.roughness;
  const int w = x1 - x0, h = y1 - y0;
  std::vector<SlabSheet>& sheets = room->slabs;
  auto it = std::find_if(sheets.begin(), sheets.end(), [&](const SlabSheet& s) { return s.maps == m.maps && s.x == x_ && s.y == y_ && s.size == m.map_size && s.relief == relief_ && s.rough == rough_; });
  if (it == sheets.end()) {
    constexpr size_t kKeep = 12;
    if (sheets.size() >= kKeep) sheets.erase(sheets.begin());
    sheets.push_back(SlabSheet{m.maps, x_, y_, m.map_size, relief_, rough_, 0, 0, {}});
  } else {
    std::rotate(it, it + 1, sheets.end());  // 用过的挪到最后，满了先丢最久没用的
  }
  sheet_ = &sheets.back();
  if (sheet_->w >= w && sheet_->h >= h) return;
  // 候选框变长变短时，已经取好的照样能用
  const int nw = std::max(w, sheet_->w), nh = std::max(h, sheet_->h);
  std::vector<SlabSheet::Cell> grown(static_cast<size_t>(nw) * static_cast<size_t>(nh));
  for (int y = 0; y < sheet_->h; ++y) std::copy_n(sheet_->at.begin() + static_cast<std::ptrdiff_t>(y) * sheet_->w, sheet_->w, grown.begin() + static_cast<std::ptrdiff_t>(y) * nw);
  sheet_->at = std::move(grown), sheet_->w = nw, sheet_->h = nh;
}

SlabMap::Look SlabMap::At(int x, int y) noexcept {
  const int cx = x - x0_, cy = y - y0_;
  SlabSheet::Cell& c = sheet_->at[static_cast<size_t>(cy) * static_cast<size_t>(sheet_->w) + static_cast<size_t>(cx)];
  Look o;
  if (!c.known || maps_->emission) {
    const SurfaceSkin s = SkinAt(*maps_, TextureSpot{(x_ + static_cast<float>(cx) + 0.5f) * du_, (y_ + static_cast<float>(cy) + 0.5f) * dv_, du_, 0.0f, 0.0f, dv_}, relief_);
    const float inv = 1.0f / std::max(1e-4f, std::sqrt(Dot(s.bump, s.bump)));
    o.emission = s.emission;
    c.base = {Pack16(s.base.r * maps_->tint.r), Pack16(s.base.g * maps_->tint.g), Pack16(s.base.b * maps_->tint.b)};
    c.bump = {PackSigned(s.bump.x * inv), PackSigned(s.bump.y * inv)};
    c.rough = Pack8(maps_->finish ? Roughen(s.rough * maps_->rough, s.scatter) : Roughen(rough_, s.scatter)), c.metal = Pack8(maps_->finish ? s.metal * maps_->metal : 0.0f);
    c.known = 1;
  }
  o.base = LinearColor{Unpack16(c.base[0]), Unpack16(c.base[1]), Unpack16(c.base[2])};
  o.nx = UnpackSigned(c.bump[0]), o.ny = -UnpackSigned(c.bump[1]), o.rough = Unpack8(c.rough), o.metal = Unpack8(c.metal);
  return o;
}

}  // namespace suzu::render
