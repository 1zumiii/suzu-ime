#pragma once

// 场景主题：纯数据（JSON）。把布局器给出的面板、候选格、选中项绑定到材质、灯光和外部模型。
// 格式说明见 core/render/themes/README.md。

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/scene.h"
#include "suzu/render/scene_particles.h"
#include "suzu/render/scene_parts.h"

namespace suzu::render {

// 来回摆动。x、y 可以有不同相位，相差 90 度即为椭圆轨迹
struct SceneMotion {
  float x = 0.0f, y = 0.0f;
  float phase_x = 0.0f, phase_y = 0.0f;  // 弧度
  float period_s = 0.0f;                 // 0 = 静止
  float z = 0.0f, phase_z = 0.0f;        // 前后摆动，只有模型和光斑有。与 x 相差 90 度就是绕着转
};

// 明暗呼吸：在 1 ± amount 之间变化
struct ScenePulse {
  float amount = 0.0f;
  float phase = 0.0f;
  float period_s = 0.0f;
};

struct SceneSlot {
  bool enabled = false;
  SurfaceMaterial material{};  // thickness 为 dp
  ShapeKind shape = ShapeKind::kRoundedRect;
  float elevation = 0.0f;      // dp
  float lift = 0.0f;           // 向上抬起的距离，dp，文字一起移动
  SceneOutline outline{};      // width 为 dp
  float outline_speed = 0.0f;  // 弧度/秒
  SceneShadow shadow{};        // 长度为 dp
  SceneGlass glass{};          // thickness 为 dp
  SceneThemeSurfaceFx fx{};
};

struct SceneThemeLight {
  SceneAnchor anchor = SceneAnchor::kPanel;
  float u = 0.5f, v = 0.0f;  // 相对锚点矩形的比例位置
  float z = 60.0f;           // dp
  float width = 0.0f, height = 0.0f;
  LinearColor color{1.0f, 1.0f, 1.0f};
  float shadow = 0.0f;   // 光线追踪的阴影有多深，0 为没有
  SceneMotion motion{};  // 摆幅为锚点矩形的比例
  ScenePulse pulse{};
  ScenePartProps props{};
  int source = 0;  // 在主题文件列表里的序号；隐藏的不读入，所以可能不连续
};

// 模型或流星自带的灯，跟着它走
struct SceneThemeGlow {
  LinearColor color{0.0f, 0.0f, 0.0f};  // 黑色为没有
  float height = 14.0f;                 // 离表面的高度，dp；越高照得越散
  ScenePulse pulse{};
};

struct SceneThemeModel {
  std::shared_ptr<const Mesh> mesh;
  SceneAnchor anchor = SceneAnchor::kPanel;
  float u = 0.5f, v = 0.0f;
  float offset_x = 0.0f, offset_y = 0.0f;  // 再平移的固定距离，dp，不随面板大小变
  float size = 24.0f;    // 直径，dp
  Vec3 rotation{};       // 弧度
  Vec3 squash{1.0f, 1.0f, 1.0f};
  float bend_x = 0.0f, bend_z = 0.0f, perspective = 0.0f;  // 见 SceneModel
  Vec3 spin{};           // 弧度/秒
  float z = kModelFrontDepth;
  SceneMotion motion{};  // 摆幅为 dp
  SceneThemeGlow light{};
  float shadow = 0.0f;   // 投影浓度 [0, 1]
  float gem = 0.0f;
  float texture_relief = 1.0f;  // 见 SceneModel::relief
  bool texture_lay = false;     // 拉长时贴图照原来的疏密接着铺
  SceneRefract refract{};
  float bloom = 0.0f;
  float react = 0.0f;    // 弧度，见 SceneModel
  bool lit = true;
  ScenePartProps props{};
  int source = 0;
};

struct SceneThemeSprite {
  std::shared_ptr<const SpriteArt> art;
  SceneAnchor anchor = SceneAnchor::kPanel;
  float u = 0.5f, v = 0.5f;
  float offset_x = 0.0f, offset_y = 0.0f;  // dp
  float unit = 2.0f;      // 每格多大，dp
  float fps = 0.0f;
  float opacity = 1.0f, bloom = 0.0f;
  float z = kModelFrontDepth;
  SceneMotion motion{};   // 摆幅为 dp
  ScenePartProps props{};
  int source = 0;
};

// 中心 u、v 与半径均为锚点矩形的比例；ring 里的宽度、刻度、柔光为 dp
struct SceneThemeRing {
  SceneAnchor anchor = SceneAnchor::kPanel;
  float u = 0.5f, v = 0.5f;
  float half_u = 0.5f, half_v = 0.5f;
  SceneRing ring{};
  float speed = 0.0f;  // 弧度/秒
  float z = kRingDepth;
  SceneThemeGlow light{};  // 在每段的起点（流星的头），转到后面时渐渐熄灭
  float shadow = 0.0f;
  ScenePartProps props{};
  int source = 0;
};

struct SceneThemeHalo {
  SceneAnchor anchor = SceneAnchor::kPanel;
  float u = 0.5f, v = 0.5f;
  float half_u = 0.5f, half_v = 0.5f;
  float offset_x = 0.0f, offset_y = 0.0f;  // dp
  float size = 0.0f;                       // 大于 0 时改用固定直径，dp
  Rgba color{};
  float opacity = 1.0f;
  float z = kHaloDepth;
  SceneMotion motion{};  // 摆幅为 dp
  ScenePulse pulse{};
  ScenePartProps props{};
  int source = 0;
};

// 用户在主题之上的调整，对任何主题含义相同
struct SceneAdjust {
  float light = 1.0f;   // 灯光强度的倍数，不含环境光
  float shadow = 1.0f;  // 投影大小的倍数
  float speed = 1.0f;   // 动画速度的倍数，0 为静止
  bool recolor = false;
  Rgba panel{}, selected{};  // 替换底板（没有底板的主题为候选卡片）和选中框的颜色
  bool operator==(const SceneAdjust& o) const noexcept;
};

struct SceneTheme {
  std::string name;
  bool has_layout_template = false;  // 主题要求的排版模板，覆盖用户的设置
  RenderTemplateKind layout_template = RenderTemplateKind::kClassicBar;
  SceneSlot panel, header, item, selected;
  SceneSlot base;             // 实体边框，画在候选前面
  float base_grow = 0.0f;     // 含义同 SceneOutline::grow
  std::array<float, 4> base_sides{6.0f, 0.0f, 6.0f, 0.0f};  // 上、右、下、左的粗细，dp，0 为没有
  float base_corner = -1.0f;  // 边框外沿的圆角或切角，dp，-1 为按粗细自动
  bool base_fill = false;     // 同一种材质垫在候选卡片后面，填满卡片之间的缝
  bool base_pager = false;    // 右边那条加宽，把翻页箭头包进去
  SceneSlot pager;            // 翻页箭头的底板
  std::vector<SceneThemeLight> lights;
  std::vector<SceneThemeModel> models;
  std::vector<SceneThemeRing> rings;
  std::vector<SceneThemeHalo> halos;
  std::vector<SceneThemeSprite> sprites;
  std::vector<SceneThemeParticles> particles;
  float pixel_cell = 0.0f;  // 像素化的格子，dp，0 为不用
  float pixel_text = 0.0f;  // 每个字画成几格高，0 为文字照原样。格子随字号放大缩小
  int pixel_levels = 8;
  LinearColor ambient{};
  float glare = 0.0f;
  SceneEnvironment environment{};
  float contact = 0.0f;
  bool linear = false;      // 高动态范围，见 Scene
  float hdr = 0.0f;
  float frost = 0.0f;  // 底板透出多少背后模糊过的画面，见 ShowBackdrop
  Rgba panel_color{}, selected_color{};  // 主题自己的底板色与选中色，不透明度在 a
  Rgba header_color{};
  // 颜色跟随用户的配色和深浅色：平台总是用当前配色调用 Adjust。此时上面两种颜色的 a 恒为 255，
  // 材质的不透明度与用户颜色的不透明度相乘
  bool user_colors = false;
  std::map<std::string, Rgba> text;  // 键同 Palette 里的文字颜色字段
  std::shared_ptr<const PixelTheme> pixel;  // 像素装置，没有时为空
  SceneLayout layout{};
  SceneTransitions transitions{};
  bool HasStates() const noexcept;
  void NumberStates() noexcept;  // 给有状态的部件排号，读完主题后调用一次
  uint64_t serial = 0;  // 每读一次主题换一个，用来判断缓存还能不能用

  // 没有任何运动时，平台只需在内容变化时重画，不必开定时器
  bool Animated() const noexcept;
  // 有部件随选中、换选、翻页或出现变化时，最长的一次要多久，没有时为 0
  float ReactTail() const noexcept;
  void ApplyTextColors(Palette& palette) const;
  // 把间距放大到主题要求的大小，在排版之前调用
  void ApplyLayout(Appearance& appearance) const noexcept;
  // 颜色与主题自己的相同时保持原样；换了颜色的材质不再有渐变，颜色跟随用户的主题除外
  void Adjust(const SceneAdjust& a);
};

// 读取主题引用的模型文件；只会收到不含路径的文件名
using SceneAssetLoader = std::function<bool(const std::string& name, std::vector<uint8_t>& bytes)>;

// 未知键、越界数值、缺失引用一律报错（error 指明位置），不静默回退。
bool LoadSceneTheme(std::string_view json, const SceneAssetLoader& loader,
                    SceneTheme& out, std::string& error);

// 由外部工具建模的 .glb（glTF 2.0 二进制）。支持三角网格、节点变换、
// baseColorFactor / roughnessFactor / metallicFactor / emissiveFactor / KHR_materials_emissive_strength，
// 内嵌的 PNG、JPEG 贴图（底色、法线、粗糙度与金属、遮蔽、自发光）和 KHR_texture_transform，
// 以及透光的 KHR_materials_transmission、ior、volume、dispersion；
// 透光属性的贴图、骨骼、压缩扩展等不支持的内容会报错。
bool LoadGlbMesh(const uint8_t* data, size_t size, Mesh& out, std::string& error);

struct CanvasMargins {
  int left = 0, top = 0, right = 0, bottom = 0;
};

struct SceneFrame {
  Scene scene;
  int origin_x = 0, origin_y = 0;  // DisplayList 画布原点在场景画布中的位置
  bool clipped = false;            // 外扩放不下，四周被裁掉一些
  RectF solid{};                   // 伸到候选框外、不该压住光标的范围，原点同 DisplayList，没有时为空。带动效画时由 SceneClearance 量出
  int panel = -1;                  // 底板在 elements 里的下标，没有时为 -1
  int selected = -1;               // 选中框，同上
  bool settling = false;           // 换选过渡仍在进行，到位前需继续重画
  bool roomy = false;              // 由调用方设，BuildScene 不改：四周多留一些，部件小幅挪动时画布大小不变，不必整张重画
  CanvasMargins kept{};            // roomy 时上一次的留边
};

// 平台已在底板后面垫好模糊的背景时，在 BuildScene 之后调用，让底板按主题的 frost 变透。
// 平台做不到时不要调用，底板保持主题写的不透明度。
void ShowBackdrop(const SceneTheme& theme, SceneFrame& frame) noexcept;

// 画布大小不随 elapsed_s 变化。平台的画布有上限时传 max_pixels：超出时裁外扩，内容本身不动；0 为不限
bool BuildScene(const DisplayList& list, const SceneTheme& theme, float dpi_scale,
                double elapsed_s, SceneFrame& out, size_t max_pixels = 0, const SceneReactions* react = nullptr);

// 把 width × height 四周的留边按同一比例收到总像素不超过 max_pixels、边长不超过 8192，返回有没有动过
bool FitMargins(int width, int height, size_t max_pixels, CanvasMargins& m) noexcept;

// 编辑器点选和拖动用：场景里的一个部件。数值经 C ABI 传给设置页，只增不改。
enum class ScenePartKind : uint8_t { kLight = 1, kModel = 2, kRing = 3, kHalo = 4, kSprite = 5, kParticles = 6 };

struct ScenePart {
  ScenePartKind kind = ScenePartKind::kLight;
  int index = 0;        // 在主题文件对应列表里的序号
  bool behind = false;  // 整个画在底板后面
  float x = 0.0f, y = 0.0f;  // 静止时的中心，与 DrawCommand::rect 同一坐标
  float half_w = 0.0f, half_h = 0.0f;  // 灯光没有大小，为 0
  float tilt = 0.0f, stroke = 0.0f;    // 仅光环：倾斜（弧度）和线宽
  RectF anchor{};  // position 的比例相对这个矩形
};

// 按从下到上的顺序列出，不含隐藏的部件。
std::vector<ScenePart> CollectSceneParts(const DisplayList& list, const SceneTheme& theme, float dpi_scale);

// 平台后端画文字、标记前要向上移动的像素数：跟随被抬起的选中框
float SceneTextLift(const SceneTheme& theme, const DrawCommand& cmd, float dpi_scale) noexcept;

// 已由场景画掉、平台后端应跳过的指令（底板、描边、阴影）
bool SceneConsumes(const DrawCommand& cmd) noexcept;

}  // namespace suzu::render
