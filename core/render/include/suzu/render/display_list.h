#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "suzu/render/pipeline.h"
#include "suzu/render/types.h"

namespace suzu::render {

enum class TextRole : uint8_t {
  kPreedit = 0,
  kLabel = 1,
  kCandidate = 2,
  kComment = 3,
  kPager = 4,
  kAiBadge = 5,
};

enum class MarkerKind : uint8_t {
  kCustom = 0,
  kHollow = 1,  // ◇
  kPetals = 2,  // ❖
  kCombo = 3,   // ❖◇
  kNested = 4,  // ◈
};

struct TextMetrics {
  float width = 0.0f;
  float height = 0.0f;
  float baseline = 0.0f;  // 从文字盒顶部到基线的像素距离；<=0 时退回垂直居中
};

// 平台注入的字形测量回调：Core 绝不假设跨平台字体度量一致
using TextMeasurer = std::function<TextMetrics(std::string_view utf8,
                                               TextRole role,
                                               float font_size_px,
                                               int font_weight)>;

enum class DrawOpKind : uint8_t {
  kFillRoundedRect = 0,
  kStrokeRoundedRect = 1,
  kDrawText = 2,
  kDrawBitmap = 3,
  kDrawShadow = 4,
  kPushRoundedClip = 5,
  kPopClip = 6,
  kDrawMarker = 7,  // 独立 AI / 语法推理标识（◇ ◈ ❖ 及组合菱形）
};

struct DrawCommand {
  DrawOpKind kind = DrawOpKind::kFillRoundedRect;
  RenderLayer layer = RenderLayer::kContent;
  BlendMode blend = BlendMode::kNormal;
  uint32_t material_id = 0;  // 0 = 纯色 color；非 0 指向 DisplayList::materials
  float opacity = 1.0f;      // 图层与元素叠加后的透明度 [0, 1]
  RectF rect{};
  float radius = 0.0f;       // 四个角不同时是最大的那个
  Corners corners{};         // split 时才有值
  bool split = false;
  float stroke_width = 0.0f;
  Rgba color{};
  // 文字 / 徽标指令参数
  TextRole text_role = TextRole::kCandidate;
  MarkerKind marker_kind = MarkerKind::kCustom;
  float font_size_px = 0.0f;
  int font_weight = 400;
  bool selected = false;
  bool dim = false;
  uint32_t text_offset = 0;  // 在 DisplayList::text_pool 中的偏移
  uint32_t text_length = 0;
  // 位图 / 阴影参数
  uint32_t asset_id = 0;
  bool flip_x = false;
  bool pixelated = false;
  float shadow_sigma = 0.0f;

  void SetCorners(const Corners& c) noexcept { corners = c, radius = Largest(c), split = Uneven(c); }
  Corners AllCorners() const noexcept { return split ? corners : EvenCorners(radius); }
};

struct DisplayList {
  int canvas_w = 0;       // 物理像素总宽（含阴影/花边/挂件外扩边距）
  int canvas_h = 0;       // 物理像素总高
  int panel_x = 0;        // 候选面板左上角在画布中的物理像素偏移
  int panel_y = 0;
  int panel_w = 0;        // 候选面板物理像素宽
  int panel_h = 0;
  bool allow_cleartype = true;  // 面板底色不透明时才允许 LCD 子像素抗锯齿
  // 候选列表的可见范围与全部内容的宽度（物理像素）。内容更宽时，候选的指令要裁在可见范围内
  RectF viewport{};
  RectF header{};        // 拼音行文字（连同 AI 状态）排在哪里，不含平移；没有拼音行时为空
  float rows_w = 0.0f;
  int page = 0;            // 第几页
  bool vertical = false;   // 候选竖着排
  std::vector<RectF> cells;  // 每个候选的格子，未按可见范围裁剪；平台用来判断点中了哪个

  int selected = -1;         // 选中的是 cells 里的第几个，没有选中框时为 -1
  RectF highlight{};         // 选中框停稳时的位置。换选滑动时只有指令里的矩形在动，这里不变

  std::vector<DrawCommand> commands;
  std::vector<MaterialSpec> materials;
  std::vector<PostProcessPass> post_passes;
  RenderTemplateKind active_template = RenderTemplateKind::kClassicBar;
  std::string text_pool;  // 所有文字指令共享一个连续缓冲区，避免每键大量小 string 分配

  void Clear() noexcept {
    canvas_w = canvas_h = panel_x = panel_y = panel_w = panel_h = 0;
    allow_cleartype = true;
    viewport = RectF{};
    header = {};
    rows_w = 0.0f;
    page = 0;
    vertical = false;
    cells.clear();
    selected = -1, highlight = RectF{};
    active_template = RenderTemplateKind::kClassicBar;
    commands.clear();
    materials.clear();
    post_passes.clear();
    text_pool.clear();
  }

  std::string_view TextOf(const DrawCommand& cmd) const noexcept {
    const size_t off = static_cast<size_t>(cmd.text_offset);
    const size_t len = static_cast<size_t>(cmd.text_length);
    if (off > text_pool.size() || len > text_pool.size() - off) return {};
    return std::string_view(text_pool.data() + off, len);
  }
};

// 编辑器点选用：一条指令属于哪个可设置的元素。数值经 C ABI 传给设置页，只增不改。
enum class HitKind : uint8_t {
  kNone = 0,
  kPanel = 1,
  kHighlight = 2,
  kText = 3,
  kHighlightText = 4,
  kLabel = 5,
  kComment = 6,
  kPreedit = 7,
  kAiBadge = 8,
  kPager = 9,
  kMarker = 10,  // AI 标记（方案自定义的字符也算）
  kCard = 11,    // 没有选中的候选的底板
};

struct HitRegion {
  HitKind kind = HitKind::kNone;
  bool selected = false;  // 属于选中候选
  RectF rect{};           // 与 DrawCommand::rect 同一坐标
};

// 按绘制顺序列出可点选的区域，第一项是面板；后面的盖在前面的上面。
std::vector<HitRegion> CollectHitRegions(const DisplayList& list);

// 长期持有的渲染会话：复用 DisplayList 缓冲区，减少每键堆分配
class RenderSession {
 public:
  const DisplayList& Build(const CandidateSnapshot& snapshot,
                           const Appearance& appearance,
                           float dpi_scale,
                           const TextMeasurer& measurer,
                           const RenderPipelineConfig* pipeline = nullptr);

  // 只有一块底板的列表：“中/英”一类的提示框，文字由平台自己画。as_selected 为 true 时按选中框处理，
  // 供没有整块底板的场景主题使用。尺寸为物理像素
  const DisplayList& BuildNotice(int width, int height, float radius, bool as_selected);

  const DisplayList& CurrentList() const noexcept { return list_; }

 private:
  uint32_t AppendText(std::string_view text);
  DisplayList list_;
};

}  // namespace suzu::render
