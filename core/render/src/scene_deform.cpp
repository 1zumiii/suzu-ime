// 模型的形变：按轴压扁拉长，从底边往上逐渐弯过去，转好之后近大远小

#include <algorithm>
#include <cmath>

#include "scene_internal.h"
#include "suzu/render/scene_parts.h"

namespace suzu::render {
namespace {

// 从 base 起往上越来越弯，总长不变。a 是弯的方向上的坐标，y 是高度
void Curl(float& a, float& y, float& na, float& ny, float base, float height, float angle) noexcept {
  if (std::fabs(angle) < 1e-4f || height <= 0.0f) return;
  const float t = (y - base) / height, bent = std::clamp(t, 0.0f, 1.0f) * angle, r = height / angle;
  const float c = std::cos(bent), s = std::sin(bent), past = (t - std::clamp(t, 0.0f, 1.0f)) * height, x = a;
  a = r * (1.0f - c) + x * c + past * s;
  y = base + r * s - x * s + past * c;
  const float n = na;
  na = n * c + ny * s, ny = ny * c - n * s;
}

}  // namespace

void PoseVertices(const Mesh& mesh, const SceneModel& m, std::vector<Vec3>& pos, std::vector<Vec3>& nrm) {
  auto cs = [](float a) { return Vec3{std::cos(a), std::sin(a), 0.0f}; };
  const Vec3 rx = cs(m.rotation.x), ry = cs(m.rotation.y), rz = cs(m.rotation.z), k = m.squash;
  pos = mesh.positions, nrm = mesh.normals;
  if (k.x != 1.0f || k.y != 1.0f || k.z != 1.0f) {
    for (Vec3& p : pos) p = Vec3{p.x * k.x, p.y * k.y, p.z * k.z};
    const auto inverse = [](float v) { return 1.0f / std::max(v, 0.02f); };
    for (Vec3& n : nrm) n = Vec3{n.x * inverse(k.x), n.y * inverse(k.y), n.z * inverse(k.z)};
  }
  if (m.bend_x != 0.0f || m.bend_z != 0.0f) {
    float lo = 1e9f, hi = -1e9f;
    for (const Vec3& p : pos) lo = std::min(lo, p.y), hi = std::max(hi, p.y);
    Vec3 none{};
    const bool lit = nrm.size() == pos.size();
    for (size_t i = 0; i < pos.size(); ++i) {
      Vec3 &p = pos[i], &n = lit ? nrm[i] : none;
      const float x = p.x;
      Curl(p.z, p.y, n.z, n.y, lo, hi - lo, m.bend_x);
      p.x = 0.0f;  // 先往前后弯，再把弯好的整体往两边弯，两种可以同时用
      float y = p.y;
      Curl(p.x, y, n.x, n.y, lo, hi - lo, m.bend_z);
      const float at = std::clamp((p.y - lo) / std::max(hi - lo, 1e-6f), 0.0f, 1.0f) * m.bend_z;
      p.x += x * std::cos(at), p.y = y - x * std::sin(at);
    }
  }
  for (Vec3& p : pos) p = Rotate(p, rx, ry, rz);
  for (Vec3& n : nrm) n = Rotate(n, rx, ry, rz);
  if (m.perspective > 0.0f) {
    for (Vec3& p : pos) {
      const float near = 1.0f / std::max(0.25f, 1.0f - p.z * m.perspective * 0.6f);
      p.x *= near, p.y *= near;
    }
  }
}

bool Deformed(const SceneModel& m) noexcept {
  return m.squash.x != 1.0f || m.squash.y != 1.0f || m.squash.z != 1.0f || m.bend_x != 0.0f || m.bend_z != 0.0f || m.perspective > 0.0f;
}

}  // namespace suzu::render
