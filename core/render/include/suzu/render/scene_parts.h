#pragma once

// 部件的通用属性：挂在哪、两头不动只拉中间、平时与选中两种样子、出现换选翻页时的动作、沿路线走。
// 五种部件都用这一套。路线和伸缩只有模型、贴图有，灯光不能每个候选各挂一盏。代码不认识具体主题。

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "suzu/render/scene.h"
#include "suzu/render/scene_motion.h"

namespace suzu::render {

struct DisplayList;

// 挂在哪。每个候选、翻页箭头、拼音行不存在时，挂在上面的部件不画
enum class SceneAnchor : uint8_t { kPanel = 0, kSelected = 1, kItem = 2, kPager = 3, kHeader = 4 };

// 相对平时样子的变化。默认值就是没有变化，按比例混合时从它出发
struct ScenePose {
  float dx = 0.0f, dy = 0.0f;  // dp
  Vec3 turn{};                 // 弧度
  float scale = 1.0f;
  Vec3 squash{1.0f, 1.0f, 1.0f};  // 三个方向各自的倍数，贴图只看横竖
  float bend_x = 0.0f, bend_z = 0.0f;  // 弧度，只有模型看，见 SceneModel
  float bright = 1.0f;         // 底色与自发光的倍数
  float opacity = 1.0f;
  LinearColor tint{1.0f, 1.0f, 1.0f};  // 底色乘上它
  LinearColor glow{0.0f, 0.0f, 0.0f};  // 另外加上的自发光
};
ScenePose BlendPose(const ScenePose& p, float k) noexcept;        // k 为 0 是不变，1 是 p，可以略微超出
ScenePose MixPose(const ScenePose& a, const ScenePose& b, float k) noexcept;  // 从 a 到 b
ScenePose Compose(const ScenePose& a, const ScenePose& b) noexcept;

// 某件事发生时演一次：换选、翻页是去到 pose 再回来，出现是从 pose 回到平时
struct SceneAction {
  bool on = false;
  ScenePose pose{};
  float rise = 0.1f, fall = 0.25f, delay = 0.0f;  // 秒
  float stagger = 0.0f;       // 挂在每个候选上时，后一个比前一个晚多少秒
  bool directional = false;   // 往回换选、往回翻页时，横移和转动反过来
  SceneSelectFeel feel = SceneSelectFeel::kSmooth;
};

// 沿着所挂矩形的一条边，或绕着四边走
struct SceneRoute {
  enum class Along : uint8_t { kNone, kTop, kBottom, kLeft, kRight, kAround };
  Along along = Along::kNone;
  float period_s = 6.0f;
  bool back = true;     // 走到头再走回来；false 为回到起点重走
  bool flip = false;    // 往回走时左右翻过来
  float inset = 0.0f;   // 两头各留多少，dp
  float start = 0.0f;   // 从哪里起步，[0, 1]
  bool Moves() const noexcept { return along != Along::kNone && period_s > 0.0f; }
};

// 按所挂矩形的大小伸缩：两头原样，只拉中间
struct SceneStretch {
  bool x = false, y = false;
  float fit_x = 1.0f, fit_y = 1.0f;  // 目标大小是矩形的几倍，再加上 pad
  float pad_x = 0.0f, pad_y = 0.0f;  // dp
  std::array<float, 2> cut_x{0.4f, 0.6f}, cut_y{0.4f, 0.6f};  // 中段的起止，占原来大小的比例
  bool repeat = false;               // 中段重复排列，不拉长
  bool Active() const noexcept { return x || y; }
};

// 什么时候换状态。kLeave 只对挂在每个候选上的部件有用：这一格不再选中。kType 是候选变了而没有翻页
enum class SceneCue : uint8_t { kAppear, kSelect, kLeave, kPage, kType, kEnd, kAfter };
struct ScenePartState {
  std::string name;
  ScenePose pose{};
  float ease = 0.12f;  // 换到这个状态用多久，秒
  SceneSelectFeel feel = SceneSelectFeel::kSmooth;
  std::vector<int> frames;  // 贴图依次放哪几帧，空为全部
  float fps = -1.0f;        // 小于 0 用贴图自己的
  bool loop = true;         // false 为停在最后一帧
};
struct SceneStateMove {
  int from = -1;  // -1 为任意状态
  SceneCue cue = SceneCue::kAfter;
  float after = 0.0f;  // 秒
  int to = 0;
};

struct ScenePartProps {
  int when = 0;            // 1 只在横排、2 只在竖排时画
  bool has_selected = false;
  ScenePose selected{};    // 挂在每个候选上时，选中那格的样子
  float ease = 0.12f;      // 平时与选中之间过渡多久，秒
  float follow = 0.0f;     // 挂在选中的候选上时，换选后用多久跟过去，秒，0 为立刻到
  std::array<SceneAction, kSceneEvents> actions{};
  SceneRoute route{};
  SceneStretch stretch{};
  std::vector<ScenePartState> states;  // 第一个是起始状态，见 scene_states.h
  std::vector<SceneStateMove> moves;
  int machine = -1;        // 有状态的部件里排第几
  bool StatesMove(int frames, float fps) const noexcept;  // 不操作时也会变
  bool Reacts() const noexcept;
  float Tail() const noexcept;    // 一次变化最多要演多久
  float ReachX() const noexcept;  // 所有样子里最多挪出多远，dp
  float ReachY() const noexcept;
  float Grow() const noexcept;    // 所有样子里最大的倍数
  bool Bends() const noexcept;
};

// 表面花样的主题写法，长度为 dp
struct SceneThemeSurfaceFx {
  SceneSurfaceFx look{};
  float line_speed = 0.0f;    // dp/秒
  float noise_rate = 0.0f;    // 每秒换几次
  float sweep_period = 0.0f;  // 秒，0 为停在 sweep_at
  bool Moves() const noexcept;
  SceneSurfaceFx At(float scale, double t) const noexcept;
};

// 路线上的一点，相对矩形，单位与矩形相同；back 为真时正在往回走
void AlongRoute(const SceneRoute& r, const RectF& rect, float scale, double t, float& x, float& y, bool& back) noexcept;

// 把模型拉成指定的半宽半高（模型自己的单位）。目标比两头加起来还小时，整个按比例缩。
// lay 为真时贴图不跟着拉长，照原来的疏密接着铺
bool Deformed(const SceneModel& m) noexcept;
std::shared_ptr<const Mesh> StretchMesh(const Mesh& mesh, const SceneStretch& how, float half_w, float half_h, bool lay = false);
void MeshHalf(const Mesh& mesh, float& half_w, float& half_h) noexcept;

}  // namespace suzu::render
