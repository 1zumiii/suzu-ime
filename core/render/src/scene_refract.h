#pragma once

// 折射的模型：光栅化留下的采样点、材质取值。追踪与上色见 scene_refract.cpp

#include <algorithm>
#include <memory>
#include <vector>

#include "mesh_tracer.h"
#include "suzu/render/scene.h"

namespace suzu::render {

struct SceneRenderer::MeshTile {
  struct Sample {
    float z = -1e9f, nx = 0.0f, ny = 0.0f;
    int part = -1, tri = -1;
  };
  Box box;
  int samples = 1;
  std::vector<Sample> at;
  std::vector<char> hit;     // 每个像素里有没有东西
  std::vector<float> clear;  // 每个像素里透光的部分占多少
  std::vector<Vec3> screen;  // 有贴图时留着顶点在屏幕上的位置，以采样点计
};

inline constexpr float kDensity = 0.6f;  // 没写浓度时，用底色染色

// 场景写的优先，其次是文件里的，再次是默认值。文件里只要有一处透光，没写的部分就是不透光的底座
inline float ClearAmount(const SceneRefract& r, const Mesh& mesh, const Mesh::Part& part) noexcept {
  if (!r.on) return 0.0f;
  if (r.amount >= 0.0f) return std::min(1.0f, r.amount);
  return part.glass.on ? part.glass.amount : mesh.Transmits() ? 0.0f : 1.0f;
}

// 哪些部分透光。一处也没有时为空
inline std::vector<char> ClearParts(const SceneModel& m) {
  std::vector<char> out;
  if (!m.refract.on || m.mesh == nullptr || m.mesh->tracer == nullptr) return out;
  for (const Mesh::Part& p : m.mesh->parts) out.push_back(ClearAmount(m.refract, *m.mesh, p) > 0.0f ? 1 : 0);
  if (std::find(out.begin(), out.end(), char{1}) == out.end()) out.clear();
  return out;
}

}  // namespace suzu::render
