#pragma once

// 场景渲染：几何与渲染解耦。
// 参数化形状（SceneElement）和外部导入的网格（SceneModel）都先写成同一份逐像素表面数据
// （覆盖、法线、底色、粗糙度、自发光），再由同一套光照处理。渲染器不知道候选项，也不知道主题。
// 坐标与长度均为物理像素，颜色均为线性光，y 向下，z 朝向观察者。

#include <cstdint>
#include <memory>
#include <vector>

#include "suzu/render/types.h"

namespace suzu::render {

struct Vec3 {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};

struct LinearColor {
  float r = 0.0f, g = 0.0f, b = 0.0f;
};

LinearColor ToLinear(Rgba c) noexcept;

struct SurfaceMaterial {
  LinearColor base{};
  float opacity = 1.0f;
  float roughness = 0.5f;   // 0 光滑、1 完全漫射
  LinearColor emission{};   // 可大于 1；有自发光的表面自动成为面光源
  float thickness = 0.0f;   // 决定边缘倒角宽度，以及自发光离底面的高度（越厚扩散越远）
  float grain = 0.0f;       // 表面微起伏 [0, 1]：磨砂、纸纹
};

enum class ShapeKind : uint8_t {
  kRoundedRect = 0,
  kChamferRect = 1,
};

struct SceneElement {
  ShapeKind shape = ShapeKind::kRoundedRect;
  RectF rect{};
  float corner = 0.0f;
  float elevation = 0.0f;  // 高出下方表面的距离，决定投影的偏移与软硬
  SurfaceMaterial material{};
};

// 外部模型。坐标系与 glTF 一致：y 向上、z 朝观察者。
struct Mesh {
  struct Part {
    uint32_t first_index = 0;
    uint32_t index_count = 0;
    SurfaceMaterial material{};
  };
  std::vector<Vec3> positions;
  std::vector<Vec3> normals;  // 为空时按三角面求法线
  std::vector<uint32_t> indices;
  std::vector<Part> parts;
};

struct SceneModel {
  std::shared_ptr<const Mesh> mesh;  // 顶点应已归一化到原点为中心、半径 1 的球内
  float x = 0.0f, y = 0.0f;          // 球心
  float radius = 0.0f;
  Vec3 rotation{};                   // 弧度，依次绕 x、y、z
  bool behind = false;               // true 画在所有形状之后（被遮住）
};

struct SceneLight {
  Vec3 position{};
  float half_w = 0.0f, half_h = 0.0f;  // 都为 0 时是点光源
  LinearColor color{};                 // 已乘强度；1 表示正下方白色表面恰好为 1
};

struct Scene {
  int width = 0, height = 0;
  std::vector<SceneElement> elements;  // 自下而上
  std::vector<SceneModel> models;
  std::vector<SceneLight> lights;
  LinearColor ambient{};
  float glare = 0.0f;  // 强光在镜头里的泛光
};

// 投影与模型在形状之外需要的留边
float SceneElementMargin(const SceneElement& e, const std::vector<SceneLight>& lights) noexcept;

// 长期持有：几何、材质不变时只重算灯光，缓冲区反复使用。
class SceneRenderer {
 public:
  // 输出 sRGB 预乘 PBGRA。尺寸非法时返回 false。
  bool Render(const Scene& scene, std::vector<uint8_t>& out_pbgra);
  // 上一次 Render 是否重算了几何与自发光
  bool LastFrameRebaked() const noexcept { return rebaked_; }

 private:
  // 逐像素表面数据，按通道分开存放；行宽补齐到 4 的倍数，便于四路并行
  struct Surface {
    std::vector<float> r, g, b;            // 底色，预乘 alpha
    std::vector<float> nx, ny, nz;         // 光栅化时预乘 alpha，Resolve 后为单位法线
    std::vector<float> rough;              // 同上；Resolve 后存 GGX 的 α²
    std::vector<float> alpha, inv_alpha;
    std::vector<int32_t> top;              // 最上层形状的下标，模型为 elements.size()
    void Reset(size_t count);
  };
  // 一个发光的形状或模型，缓冲只覆盖它自己的范围
  struct Emitter {
    float height = 0.0f;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<LinearColor> light;
    bool Contains(int x, int y) const noexcept { return x >= x0 && x < x1 && y >= y0 && y < y1; }
    LinearColor& At(int x, int y) noexcept { return light[static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0)]; }
    const LinearColor& At(int x, int y) const noexcept {
      return light[static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0)];
    }
  };

  void Bake(const Scene& s);
  void RasterElement(const Scene& s, int index);
  void RasterModel(const Scene& s, const SceneModel& m);
  void Cover(int x, int y, float k, const LinearColor& base, float nx, float ny, float rough,
             int top) noexcept;
  Emitter& AddEmitter(float height, int x0, int y0, int x1, int y1);
  void Resolve(const Scene& s);

  Scene baked_;
  bool valid_ = false;
  bool rebaked_ = false;
  int stride_ = 0;
  Surface surface_;
  std::vector<float> steady_r_, steady_g_, steady_b_;  // 自发光 + 环境光 + 自发光照到的表面
  std::vector<Emitter> emitters_;
};

}  // namespace suzu::render
