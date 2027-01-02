#pragma once

// 场景渲染：几何与渲染解耦。
// 参数化形状（SceneElement）和外部导入的网格（SceneModel）都先写成同一份逐像素表面数据
// （覆盖、法线、底色、粗糙度、自发光），再由同一套光照处理。渲染器不知道候选项，也不知道主题。
// 坐标与长度均为物理像素，颜色均为线性光，y 向下，z 朝向观察者。

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <tuple>
#include <vector>

#include "suzu/render/pixel_rig.h"
#include "suzu/render/scene_motion.h"
#include "suzu/render/stroke.h"
#include "suzu/render/types.h"

namespace suzu::render {

// 部件的深度，dp。候选框的表面为 0，数值大的在前。只决定谁挡住谁，不改变大小。
// 光环绕着自己的深度转：后半圈在 z - kRingReach，前半圈在 z + kRingReach
inline constexpr float kRingReach = 10.0f;
inline constexpr float kRingDepth = 0.0f, kHaloDepth = -20.0f;
inline constexpr float kModelFrontDepth = 5.0f, kModelBackDepth = -5.0f;
inline constexpr float kMaxDepth = 200.0f;

struct Vec3 {
  float x = 0.0f, y = 0.0f, z = 0.0f;
};

struct LinearColor {
  float r = 0.0f, g = 0.0f, b = 0.0f;
};

struct TexCoord {
  float u = 0.0f, v = 0.0f;
};
struct SurfaceMaps;  // 一种材质的贴图，见 src/surface_maps.h
struct SheetRoom;
struct ModelSheet;
struct ShadowGround;
class RayShadows;    // 光线追踪的阴影，见 src/ray_shadow.h

LinearColor ToLinear(Rgba c) noexcept;

// 盖在文字前面的玻璃上的一个像素：往哪里取样，盖住多少，染色多深，加多少光。八个数，四个一组转置着用
struct GlassPixel {
  float dx = 0.0f, dy = 0.0f, cover = 0.0f, tint = 0.0f;
  float split = 0.0f;  // 红比绿少偏、蓝比绿多偏的比例
  LinearColor light{};
};

// 模糊时反复使用的缓冲，免得每帧都向系统要内存
struct BlurRoom {
  std::vector<LinearColor> back;
  std::vector<float> sum;
};

enum class SurfaceTexture : uint8_t { kDots = 0, kSquare = 1, kHex = 2 };

struct SurfaceMaterial {
  LinearColor base{};
  float opacity = 1.0f;
  float roughness = 0.5f;   // 0 光滑、1 完全漫射
  LinearColor emission{};   // 可大于 1；有自发光的表面自动成为面光源
  float thickness = 0.0f;   // 决定边缘倒角宽度，以及自发光离底面的高度（越厚扩散越远）
  float grain = 0.0f;       // 表面微起伏 [0, 1]：磨砂、纸纹
  float reflect = 0.0f;     // [0, 1]：正对着时映出 SceneGlow 的强弱，像釉面或抛光金属；0 为普通表面，仅参数化形状
  float metal = 0.0f;       // [0, 1]：上亮下暗的反光和横向拉丝，仅参数化形状
  bool lit = true;          // 受不受光。不受光时就是底色本身，灯光、环境光和别处的自发光都不改变它
  // 线性渐变：沿 gradient_angle 从 base / emission 过渡到 *_end
  bool gradient = false;
  float gradient_angle = 0.0f;  // 弧度，0 为从左到右
  LinearColor base_end{}, emission_end{};
  // 两种以上的颜色或自己排的位置：stops 不为 0 时取这几个，首尾与 base、base_end 相同
  int stops = 0;
  std::array<LinearColor, 4> stop_base{}, stop_glow{};
  std::array<float, 4> stop_at{};
  // 规则纹理：底色在圆点或网线处提亮。间距为 0 时没有，画网时 dot_radius 是线宽的一半
  SurfaceTexture texture = SurfaceTexture::kDots;
  bool texture_front = false;  // 网挡在文字和光的前面：不发亮，只遮光，dot_strength 是遮掉多少
  float dot_spacing = 0.0f, dot_radius = 0.0f, dot_strength = 0.0f;
  bool dot_tint = false;       // 纹理有自己的颜色：按 dot_strength 换成这个颜色，不再提亮或遮光
  Rgba dot_color{0, 0, 0, 255};
  // 铺在参数化形状上的贴图，颜色乘上底色，为空时没有。一张横着占 map_size，从形状左上角再挪 map_x、map_y 的地方排起
  std::shared_ptr<const SurfaceMaps> maps;
  float map_size = 0.0f, map_x = 0.0f, map_y = 0.0f, map_relief = 1.0f;
};

// 沿形状内缘的描边，不受光照影响。颜色按过中心的线性渐变取，旋转 angle 即为流光
struct SceneOutline {
  float width = 0.0f;
  float opacity = 1.0f;
  float angle = 0.0f;
  int count = 0;
  std::array<Rgba, 4> colors{};
  bool placed = false;       // 每种颜色的位置取 stops，否则均匀排开
  std::array<float, 4> stops{};
  bool segmented = false;    // 边和角分别设置，粗细取 stroke，不看 width
  SegmentedStroke stroke{};
  float bloom = 0.0f;        // 向四周散出多少光，1 为按描边自己的亮度
  float grow = 0.0f;         // 粗细里有多少长在形状外面：0 内部、0.5 居中、1 外部
};

// 描边伸到形状外面多远
inline float OutlineReach(const SceneOutline& o) noexcept {
  return o.grow * (o.segmented ? *std::max_element(o.stroke.sides.begin(), o.stroke.sides.end()) : o.width);
}

// 自己指定的投影，不看灯光。on 时代替按高度算出来的那一份
struct SceneShadow {
  bool on = false;
  Rgba color{0, 0, 0, 255};
  float opacity = 0.35f;
  float blur = 8.0f;      // 向外散开多远
  float spread = 0.0f;    // 比形状大出多少
  float dx = 0.0f, dy = 3.0f;
};

// 罩在文字前面的一层玻璃，外形与它所在的形状相同
struct SceneGlass {
  float thickness = 0.0f;  // 边缘鼓起的宽度，也是中间的厚度；0 为没有
  float bend = 1.0f;       // 边缘把底下的画面折弯多少，1 为按玻璃的折射率
  float dispersion = 0.0f;  // [0, 1]：折弯时红绿蓝错开多少
  float shine = 1.0f;      // 表面映出的光的强弱
  float soft = 0.07f;      // [0, 1]：映出的光边界有多柔和
  float tint = 0.0f;       // [0, 1]：染上 color 多少，边缘更重
  LinearColor color{1.0f, 1.0f, 1.0f};
};

enum class ShapeKind : uint8_t {
  kRoundedRect = 0,
  kChamferRect = 1,
};

// 叠在形状表面的花样，不受光照，画在文字后面
struct SceneSurfaceFx {
  float line_spacing = 0.0f, line_width = 1.0f, line_strength = 0.0f, line_shift = 0.0f;  // 横线
  Rgba line_color{0, 0, 0, 255};
  float noise = 0.0f, noise_size = 1.0f;     // 雪花点：明暗幅度、每点多大
  uint32_t noise_seed = 0;
  float sweep = 0.0f, sweep_width = 0.3f, sweep_at = 0.5f, sweep_angle = 0.0f;  // 光带：宽和位置占形状的比例
  Rgba sweep_color{255, 255, 255, 255};
  bool Any() const noexcept { return (line_strength > 0.0f && line_spacing > 0.0f) || noise > 0.0f || sweep > 0.0f; }
};

struct SceneElement {
  ShapeKind shape = ShapeKind::kRoundedRect;
  RectF rect{};
  float corner = 0.0f;     // 四个角不同时是最大的那个
  bool split = false;      // 四个角各取 corners
  Corners corners{};
  RectF clip{};            // 不为空时再按这个外形裁一次：边框切了角，里面的东西不能从角上露出来
  float clip_corner = 0.0f;
  ShapeKind clip_shape = ShapeKind::kRoundedRect;
  RectF hole{};            // 不为空时中间挖空，只剩一圈。左右两边的内角分开
  float hole_left = 0.0f, hole_right = 0.0f;
  float elevation = 0.0f;  // 高出下方表面的距离，决定投影的偏移与软硬
  SurfaceMaterial material{};
  SceneOutline outline{};
  SceneShadow shadow{};
  SceneGlass glass{};
  SceneSurfaceFx fx{};
  float presence = 1.0f;   // [0, 1]：正在亮起或熄灭时小于 1，下面形状的描边按余下的比例透出来
};

// 倾斜的椭圆环：上半圈在后，下半圈在前。画法与描边相同，不受光照影响。
// count 段等分圆周，每段长 arc；radial 大于 0 时改画垂直于环的刻度。
struct SceneRing {
  float x = 0.0f, y = 0.0f, rx = 0.0f, ry = 0.0f;
  float tilt = 0.0f;       // 弧度
  float width = 1.0f;
  float radial = 0.0f;     // 刻度长度
  float glow = 0.0f;       // 向外的柔光宽度
  Rgba color{};
  float back = 1.0f, front = 1.0f;  // 两半圈的不透明度
  int count = 1;
  float start = 0.0f, arc = 6.2831853f;
  float trail = 0.0f;      // ±1：从 start 起反向变细变淡的拖尾；0 为均匀
  float z = kRingDepth;
  float shadow = 0.0f, lift = 0.0f;  // 前半圈落在下方形状上的软影：浓度 [0, 1]、离表面的高度
  float bloom = 0.0f;      // 同 SceneOutline
  float depth = 0.0f;      // [0, 1]：越远越细，并在 back 与 front 之间连续变淡；0 为两半圈各自均匀
};

// 椭圆柔光斑，默认垫在最后
struct SceneHalo {
  float x = 0.0f, y = 0.0f, rx = 0.0f, ry = 0.0f;
  Rgba color{};
  float opacity = 1.0f;
  bool moving = false;     // 每帧变化，不进缓存
  float z = kHaloDepth;
  bool selected = false;   // 跟着选中的候选
};

// 外部模型。坐标系与 glTF 一致：y 向上、z 朝观察者。
class MeshTracer;  // 求光线与三角面的交点，见 src/mesh_tracer.h
struct Mesh {
  // 文件自带的透光属性，只有场景写了 refract 才用得上
  struct Glass {
    bool on = false;
    float amount = 0.0f, ior = 1.5f, dispersion = 0.0f, density = -1.0f;  // density 小于 0 为没写
    LinearColor tint{1.0f, 1.0f, 1.0f};
    LinearColor stain{1.0f, 1.0f, 1.0f};  // 光进去时染一次，与走多远无关
  };
  struct Part {
    uint32_t first_index = 0;
    uint32_t index_count = 0;
    SurfaceMaterial material{};
    Glass glass{};
    std::shared_ptr<const SurfaceMaps> maps;
  };
  std::vector<Vec3> positions;
  std::vector<Vec3> normals;  // 为空时按三角面求法线
  std::vector<TexCoord> coords;  // 贴图坐标，一处贴图也没有时为空
  std::vector<uint32_t> indices;
  std::vector<Part> parts;
  float surface = 0.0f;  // 归一化后所有面的面积之和，用来估计画一遍要涂多少像素；0 为不知道
  bool glass_textured = false;  // 透光属性带贴图，画不了
  size_t texels = 0;            // 贴图合计多少像素
  std::shared_ptr<const MeshTracer> tracer;  // 有模型要折射时读主题时建好，共用这份网格的都用它
  bool Transmits() const noexcept { return std::any_of(parts.begin(), parts.end(), [](const Part& p) { return p.glass.on; }); }
};

// 透光的写法。小于 0 为没写：依次取模型文件里的值、默认值
struct SceneRefract {
  bool on = false;
  float amount = -1.0f;      // [0, 1]：多少光透过去，其余照底色漫反射
  float ior = -1.0f;         // 折射率
  float dispersion = -1.0f;  // [0, 1]：红绿蓝折射率拉开多少
  float density = -1.0f;     // 光走过模型的半径那么远，颜色染到 tint 的几成；可以大于 1
  bool tinted = false;
  LinearColor tint{};
};

struct SceneModel {
  std::shared_ptr<const Mesh> mesh;  // 顶点应已归一化到原点为中心、半径 1 的球内
  float x = 0.0f, y = 0.0f;          // 球心
  float radius = 0.0f;
  Vec3 rotation{};                   // 弧度，依次绕 x、y、z
  Vec3 squash{1.0f, 1.0f, 1.0f};     // 转之前三个方向各自的倍数
  float bend_x = 0.0f, bend_z = 0.0f;  // 底边不动，顶上往前、往右弯过去多少，弧度
  float perspective = 0.0f;          // [0, 1]：近大远小
  float z = kModelFrontDepth;        // 小于 0 时在所有形状之后（被遮住）
  float shadow = 0.0f, lift = 0.0f;  // 同 SceneRing
  float relief = 1.0f;               // 贴图里的凹凸放大几倍
  float gem = 0.0f;                  // [0, 1]：像宝石，各切面随朝向明暗分明、颜色更浓，转到合适角度时闪光
  SceneRefract refract{};            // 透光的部分按模型自己的三角面追踪光线，不再用 gem
  bool lit = true;                   // 同 SurfaceMaterial
  float react = 0.0f;                // 每换选一次绕竖轴多转多少，弧度
  float bloom = 0.0f;                // 按打完光之后的亮度散出多少光，亮的切面多，暗的几乎没有
  bool tight = false;                // 拉长过的模型不再近似球形，按顶点实际占的范围画
  float bright = 1.0f, opacity = 1.0f;                                   // 底色与自发光的倍数、整体不透明度
  LinearColor tint{1.0f, 1.0f, 1.0f}, glow{0.0f, 0.0f, 0.0f};            // 底色乘上 tint，再加上 glow 的自发光
};

// 贴图：几帧大小相同的小图，每格是调色板里的一种颜色，0 为透明。不受光照，按整格取色，不发虚
struct SpriteArt {
  int width = 0, height = 0;
  std::vector<Rgba> palette;                 // 第 0 种不用
  std::vector<std::vector<uint8_t>> frames;  // 按行存放
};
struct SceneSprite {
  std::shared_ptr<const SpriteArt> art;
  int frame = 0;
  float x = 0.0f, y = 0.0f;                  // 中心
  float half_w = 0.0f, half_h = 0.0f;        // 画多大
  float unit = 1.0f;                         // 两头每格多大，像素
  bool stretch_x = false, stretch_y = false, repeat = false;
  std::array<int, 2> cut_x{}, cut_y{};       // 中段的起止，格
  float angle = 0.0f;                        // 弧度
  bool flip = false;                         // 左右翻过来
  float opacity = 1.0f, bright = 1.0f, bloom = 0.0f;
  LinearColor tint{1.0f, 1.0f, 1.0f}, glow{0.0f, 0.0f, 0.0f};
  float z = kModelFrontDepth;                // 小于 0 时垫在候选框后面
};

// 整个画面按这么大的方格重新取色，文字除外
struct ScenePixelate {
  int cell = 0;      // 像素，小于 2 为不用
  int levels = 8;    // 明暗分成几级
};

struct SceneLight {
  Vec3 position{};
  float half_w = 0.0f, half_h = 0.0f;  // 都为 0 时是点光源
  LinearColor color{};                 // 已乘强度；1 表示正下方白色表面恰好为 1
  bool selected = false;               // 跟着选中的候选
  float shadow = 0.0f;                 // 模型挡住它时暗多少，0 为不追踪
};

// 模型、流星带着走的小灯：照亮附近的形状，流星的还照亮模型，不产生投影
struct SceneGlow {
  Vec3 position{};
  LinearColor color{};   // 含义同 SceneLight
  float reach = 0.0f;    // 到这么远平滑地减到零
  // 拖尾：从 position 起依次连成折线，整条都发光。k 为该点的亮度，折线上按比例过渡
  struct Point {
    float x = 0.0f, y = 0.0f, k = 0.0f;
    float around = 0.0f;  // 照模型时的亮度：绕到形状后面也照得到
  };
  float k = 1.0f;        // position 处的亮度
  float around = 0.0f;   // 同 Point；0 为不照模型
  int tail_count = 0;
  std::array<Point, 6> tail{};
};

// 表面映出的周围：上方的天光、下方的地面、斜上方的一扇窗和对侧的一条窄光。
// 只写成几个颜色，不用贴图：反射方向代进公式就是亮度，越粗糙边界越宽，所以不必预先模糊
struct SceneEnvironment {
  float intensity = 0.0f;  // 0 为没有，画面与不认识它时完全相同
  LinearColor sky{}, ground{}, window{};
  float turn = 0.0f;       // 窗的方位，弧度，0 为左上
  float size = 1.0f;       // 窗的大小，相对原来的倍数
  float soft = 0.0f;       // [0, 1]：在材质的粗糙度之外，再把映出的光抹开多少
};

// 一批粒子，长度为像素
enum class ParticleShape : uint8_t { kDot, kSquare, kSpark, kStar, kPetal, kPicture };
struct SceneParticle {
  float x = 0.0f, y = 0.0f;
  float half_w = 1.0f, half_h = 1.0f, angle = 0.0f;  // 火花条的头在 angle 的方向
  float opacity = 1.0f;
  Rgba color{};
  int frame = 0;
};
struct SceneParticles {
  ParticleShape shape = ParticleShape::kDot;
  std::shared_ptr<const SpriteArt> art;
  bool tint = false;                  // 贴图乘上粒子的颜色
  float soft = 0.0f, hollow = 0.0f;   // 边缘虚化；挖空，像气泡
  float bloom = 0.0f;
  float z = 0.0f;
  std::vector<SceneParticle> all;
};

struct Scene {
  int width = 0, height = 0;
  std::vector<SceneElement> elements;  // 自下而上
  std::vector<SceneModel> models;
  // 可以没有灯：表面按环境光原色显示，不压缩亮部，投影按正上方的柔光算
  std::vector<SceneLight> lights;
  std::vector<SceneGlow> glows;
  std::vector<SceneHalo> halos;        // 深度相同时由远及近，光环和模型也是
  std::vector<SceneRing> rings;
  std::vector<SceneSprite> sprites;    // 深度相同时后面的盖住前面的
  std::vector<SceneParticles> particles;  // 同上，与贴图深度相同时在贴图前面
  ScenePixelate pixelate{};
  LinearColor ambient{};
  float glare = 0.0f;  // 强光在镜头里的泛光
  SceneEnvironment environment{};
  float contact = 0.0f;  // [0, 1]：高处的边缘在旁边低处压出的暗
  float see_through = 0.0f;  // 底板透出背后的比例，大于 0 时底板底下不画它自己的投影
  float bloom_unit = 1.0f;  // 泛光的 1 dp 合多少像素
  std::shared_ptr<const PixelFrame> pixel;  // 像素装置，叠在其余内容之上
  SceneTextSlide text_slide{};              // 换选滑动时按选中框给文字分色
  // 高动态范围：在线性浮点里合成到最后再压缩亮部。hdr 为高光能用掉屏幕多少余量，0 为只做线性合成
  bool linear = false;
  float hdr = 0.0f;
};

// 环（含倾斜、柔光、刻度）占的范围，相对圆心。只画一段弧时只算那一段；turning 为真（会旋转）时按整圈算，范围不随时间变
RectF SceneRingBounds(const SceneRing& r, bool turning) noexcept;

// 投影与模型在形状之外需要的留边
float SceneElementMargin(const SceneElement& e, const std::vector<SceneLight>& lights) noexcept;

// 一块像素，不含 x1、y1
struct PixelArea {
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool Empty() const noexcept { return x1 <= x0 || y1 <= y0; }
  PixelArea Meet(const PixelArea& o) const noexcept { return PixelArea{x0 > o.x0 ? x0 : o.x0, y0 > o.y0 ? y0 : o.y0, x1 < o.x1 ? x1 : o.x1, y1 < o.y1 ? y1 : o.y1}; }
  bool operator==(const PixelArea& o) const noexcept { return x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1; }
  bool Holds(const PixelArea& o) const noexcept { return o.Empty() || (o.x0 >= x0 && o.y0 >= y0 && o.x1 <= x1 && o.y1 <= y1); }
  void Add(const PixelArea& o) noexcept {
    if (o.Empty()) return;
    if (Empty()) *this = o;
    x0 = o.x0 < x0 ? o.x0 : x0, y0 = o.y0 < y0 ? o.y0 : y0, x1 = o.x1 > x1 ? o.x1 : x1, y1 = o.y1 > y1 ? o.y1 : y1;
  }
};

class Crew;

// 长期持有，缓冲区反复使用。几何、材质不变时只重算灯光；只有不发光的前景模型在动时，
// 只重画模型所在的一块。环、光斑和描边每帧叠加，不影响缓存。
// 主题可能来自别人：模型占的像素太多时减少采样，光环太多太宽时收窄柔光，不让一帧无限变慢。
class SceneRenderer {
 public:
  // 输出 sRGB 预乘 PBGRA。尺寸非法时返回 false。
  bool Render(const Scene& scene, std::vector<uint8_t>& out_pbgra);
  // 缩到 1/cell 画，不放大回来，w、h 为图的大小。每格只取一次色，没有文字
  bool RenderSmall(const Scene& scene, int cell, int& w, int& h, std::vector<uint8_t>& out_pbgra);
  // 上一次 Render 是否重算了几何与自发光
  bool LastFrameRebaked() const noexcept { return rebaked_; }
  // 屏幕现在最亮能到白色的几倍，1 为普通输出。只对 hdr 打开的场景有用
  void SetHeadroom(float v) noexcept { headroom_ = v > 1.0f ? v : 1.0f; }
  // 分几个线程画，1 为只用调用它的那个。画出来的都一样；省时间不省电，放大编辑时才值得
  void SetThreads(int n);
  // 下一次只重画这一块（画布像素），其余留着上一帧的样子。传空的为整张重画。上一帧大小不同、像素化或像素装置时仍画整张
  void SetView(int x0, int y0, int x1, int y1) noexcept { asked_ = PixelArea{x0, y0, x1, y1}; }
  // 上一次 Render 里光最亮到白色的几倍。没打开 hdr 时为 0
  float Peak() const noexcept { return peak_; }
  // 不为空时代替 out_pbgra（那时它是空的）：预乘 RGBA，半精度，sRGB 曲线，可以大于 1
  const std::vector<uint16_t>& Extended() const noexcept { return extended_; }

 private:
  using Box = PixelArea;
  // 逐像素表面数据，按通道分开存放；行宽补齐到 4 的倍数，便于四路并行
  struct Surface {
    std::vector<float> r, g, b;            // 底色，预乘 alpha
    std::vector<float> nx, ny, nz;         // 光栅化时预乘 alpha，Resolve 后为单位法线
    std::vector<float> rough;              // 同上；Resolve 后存 GGX 的 α²
    std::vector<float> alpha, inv_alpha;
    std::vector<float> flat;               // 不受光的比例，预乘 alpha
    std::vector<float> metal, mirror;      // 金属的比例、正对着时的反射率，预乘 alpha。场景没有环境时为空
    std::vector<int32_t> top;              // 最上层形状的下标，模型为 elements.size()
    std::vector<float> deep;              // 离候选框表面多高，像素。没有灯要追踪阴影时为空
    void Reset(size_t count, bool reflects, bool raised = false);
    void Clear(size_t from, size_t to);
    // 模型盖上来之前要留底的通道
    template <class Fn>
    void EachChannel(Fn&& fn) {
      for (std::vector<float>* v : {&r, &g, &b, &nx, &ny, &rough, &alpha, &flat}) fn(*v);
      if (!metal.empty()) fn(metal), fn(mirror);
      if (!deep.empty()) fn(deep);
    }
  };
  // 一个像素上的材质，写进 Surface 之前
  struct Finish {
    float rough = 0.5f, metal = 0.0f, mirror = 0.04f;
    bool lit = true;
  };
  // 一个发光的形状或模型，缓冲只覆盖它自己的范围
  struct Emitter {
    float height = 0.0f;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool seen = true;  // false 为只照亮别处，自己由别的步骤画
    std::vector<LinearColor> light;
    bool Contains(int x, int y) const noexcept { return x >= x0 && x < x1 && y >= y0 && y < y1; }
    LinearColor& At(int x, int y) noexcept { return light[static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0)]; }
    const LinearColor& At(int x, int y) const noexcept {
      return light[static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0)];
    }
  };

  static Box Fit(const RectF& r, const Scene& s) noexcept;
  Box SolidBox(const Scene& s) const;
  // 模型画出来占哪些像素，左右对齐到 4 的倍数。grow 为放大几倍，pad 为再加几个像素
  static Box ModelBox(const Scene& s, const SceneModel& m, float grow = 1.0f, float pad = 0.0f);
  // surface_ 只留形状和模型碰得到的一块，周围大片的空白不占内存也不参与计算
  size_t SurfaceRow(int y) const noexcept { return static_cast<size_t>(y - solid_.y0) * static_cast<size_t>(stride_) - static_cast<size_t>(solid_.x0); }  // 加上 x 就是下标
  size_t SurfaceAt(int x, int y) const noexcept { return SurfaceRow(y) + static_cast<size_t>(x); }
  int TopAt(int x, int y) const noexcept { return x >= solid_.x0 && x < solid_.x1 && y >= solid_.y0 && y < solid_.y1 ? surface_.top[SurfaceAt(x, y)] : -1; }
  void Bake(const Scene& s);
  void Lay(const Scene& s, const Box& area);
  bool RebakePart(const Scene& s);
  bool RebakeModels(const Scene& s);
  void RasterElement(const Scene& s, int index, Box area);
  void RasterModel(const Scene& s, int index);
  void RasterMapped(const Scene& s, int index);   // 有贴图的模型
  std::shared_ptr<ModelSheet> LayModel(const Scene& s, const SceneModel& m, const std::vector<Box>& hidden, bool glows, float most);
  static std::vector<Box> Solids(const Scene& s, size_t from);
  static bool Within(const std::vector<Box>& all, int x, int y) noexcept {
    return std::any_of(all.begin(), all.end(), [=](const Box& b) { return x >= b.x0 && x < b.x1 && y >= b.y0 && y < b.y1; });
  }
  void Cover(int x, int y, float k, const LinearColor& base, float nx, float ny, const Finish& finish,
             int top, bool on_top, float deep = 0.0f) noexcept;
  Emitter& AddEmitter(float height, int x0, int y0, int x1, int y1);
  void Spread(const Scene& s);
  void Resolve(const Scene& s, Box area);
  void Occlude(const Scene& s, Box area);
  void Reflect(const Scene& s, Box area);
  void SaveBehindModels(const Scene& s);
  bool RepaintModels(const Scene& s);
  bool RenderCoarse(const Scene& s, std::vector<uint8_t>& out);
  template <class P>
  void DrawSprites(const Scene& s, bool front, std::vector<P>& out);
  template <class P>
  void DrawSprite(const Scene& s, const SceneSprite& p, bool front, std::vector<P>& out);
  template <class P>
  void DrawParticles(const Scene& s, const SceneParticles& g, bool front, std::vector<P>& out);
  template <class P>
  void DrawOutline(const Scene& s, int index, std::vector<P>& out);
  // 谁在前谁在后。models 从后到前；separate 标出可以单独重画的模型：在最前面，且不照亮别处
  struct Order {
    std::vector<int> models;
    std::vector<char> behind, separate;
    bool operator==(const Order& o) const noexcept { return models == o.models && behind == o.behind && separate == o.separate; }
  };
  static Order Sort(const Scene& s);
  // 光环、光斑叠到成图上的方式。夹在模型之间时，below 给出每个像素里它下面的表面还露出多少
  struct Overlay {
    bool under = false;             // 垫在候选框后面
    const float* hide = nullptr;    // 前面：被更靠前的模型挡住的比例
    const float* show = nullptr;    // 后面：更靠后的模型露出来的比例
    float* through = nullptr;       // 后面：已画的光环、光斑还透过多少
  };
  template <class P>
  void DrawRing(const Scene& s, const SceneRing& r, float glow, bool front, const Overlay& how, std::vector<P>& out);
  template <class P>
  void DrawHalo(const SceneHalo& h, const Box& view, const Box& area, const Overlay& how, std::vector<P>& out);
  template <class P, class C>
  static void Blend(const Overlay& how, size_t at, P* o, const C& c, float k, float bias) noexcept;
  template <class P>
  void DrawShadow(const Scene& s, int index, std::vector<P>& out);
  template <class P>
  void DrawOverlays(const Scene& s, float glow, std::vector<P>& out);
  template <class P>
  void Compose(const Scene& s, float glow, bool blooms, std::vector<P>& out);
  template <class P>
  void Cap(const Scene& s, std::vector<P>& out);  // 文字和盖在文字前面的
  float Brightest(const Scene& s) const noexcept;  // 这一帧最亮能到白色的几倍，大于 1 时输出半精度
  void Develop(const Scene& s, std::vector<uint8_t>& out);  // 线性画布换成成图
  bool Frame(const Scene& s, const std::vector<uint8_t>& out);
  void CastSoftShadows(const Scene& s);
  void CoverRow(const Scene& s, int y, std::vector<float>& row, bool clear = false) const;  // clear：连透光的部分一起算
  bool Settled(const Scene& s, bool exact) const noexcept;
  void Settle(const Scene& s, Box area, bool exact);
  void Shade(const Scene& s, bool exact, bool blooms, std::vector<uint8_t>& image);
  bool StartBloom(const Scene& s);
  void AddBright(int x, int y, const LinearColor& c, float k) noexcept;
  void AddBrightModel(int x, int y, const LinearColor& lit, float k) noexcept;
  bool BloomRow(const Scene& s, int y, std::vector<float>& row) const;
  template <class P>
  void AddBloom(const Scene& s, std::vector<P>& out);
  bool Mixed(const Scene& s, float depth, std::vector<float>& mask) const;

  // 一层玻璃算好的样子：每个像素从哪里取样、加多少光
  struct GlassShell {
    // 算它时的外形、玻璃、环境和画布，都没变就接着用
    SceneElement from{};
    SceneEnvironment env{};
    int width = 0, height = 0;
    float unit = 0.0f;
    Box box;
    std::vector<GlassPixel> at;
  };
  static void ShapeGlass(const Scene& s, const SceneElement& e, GlassShell& shell);
  static bool StillFits(const Scene& s, const SceneElement& e, const GlassShell& shell) noexcept;
  template <class P>
  void DrawGlass(const Scene& s, std::vector<P>& out);

  // 透光的模型，见 scene_refract.cpp。画在打好光的成图上，此时它后面的东西都已画完
  struct MeshTile;
  struct RefractCache;
  class RefractPainter;
  static bool RasterMesh(const Scene& s, const SceneModel& m, int samples, MeshTile& tile, const MeshTracer* shell, Crew* crew);  // 有 shell 时跳过实心背面
  void PlanRefraction(const Scene& s);
  template <class P>
  void DrawRefraction(const Scene& s, int index, std::vector<P>& out);

  std::shared_ptr<Crew> crew_;
  int threads_ = 1;
  Box asked_, view_, near_view_;  // 要画的一块；near_view_ 再加上会散到或折射到它里面的四周。左右都是 4 的倍数
  int shown_w_ = 0, shown_h_ = 0;  // 上一帧的大小
  std::vector<uint8_t> draft_;    // 只重画一块时先画在这里
  Scene baked_;
  std::vector<GlassShell> glass_;
  // 各步骤画在 8 位成图上，或者线性画布上（见 scene_linear.h）
  using Canvases = std::tuple<std::vector<uint8_t>, std::vector<float>>;
  Canvases under_glass_;
  std::vector<float> canvas_;
  std::vector<uint16_t> extended_;
  float headroom_ = 1.0f, peak_ = 0.0f;
  Order order_;
  // 每个模型盖住了多少，只覆盖它自己的范围
  struct ModelCover {
    Box box;
    std::vector<float> k;
    std::shared_ptr<MeshTile> tile;  // 有透光的部分时留着，打完光再画
  };
  std::vector<ModelCover> model_cover_;
  std::shared_ptr<RefractCache> refract_;
  std::vector<LinearColor> soft_shadow_;  // 模型与光环的投影，1/4 分辨率，只用 r；没有时为空
  std::vector<LinearColor> bright_;       // 发亮的地方，1/4 分辨率，线性；没有泛光时为空
  int bright_w_ = 0;
  // 泛光用的缓冲，每帧反复使用
  struct BloomRoom {
    BlurRoom room;
    std::vector<LinearColor> source, sum, half, wide, one;
  };
  BloomRoom bloom_;
  std::vector<LinearColor> low_shadow_;  // 抹开之前的影子
  bool valid_ = false;
  bool rebaked_ = false;
  Box solid_;       // surface_ 的范围，左右边界是 4 的倍数
  int stride_ = 0;  // solid_ 的宽
  Surface surface_;
  std::vector<float> steady_r_, steady_g_, steady_b_;  // 自发光 + 环境光 + 自发光照到的表面
  // 打好光的颜色、投影和换好的 8 位底图，灯和形状都没动时接着用，见 scene_shade.cpp
  struct Settling {
    bool valid = false, exact = false, linear = false;
    int width = 0, height = 0;
    float see_through = 0.0f;
    std::vector<SceneLight> lights;
    std::vector<float> casts;  // 每个形状投影时离面多高，不投影的为 0
  };
  Settling settled_;
  Box changed_;  // 这一帧表面变了的范围
  std::vector<float> lit_r_, lit_g_, lit_b_, drop_;
  Box drop_box_;  // drop_ 的范围
  std::vector<uint8_t> plain_;
  // 画布上每一行画过哪些列
  struct Spans {
    std::vector<std::pair<int, int>> rows;
    void Reset(int height) { rows.assign(static_cast<size_t>(height), {0, 0}); }
    void Add(int y, int x0, int x1) noexcept {
      if (x1 <= x0 || static_cast<size_t>(y) >= rows.size()) return;
      std::pair<int, int>& r = rows[static_cast<size_t>(y)];
      if (r.second <= r.first) r = {x0, x1};
      else r = {x0 < r.first ? x0 : r.first, x1 > r.second ? x1 : r.second};
    }
    void Add(const Box& b) noexcept {
      for (int y = b.y0; y < b.y1; ++y) Add(y, b.x0, b.x1);
    }
  };
  Spans touched_;
  std::vector<Emitter> emitters_;
  // 自发光扩散的结果（1/4 分辨率）和能照到的范围
  std::vector<LinearColor> irradiance_, glare_;
  Box reach_;
  // 不发光的前景模型盖住之前的表面，供模型转动时还原
  Box under_;
  std::vector<float> under_surface_;
  std::vector<int32_t> under_top_;
  std::vector<LinearColor> under_light_;
  // 不动的光斑合成好的一层
  Canvases halo_layer_;
  Box halo_box_;  // 这一层的范围
  bool halo_wide_ = false;  // 这一层画在线性画布上，换了格式要重画
  std::vector<SceneHalo> halo_key_;
  std::vector<float> coverage_;
  std::vector<std::pair<int, int>> spans_;  // 光环在每一行碰到的列
  int samples_ = 3;                         // 网格每轴超采样数
  std::shared_ptr<RayShadows> rays_;       // 没有灯要追踪阴影时为空
  PixelArea TraceShadows(const Scene& s);
  ShadowGround Shaded(const Scene& s) const noexcept;
  std::shared_ptr<SheetRoom> sheets_;      // 铺好的贴图，没动过就接着用，没有贴图时为空
  PixelPainter pixel_;
  PixelInk ink_;
  std::unique_ptr<SceneRenderer> coarse_;   // 像素化时先在小画布上画
  std::vector<uint8_t> coarse_out_;
  bool hard_ = false;                       // 小画布上不抹边

 public:
  void SetInk(PixelInk ink) {
    ink.Measure();
    ink_ = ink;
    pixel_.SetInk(std::move(ink));
  }
};

}  // namespace suzu::render
