#pragma once

// 一种材质用到的贴图，以及在模型表面、底板上怎么取。取到的都是倍数，再乘上材质自己的数值

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "suzu/render/scene.h"
#include "texture_map.h"

namespace suzu::render {

struct SurfaceMaps {
  TextureRef base, normal, finish, occlusion, emission;  // finish 的 g 是粗糙度、b 是金属，occlusion 看 r，与 glTF 相同
  float relief = 1.0f, hollow = 1.0f;  // 凹凸、遮蔽的强弱
  float cutoff = -1.0f;                // 不小于 0 时，比它更透明的地方当作没有
  bool blend = false;                  // 按透明度混合
  // 铺在底板上时，材质自己的数值
  LinearColor tint{1.0f, 1.0f, 1.0f};
  float rough = 1.0f, metal = 1.0f;
  bool Any() const noexcept { return base || normal || finish || occlusion || emission; }
  LinearColor Mean() const noexcept { return base ? LinearColor{base.map->mean[0], base.map->mean[1], base.map->mean[2]} : LinearColor{1.0f, 1.0f, 1.0f}; }
};

// 表面上一点的贴图
struct SurfaceSkin {
  LinearColor base{1.0f, 1.0f, 1.0f}, emission{1.0f, 1.0f, 1.0f};
  float rough = 1.0f, metal = 1.0f, alpha = 1.0f;
  Vec3 bump{0.0f, 0.0f, 1.0f};  // 沿 u、沿 v 反方向、沿法线
  float scatter = 0.0f;         // 缩小后看不清的凹凸，折算成更粗糙
};
SurfaceSkin SkinAt(const SurfaceMaps& m, const TextureSpot& at, float relief) noexcept;
// 粗糙度再加上看不清的凹凸
float Roughen(float rough, float scatter) noexcept;

// 一个三角形上屏幕坐标到贴图坐标的换算，近大远小时也对得准
class TriangleMap {
 public:
  // screen 的 x、y 是屏幕上的位置，z 仍是模型自己的单位，unit 把屏幕长度换成它
  TriangleMap(const Mesh& mesh, const std::vector<Vec3>& screen, int tri, float perspective, float unit) noexcept;
  TextureSpot At(float x, float y, float step) const noexcept;
  // 把贴图里的凹凸转到模型表面上。n 朝观察者，y 向上
  Vec3 Bend(const Vec3& n, const Vec3& bump) const noexcept;

 private:
  float ax_ = 0.0f, ay_ = 0.0f;
  float u_[3], v_[3], q_[3];  // 起点的值、往右、往下的变化。u、v 已乘上 q
  Vec3 along_{}, down_{};     // u、v 变大的方向
};

// 一个像素里碰到的几个带贴图的三角形。每个只在中间取一次，不必每个采样点都取
struct PixelSkins {
  struct Spot {
    int tri = -1, part = -1, hits = 0;
    float x = 0.0f, y = 0.0f, nx = 0.0f, ny = 0.0f;
  };
  struct Look {
    LinearColor base{}, emission{};
    float nx = 0.0f, ny = 0.0f, rough = 0.0f, metal = 0.0f, weight = 0.0f;
  };
  std::array<Spot, 9> spots{};
  int count = 0;
  void Add(int tri, int part, float x, float y, float nx, float ny) noexcept {
    int i = count;
    while (i > 0 && spots[static_cast<size_t>(i - 1)].tri != tri) --i;
    if (i == 0 && count < static_cast<int>(spots.size())) i = ++count;
    Spot& s = spots[static_cast<size_t>(std::max(i, 1) - 1)];
    if (s.hits == 0) s.tri = tri, s.part = part;
    ++s.hits, s.x += x, s.y += y, s.nx += nx, s.ny += ny;
  }
  Look At(int i, const Mesh& mesh, const SceneModel& m, const std::vector<Vec3>& screen, int samples) const noexcept;
};

// 材质写的 texture：从 .glb 里取第一种带贴图的材质，铺在底板上。没有时返回 false
bool UseSurfaceMaps(const Mesh& mesh, SurfaceMaterial& out) noexcept;

// 取好的结果压紧了存，一个像素十几个字节。存的和现取的走同一条路，画出来一样
inline uint16_t Pack16(float v, float most = 1.0f) noexcept { return static_cast<uint16_t>(std::clamp(v / most, 0.0f, 1.0f) * 65535.0f + 0.5f); }
inline float Unpack16(uint16_t v, float most = 1.0f) noexcept { return static_cast<float>(v) * (most / 65535.0f); }
inline int16_t PackSigned(float v) noexcept { return static_cast<int16_t>(std::clamp(v, -1.0f, 1.0f) * 32767.0f); }
inline float UnpackSigned(int16_t v) noexcept { return static_cast<float>(v) * (1.0f / 32767.0f); }
inline uint8_t Pack8(float v) noexcept { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }
inline float Unpack8(uint8_t v) noexcept { return static_cast<float>(v) * (1.0f / 255.0f); }

// 底板上取过的地方，下次重画直接用
struct SlabSheet {
  struct Cell {
    std::array<uint16_t, 3> base{};
    std::array<int16_t, 2> bump{};
    uint8_t rough = 0, metal = 0, known = 0;
  };
  std::shared_ptr<const SurfaceMaps> maps;
  float x = 0.0f, y = 0.0f, size = 0.0f, relief = 0.0f, rough = 0.0f;
  int w = 0, h = 0;
  std::vector<Cell> at;
};

struct SheetRoom;

// 底板上铺开的贴图
class SlabMap {
 public:
  struct Look {
    LinearColor base{1.0f, 1.0f, 1.0f}, emission{1.0f, 1.0f, 1.0f};
    float nx = 0.0f, ny = 0.0f, rough = 0.0f, metal = 0.0f;
  };
  SlabMap(const SceneElement& e, int x0, int y0, int x1, int y1, SheetRoom* room);  // 整个形状占的像素
  explicit operator bool() const noexcept { return maps_ != nullptr; }
  bool Finished() const noexcept { return maps_ != nullptr && static_cast<bool>(maps_->finish); }  // 粗糙度和金属听贴图的
  Look At(int x, int y) noexcept;

 private:
  const SurfaceMaps* maps_ = nullptr;
  SlabSheet* sheet_ = nullptr;
  int x0_ = 0, y0_ = 0;
  float x_ = 0.0f, y_ = 0.0f, du_ = 0.0f, dv_ = 0.0f, relief_ = 1.0f, rough_ = 0.5f;
};

// 一个模型铺好贴图的样子，没动过就接着用
struct ModelSheet {
  struct Cell {
    uint16_t cover = 0;
    std::array<uint16_t, 3> base{};
    std::array<int16_t, 2> normal{};
    uint8_t rough = 0, metal = 0, mirror = 0, state = 0;
    float high = 0.0f;  // 比模型中心高多少，像素
  };
  enum State : uint8_t { kHit = 1, kTop = 2, kSkipped = 4 };  // kSkipped：被底板挡住，没有取
  SceneModel from{};
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0, samples = 0;
  int width = 0, height = 0;  // 当时的画布
  std::vector<Cell> at;
  std::vector<LinearColor> glow;  // 不发光时为空
};

struct SheetRoom {
  std::vector<SlabSheet> slabs;
  std::vector<std::shared_ptr<ModelSheet>> models;
};

}  // namespace suzu::render
