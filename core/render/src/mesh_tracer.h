#pragma once

// 光线与模型三角面求交。每份网格读入时建一次：查出哪些面围成实心、哪些只是一层薄片，再建四叉包围盒树。
// 不假设模型是凸的，也不信任面的朝向。顶点挪动（弯曲、拉长）时沿用同一棵树，只更新大小。

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "suzu/render/scene.h"

namespace suzu::render {

inline Vec3 operator+(const Vec3& a, const Vec3& b) noexcept { return Vec3{a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3& a, const Vec3& b) noexcept { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3& a, float k) noexcept { return Vec3{a.x * k, a.y * k, a.z * k}; }
inline float Dot(const Vec3& a, const Vec3& b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(const Vec3& a, const Vec3& b) noexcept { return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

class MeshTracer {
 public:
  struct Hit {
    float t = 0.0f, u = 0.0f, v = 0.0f;  // u、v 为第二、三个顶点的权重
    int tri = -1;
  };
  // shells 为假时不查哪些面围成实心，只用来挡光时够了
  static std::shared_ptr<const MeshTracer> Build(const Mesh& mesh, bool shells = true);
  // 三角形没变，只是顶点挪了位置
  std::shared_ptr<const MeshTracer> Moved(const Mesh& mesh) const;

  // 从 o 沿 d 往前最近的面，不算 skip。d 不必是单位长，t 按它的长度算
  bool Closest(const Vec3& o, const Vec3& d, int skip, Hit& out) const noexcept;
  // 从 o 走到 o + d 的一路上还剩多少光。pass 为模型每部分透过的比例，碰到全挡住的就停。
  // last 记着上次挡住的是哪一片，先试它，相邻的光线多半也被它挡住
  float Pass(const Vec3& o, const Vec3& d, const std::vector<float>& pass, int32_t& last) const noexcept;
  size_t Count() const noexcept { return face_.size(); }
  bool Solid(int tri) const noexcept { return (face_[static_cast<size_t>(tri)] & 1) != 0; }      // 与别的面围成实心
  bool Flipped(int tri) const noexcept { return (face_[static_cast<size_t>(tri)] & 2) != 0; }    // 顶点顺序算出的法线朝里
  int Part(int tri) const noexcept { return part_[static_cast<size_t>(tri)]; }
  bool Convex() const noexcept { return convex_; }  // 光线出去后不会再碰到自己
  bool Nested() const noexcept { return nested_; }  // 由好几块实心拼成，光线要多穿几层
  // 凸的、面不多时，从里面往外只要比每个面所在的平面谁更近，不必走树
  bool Quick() const noexcept { return !planes_.empty(); }
  bool Exit(const Vec3& o, const Vec3& d, Hit& out) const noexcept;

 private:
  struct Node {
    std::array<std::array<float, 4>, 3> lo, hi;
    std::array<int32_t, 4> child;  // 小于 0 为 ~leaves_ 的下标，kNone 为空
  };
  struct Leaf {
    std::array<std::array<float, 4>, 3> a, e1, e2;
    std::array<int32_t, 4> tri;
  };
  void Fill(const Mesh& mesh);
  void Inspect(const Mesh& mesh);

  std::vector<Node> nodes_;
  std::vector<Leaf> leaves_;
  struct Planes {
    std::array<float, 4> x, y, z, at;
    std::array<int32_t, 4> tri;
  };
  std::vector<Planes> planes_;
  std::vector<uint8_t> face_;
  std::vector<uint16_t> part_;
  bool convex_ = false, nested_ = false;
};

}  // namespace suzu::render
