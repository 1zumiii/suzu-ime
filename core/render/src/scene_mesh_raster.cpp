// 网格光栅化：每个采样点上最靠前的是哪个面、朝向哪里。上色和折射都从这里出发
#include <algorithm>
#include <cmath>
#include <vector>

#include "scene_crew.h"
#include "scene_internal.h"
#include "scene_refract.h"

namespace suzu::render {

namespace {

// 顶点离中心最远到哪，按半径算。没有变形的模型近似球形，都是 1
void Extent(const SceneModel& model, const std::vector<Vec3>& pos, float& ex, float& ey) noexcept {
  ex = ey = 1.0f;
  if (!model.tight) return;
  ex = ey = 0.0f;
  for (const Vec3& v : pos) ex = std::max(ex, std::fabs(v.x)), ey = std::max(ey, std::fabs(v.y));
}

}  // namespace

SceneRenderer::Box SceneRenderer::ModelBox(const Scene& s, const SceneModel& model, float grow, float pad) {
  if (model.mesh == nullptr || !(model.radius > 0.0f)) return Box{};
  float ex = 1.0f, ey = 1.0f;
  if (model.tight) {
    std::vector<Vec3> pos, nrm;
    PoseVertices(*model.mesh, model, pos, nrm);
    Extent(model, pos, ex, ey);
  }
  const float w = model.radius * ex * grow + pad, h = model.radius * ey * grow + pad;
  return Fit(RectF{model.x - w, model.y - h, model.x + w, model.y + h}, s);
}

bool SceneRenderer::RasterMesh(const Scene& s, const SceneModel& model, int samples, MeshTile& out, const MeshTracer* shell, Crew* crew) {
  if (model.mesh == nullptr || !(model.radius > 0.0f)) return false;
  const Mesh& mesh = *model.mesh;
  std::vector<Vec3> pos, nrm;
  PoseVertices(mesh, model, pos, nrm);
  float ex = 1.0f, ey = 1.0f;
  Extent(model, pos, ex, ey);
  const int x0 = std::max(0, static_cast<int>(std::floor(model.x - model.radius * ex)));
  const int y0 = std::max(0, static_cast<int>(std::floor(model.y - model.radius * ey)));
  const int x1 = std::min(s.width, static_cast<int>(std::ceil(model.x + model.radius * ex)));
  const int y1 = std::min(s.height, static_cast<int>(std::ceil(model.y + model.radius * ey)));
  if (x1 <= x0 || y1 <= y0) return false;
  for (Vec3& v : pos) v = Vec3{(model.x + v.x * model.radius - x0) * samples, (model.y - v.y * model.radius - y0) * samples, v.z};

  const int tw = (x1 - x0) * samples, th = (y1 - y0) * samples;
  out.box = Box{x0, y0, x1, y1}, out.samples = samples;
  std::vector<MeshTile::Sample>& tile = out.at;
  std::vector<char>& hit = out.hit;
  tile.assign(static_cast<size_t>(tw) * th, MeshTile::Sample{});
  hit.assign(static_cast<size_t>(x1 - x0) * (y1 - y0), 0);
  // 分给几个线程时，各自只涂自己那几行，面的先后不变
  Rows(crew, 0, y1 - y0, [&](int first, int last) {
    for (size_t pi = 0; pi < mesh.parts.size(); ++pi) {
      const Mesh::Part& part = mesh.parts[pi];
      for (uint32_t i = part.first_index; i + 2 < part.first_index + part.index_count; i += 3) {
        const uint32_t ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
        const Vec3 a = pos[ia], b = pos[ib], c = pos[ic];
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::fabs(area) < 1e-6f) continue;
        // 屏幕上 y 向下，朝前的面转向相反。实心的背面总被正面挡住
        if (shell != nullptr && shell->Solid(static_cast<int>(i / 3)) && (area > 0.0f) != shell->Flipped(static_cast<int>(i / 3))) continue;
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
        const int ty0 = std::max(first * samples, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
        const int tx1 = std::min(tw - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
        const int ty1 = std::min(last * samples - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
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
            MeshTile::Sample& t = tile[static_cast<size_t>(y) * tw + x];
            const float z = wa * a.z + wb * b.z + wc * c.z;
            if (z <= t.z) continue;
            Vec3 n{na.x * wa + nb.x * wb + nc.x * wc, na.y * wa + nb.y * wb + nc.y * wc,
                   na.z * wa + nb.z * wb + nc.z * wc};
            const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
            if (!(len > 1e-12f)) continue;
            const float inv = (n.z < 0.0f ? -1.0f : 1.0f) / len;  // 双面：法线总朝向观察者
            hit[static_cast<size_t>(y / samples) * (x1 - x0) + static_cast<size_t>(x / samples)] = 1;
            t = MeshTile::Sample{z, n.x * inv, -n.y * inv, static_cast<int>(pi), static_cast<int>(i / 3)};
          }
        }
      }
    }
  });
  return true;
}

}  // namespace suzu::render
