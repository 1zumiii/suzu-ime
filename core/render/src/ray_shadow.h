#pragma once

// 光线追踪的阴影。灯写了 shadow 时，从看得见的表面往灯的发光面发射线，被模型挡住多少就暗多少：
// 灯和模型怎么动，影子就怎么转；灯越大、离得越远，边缘越软。
// 每几个像素算一格，放大时只取同一个面上的格子。灯和模型没动时接着用，表面变了只补变了的格子。

#include <cstdint>
#include <memory>
#include <vector>

#include "mesh_tracer.h"
#include "scene_crew.h"
#include "suzu/render/scene.h"

namespace suzu::render {

// 看得见的表面，各通道从 box 左上角起，一行 stride 个
struct ShadowGround {
  PixelArea box;
  int stride = 0, elements = 0;  // 形状的个数。top 小于 0 是候选框后面的模型，等于个数的是前面的模型
  const int32_t* top = nullptr;
  const float *alpha = nullptr, *nx = nullptr, *ny = nullptr, *deep = nullptr;  // deep 为离候选框表面多高，像素
};

class RayShadows {
 public:
  static bool Wanted(const Scene& s) noexcept;
  // 算好每一盏灯，返回明暗变了的范围。fresh 为表面变了的范围
  PixelArea Trace(const Scene& s, const ShadowGround& g, PixelArea fresh, Crew* crew);
  // 把一行里没被挡住的比例乘进 open，open 的下标是画布上的 x
  void Row(size_t light, int y, int x0, int x1, float* open) const noexcept;

 private:
  enum Kind : uint8_t { kNone, kBehind, kSlab, kFront };
  enum Look : uint8_t { kMixed, kLevel, kEven };  // 四周高低不一；是同一个面；同一个面而且明暗也一样
  struct Spot {
    float z = 0.0f, nx = 0.0f, ny = 0.0f;
    int16_t x = 0, y = 0;  // 取的是哪个像素
    uint8_t kind = kNone;
  };
  // 一个挡光的模型，已摆好姿势
  struct Caster {
    SceneModel from{};
    std::shared_ptr<const MeshTracer> tree;
    std::vector<float> pass;  // 每部分透过多少光
    Vec3 low{}, high{};       // 模型自己的包围盒
    Vec3 lo{}, hi{};          // 在画布上的包围盒
    float z = 0.0f;
  };
  struct Sheet {
    SceneLight light{};
    std::vector<float> open;
    std::vector<PixelArea> falls;  // 每个模型的影子最多落到哪里
    std::vector<uint8_t> look;   // 每格怎么放大
    std::vector<uint16_t> fine;  // 放大后每个像素没被挡住的比例
    bool on = false;
  };
  Caster Stand(const Scene& s, const SceneModel& m, const std::vector<Caster>& before);
  float Open(const Sheet& sheet, const Spot& at, int pattern, float unit) const noexcept;
  void Widen(Sheet& sheet, const ShadowGround& g, int y, int x0, int x1) const noexcept;
  static PixelArea Fall(const SceneLight& l, const Caster& c, float lowest) noexcept;

  int width_ = 0, height_ = 0, cell_ = 4, w_ = 0, h_ = 0;
  float unit_ = 1.0f;
  std::vector<Spot> spots_;
  std::vector<Caster> casters_;
  std::vector<Sheet> sheets_;
  std::vector<std::pair<std::shared_ptr<const Mesh>, std::shared_ptr<const MeshTracer>>> trees_;  // 同一份网格只建一次
};

}  // namespace suzu::render
