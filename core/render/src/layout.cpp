#include "suzu/render/display_list.h"

#include <algorithm>
#include <cmath>

#include "suzu/render/comment.h"
#include "suzu/render/skin_geom.h"

namespace suzu::render {
namespace {

struct EffectiveLayer {
  bool visible = true;
  float opacity = 1.0f;
  BlendMode blend = BlendMode::kNormal;
};

EffectiveLayer ResolveLayer(const RenderPipelineConfig* pipeline, RenderLayer layer) noexcept {
  EffectiveLayer eff{};
  if (pipeline == nullptr) return eff;
  for (const LayerState& ls : pipeline->layers) {
    if (ls.layer == layer) {
      eff.visible = ls.visible && ls.opacity > 0.0f;
      eff.opacity = std::clamp(ls.opacity, 0.0f, 1.0f);
      eff.blend = ls.blend;
      break;
    }
  }
  return eff;
}

// 计算同行文字（标签/候选/注释）的统一基线高度：
// 当任意段有有效 baseline 时，按最大 ascent + 最大 descent 整体居中，
// 避免标签字号大于候选字号时被基线推顶出高亮块。
struct RowBaseline {
  bool valid = false;
  float baseline_y = 0.0f;
};

struct BaselineAccumulator {
  float max_asc = 0.0f;
  float max_desc = 0.0f;
  void Add(const TextMetrics& m) noexcept {
    if (m.height <= 0.0f || m.baseline <= 0.0f) return;
    max_asc = std::max(max_asc, m.baseline);
    max_desc = std::max(max_desc, std::max(0.0f, m.height - m.baseline));
  }
  float Span() const noexcept { return max_asc + max_desc; }
  RowBaseline Resolve(float cell_top, float cell_h) const noexcept {
    if (max_asc <= 0.0f) return RowBaseline{};
    const float span = max_asc + max_desc;
    return RowBaseline{true, cell_top + (cell_h - span) * 0.5f + max_asc};
  }
};

float AlignToRow(float cell_top, float cell_h, const RowBaseline& rb,
                 const TextMetrics& m) noexcept {
  if (rb.valid && m.baseline > 0.0f) {
    return std::round(rb.baseline_y - m.baseline);
  }
  return std::round(cell_top + (cell_h - m.height) * 0.5f);
}

struct ParsedMarker {
  MarkerKind kind = MarkerKind::kCustom;
  bool dim = false;
  std::string symbol;
};

// 将注释标志段拆为独立推理标识：内置菱形/四瓣/组合标按图形排版，含其他字符时退回单条自定义标识。
bool ParseBuiltInMarkers(std::string_view marks, std::vector<ParsedMarker>& out) {
  out.clear();
  constexpr std::string_view kHollow = "\xE2\x97\x87";  // ◇
  constexpr std::string_view kNested = "\xE2\x97\x88";  // ◈
  constexpr std::string_view kPetals = "\xE2\x9D\x96";  // ❖
  constexpr std::string_view kFe0e = "\xEF\xB8\x8E";    // U+FE0E

  auto starts_with = [](std::string_view s, size_t pos, std::string_view pat) noexcept {
    return pos + pat.size() <= s.size() && s.compare(pos, pat.size(), pat) == 0;
  };

  size_t i = 0;
  while (i < marks.size()) {
    if (marks[i] == ' ' || marks[i] == '\t') {
      ++i;
      continue;
    }
    if (starts_with(marks, i, kFe0e)) {
      i += kFe0e.size();
      continue;
    }
    ParsedMarker pm{};
    if (starts_with(marks, i, kPetals)) {
      size_t end = i + kPetals.size();
      size_t j = end;
      while (j < marks.size() && (marks[j] == ' ' || marks[j] == '\t')) ++j;
      if (starts_with(marks, j, kHollow)) {
        pm.kind = MarkerKind::kCombo;
        pm.symbol = std::string(kPetals) + std::string(kHollow);
        end = j + kHollow.size();
      } else {
        pm.kind = MarkerKind::kPetals;
        pm.symbol = std::string(kPetals);
      }
      if (starts_with(marks, end, kFe0e)) {
        pm.dim = true;
        end += kFe0e.size();
      }
      out.push_back(std::move(pm));
      i = end;
    } else if (starts_with(marks, i, kHollow)) {
      size_t end = i + kHollow.size();
      pm.kind = MarkerKind::kHollow;
      pm.symbol = std::string(kHollow);
      if (starts_with(marks, end, kFe0e)) {
        pm.dim = true;
        end += kFe0e.size();
      }
      out.push_back(std::move(pm));
      i = end;
    } else if (starts_with(marks, i, kNested)) {
      size_t end = i + kNested.size();
      pm.kind = MarkerKind::kNested;
      pm.symbol = std::string(kNested);
      if (starts_with(marks, end, kFe0e)) {
        pm.dim = true;
        end += kFe0e.size();
      }
      out.push_back(std::move(pm));
      i = end;
    } else {
      out.clear();
      return false;
    }
  }
  return !out.empty();
}

}  // namespace

uint32_t RenderSession::AppendText(std::string_view text) {
  const uint32_t off = static_cast<uint32_t>(list_.text_pool.size());
  list_.text_pool.append(text.data(), text.size());
  return off;
}

const DisplayList& RenderSession::Build(const CandidateSnapshot& snapshot,
                                        const Appearance& ap,
                                        float dpi_scale,
                                        const TextMeasurer& measurer,
                                        const RenderPipelineConfig* pipeline) {
  list_.Clear();
  if (pipeline != nullptr) {
    list_.active_template = pipeline->render_template.kind;
    list_.materials = pipeline->materials;
    for (const PostProcessPass& pass : pipeline->post_passes) {
      if (pass.enabled && pass.kind != PostProcessKind::kNone) {
        list_.post_passes.push_back(pass);
      }
    }
  }

  const float s = std::max(0.5f, dpi_scale);
  const float spacing_scale =
      (pipeline != nullptr && pipeline->render_template.spacing_scale > 0.2f)
          ? pipeline->render_template.spacing_scale
          : 1.0f;
  const float corner_scale =
      (pipeline != nullptr && pipeline->render_template.corner_scale >= 0.0f)
          ? pipeline->render_template.corner_scale
          : 1.0f;
  const bool pill_requested =
      (pipeline != nullptr && pipeline->render_template.kind == RenderTemplateKind::kFloatingPill);
  const bool card_grid =
      (pipeline != nullptr && pipeline->render_template.kind == RenderTemplateKind::kCardGrid);
  const bool minimal_inline =
      (pipeline != nullptr && pipeline->render_template.kind == RenderTemplateKind::kMinimalInline);

  // 材质绑定约定：id=1 绑定面板底材，id=2 绑定选中高亮块（支持后端按 material_id 查 DisplayList::materials）
  uint32_t panel_material_id = 0;
  uint32_t hl_material_id = 0;
  if (pipeline != nullptr) {
    for (const MaterialSpec& m : pipeline->materials) {
      if (m.id == 1 && panel_material_id == 0) panel_material_id = m.id;
      else if (m.id == 2 && hl_material_id == 0) hl_material_id = m.id;
    }
  }

  const float font_px = std::clamp(ap.font_size, 10.0f, 32.0f) * s;
  const float label_px = std::clamp(ap.label_font_size, 8.0f, 28.0f) * s;
  const float comment_px = font_px * 0.75f;
  const float pad_y = std::round(ap.padding_y * s * spacing_scale);
  const float item_gap = std::round(ap.item_gap * s * spacing_scale);
  const float row_gap = std::round(ap.row_gap * s * spacing_scale);
  const float label_gap = std::round(ap.label_gap * s);
  const float comment_gap = std::round(4.0f * s);
  const float badge_gap = std::round(12.0f * s);
  const float cell_pad_x = std::round(std::max(0.0f, ap.item_padding_x) * 0.5f * s);
  const float min_cell_h = (ap.item_height > 0.0f) ? std::round(ap.item_height * s) : 0.0f;
  const float hl_pad_y = (ap.item_height > 0.0f) ? 0.0f : std::round(3.0f * s);

  auto measure = [&](std::string_view text, TextRole role, float px, int weight) -> TextMetrics {
    if (text.empty()) return TextMetrics{};
    if (measurer) return measurer(text, role, px, weight);
    return TextMetrics{static_cast<float>(text.size()) * px * 0.55f, px * 1.25f, px};
  };

  struct MeasuredRow {
    std::string label;
    std::string text;
    std::string comment_text;
    std::string marks;
    std::vector<ParsedMarker> parsed_markers;
    TextMetrics label_m;
    TextMetrics text_m;
    TextMetrics comment_m;
    float mark_w = 0.0f;
    float mark_side = 0.0f;
    float mark_lead = 0.0f;
    float mark_gap = 0.0f;
    float inner_w = 0.0f;
    float total_w = 0.0f;  // 含两侧 cell_pad_x 的完整格子宽度
    float total_h = 0.0f;
    bool selected = false;
  };

  std::vector<MeasuredRow> rows;
  rows.reserve(snapshot.candidates.size());
  for (size_t i = 0; i < snapshot.candidates.size(); ++i) {
    const CandidateItem& c = snapshot.candidates[i];
    MeasuredRow r;
    r.selected = (static_cast<int>(i) == snapshot.highlighted);
    r.label = c.label.empty() ? (std::to_string(i + 1) + ".") : (c.label + ".");
    r.text = c.text;
    if (ap.show_comment && !c.comment.empty()) {
      const CommentParts parts = SplitCommentUtf8(
          c.comment, ap.show_comment_text, ap.show_model_badge, ap.custom_marks);
      r.comment_text = parts.text;
      r.marks = parts.marks;
    }
    const int text_w = r.selected ? ap.highlight_weight : ap.font_weight;
    r.label_m = measure(r.label, TextRole::kLabel, label_px, ap.label_weight);
    r.text_m = measure(r.text, TextRole::kCandidate, font_px, text_w);
    r.comment_m = measure(r.comment_text, TextRole::kComment, comment_px, ap.font_weight);
    BaselineAccumulator ba;
    ba.Add(r.label_m);
    ba.Add(r.text_m);
    ba.Add(r.comment_m);
    r.total_h = std::max({r.label_m.height, r.text_m.height, r.comment_m.height,
                          ba.Span(), font_px * 1.2f, min_cell_h});
    if (!r.marks.empty()) {
      const BadgeMetrics bm = ComputeBadgeLayout(
          font_px, 0.74f, 0.0f, r.total_h, s, ap.badge_scale,
          ap.badge_offset_x, ap.badge_offset_y, comment_gap / s);
      r.mark_side = bm.side;
      r.mark_lead = bm.lead;
      r.mark_gap = bm.gap;
      if (ParseBuiltInMarkers(r.marks, r.parsed_markers)) {
        const size_t cnt = r.parsed_markers.size();
        r.mark_w = static_cast<float>(cnt) * bm.side +
                   (cnt > 1 ? static_cast<float>(cnt - 1) * bm.gap : 0.0f);
      } else {
        r.mark_w = std::max(bm.side, measure(r.marks, TextRole::kComment, comment_px, ap.font_weight).width);
      }
    }
    r.inner_w = r.label_m.width + label_gap + r.text_m.width +
                (r.comment_text.empty() ? 0.0f : (comment_gap + r.comment_m.width)) +
                (r.marks.empty() ? 0.0f : (comment_gap + r.mark_lead + r.mark_w));
    r.total_w = r.inner_w + cell_pad_x * 2.0f;
    // 横排卡片：右侧至少空出与序号同样的宽度，字才在卡片中间；AI 标志或注释占用的就是这块位置
    if (card_grid && ap.orientation == LayoutOrientation::kHorizontal) {
      const float lead = r.label_m.width + label_gap;
      const float trail = r.inner_w - lead - r.text_m.width;
      r.total_w += std::max(0.0f, lead - trail);
    }
    rows.push_back(std::move(r));
  }

  TextMetrics preedit_m{};
  const bool has_preedit = ap.show_preedit && !snapshot.preedit.empty();
  if (has_preedit) {
    preedit_m = measure(snapshot.preedit, TextRole::kPreedit, font_px, ap.font_weight);
  }
  TextMetrics ai_badge_m{};
  const bool has_ai_badge = has_preedit && ap.show_ai_badge && !snapshot.ai_badge.empty();
  if (has_ai_badge) {
    ai_badge_m = measure(snapshot.ai_badge, TextRole::kAiBadge, font_px, ap.font_weight);
  }
  const float preedit_row_h = has_preedit
                                  ? std::max({preedit_m.height, ai_badge_m.height, min_cell_h})
                                  : 0.0f;

  // 翻页器（横排显示在最后一行末尾，竖排可选贴在最后一行右侧或单独底行）
  const bool has_pager = ap.show_pager && !rows.empty() && (snapshot.page_no > 0 || !snapshot.is_last_page);
  const std::string_view prev_sym = ap.pager_prev.empty() ? std::string_view("<") : std::string_view(ap.pager_prev);
  const std::string_view next_sym = ap.pager_next.empty() ? std::string_view(">") : std::string_view(ap.pager_next);
  const TextMetrics prev_m = has_pager ? measure(prev_sym, TextRole::kPager, label_px, ap.label_weight) : TextMetrics{};
  const TextMetrics next_m = has_pager ? measure(next_sym, TextRole::kPager, label_px, ap.label_weight) : TextMetrics{};
  const float pager_gap = std::round(6.0f * s);
  const float pager_w = has_pager ? (prev_m.width + pager_gap + next_m.width) : 0.0f;
  const float pager_h = has_pager ? std::max(prev_m.height, next_m.height) : 0.0f;

  // 1. 计算面板物理像素尺寸（横排支持 max_width 自动换行，竖排逐行排列）
  struct HorizontalLine {
    size_t start = 0;
    size_t end = 0;  // 不含
    float width = 0.0f;
    float height = 0.0f;
    float y = 0.0f;
    BaselineAccumulator baseline;
  };
  std::vector<HorizontalLine> h_lines;

  const float base_pad_x = std::round(ap.padding_x * s * spacing_scale);
  const float max_panel_px = (ap.max_width > 0.0f) ? std::round(ap.max_width * s) : 0.0f;
  const float max_content_px =
      (max_panel_px > base_pad_x * 2.0f) ? (max_panel_px - base_pad_x * 2.0f) : 0.0f;

  float preedit_row_w = has_preedit
                            ? (cell_pad_x * 2.0f + preedit_m.width +
                               (has_ai_badge ? (badge_gap + ai_badge_m.width) : 0.0f))
                            : 0.0f;
  float content_w = preedit_row_w;
  float content_h = has_preedit ? (preedit_row_h + (rows.empty() ? 0.0f : row_gap)) : 0.0f;
  const float rows_top = pad_y + content_h;
  float single_line_h = std::max(font_px * 1.2f, min_cell_h);

  if (ap.orientation == LayoutOrientation::kHorizontal) {
    if (!rows.empty()) {
      HorizontalLine cur{};
      cur.start = 0;
      cur.y = rows_top;
      for (size_t i = 0; i < rows.size(); ++i) {
        const float next_w = (cur.end > cur.start) ? (cur.width + item_gap + rows[i].total_w)
                                                   : rows[i].total_w;
        if (cur.end > cur.start && max_content_px > 0.0f && next_w > max_content_px) {
          cur.height = std::max(cur.height, cur.baseline.Span());
          h_lines.push_back(cur);
          const float next_y = cur.y + cur.height + row_gap;
          cur = HorizontalLine{};
          cur.start = i;
          cur.y = next_y;
        }
        if (cur.end > cur.start) cur.width += item_gap;
        cur.width += rows[i].total_w;
        cur.height = std::max(cur.height, rows[i].total_h);
        cur.baseline.Add(rows[i].label_m);
        cur.baseline.Add(rows[i].text_m);
        cur.baseline.Add(rows[i].comment_m);
        cur.end = i + 1;
      }
      cur.height = std::max(cur.height, cur.baseline.Span());
      h_lines.push_back(cur);

      for (size_t li = 0; li < h_lines.size(); ++li) {
        float lw = h_lines[li].width;
        if (has_pager && li + 1 == h_lines.size()) {
          lw += item_gap + cell_pad_x * 2.0f + pager_w;
        }
        content_w = std::max(content_w, lw);
        single_line_h = std::max(single_line_h, h_lines[li].height);
      }
      const HorizontalLine& last = h_lines.back();
      content_h = (last.y - pad_y) + last.height;
    }
  } else {
    float last_row_w = 0.0f;
    for (size_t i = 0; i < rows.size(); ++i) {
      if (i > 0) content_h += row_gap;
      content_w = std::max(content_w, rows[i].total_w);
      content_h += rows[i].total_h;
      single_line_h = std::max(single_line_h, rows[i].total_h);
      last_row_w = rows[i].total_w;
    }
    if (has_pager) {
      if (ap.vertical_pager_inline && !rows.empty()) {
        content_w = std::max(content_w, last_row_w + item_gap + cell_pad_x * 2.0f + pager_w);
      } else {
        content_h += row_gap + pager_h;
        content_w = std::max(content_w, pager_w);
      }
    }
  }

  // 胶囊模板只在单行横排下全圆角；多行或竖排时限制圆角不超过单行高度一半，避免跑道形裁切内容
  const bool single_row_pill =
      pill_requested && ap.orientation == LayoutOrientation::kHorizontal && !has_preedit &&
      h_lines.size() <= 1;
  const float pad_x = std::round(
      (single_row_pill ? std::max(ap.padding_x, ap.font_size * 0.9f) : ap.padding_x) * s * spacing_scale);

  float panel_w = std::round(content_w + pad_x * 2.0f);
  if (ap.min_width > 0.0f) panel_w = std::max(panel_w, std::round(ap.min_width * s));
  if (ap.max_width > 0.0f) panel_w = std::min(panel_w, std::round(ap.max_width * s));
  content_w = std::max(0.0f, panel_w - pad_x * 2.0f);
  const float panel_h = std::round(content_h + pad_y * 2.0f);
  if (panel_w <= 0 || panel_h <= 0) return list_;

  // 2. 计算阴影、花边与挂件外扩边距
  RectF bounds{0.0f, 0.0f, panel_w, panel_h};
  const EffectiveLayer l_backdrop = ResolveLayer(pipeline, RenderLayer::kBackdrop);
  const EffectiveLayer l_panel = ResolveLayer(pipeline, RenderLayer::kPanelFill);
  const EffectiveLayer l_bg_art = ResolveLayer(pipeline, RenderLayer::kBackgroundArt);
  const EffectiveLayer l_hl = ResolveLayer(pipeline, RenderLayer::kHighlight);
  const EffectiveLayer l_content = ResolveLayer(pipeline, RenderLayer::kContent);
  const EffectiveLayer l_border = ResolveLayer(pipeline, RenderLayer::kBorderFrame);
  const EffectiveLayer l_widget = ResolveLayer(pipeline, RenderLayer::kOverlayWidget);

  if (l_backdrop.visible && ap.shadow_mode == ShadowMode::kSystem) {
    const float sys_pad = std::round(12.0f * s);
    bounds = UnionRect(bounds, RectF{-sys_pad, -sys_pad, panel_w + sys_pad, panel_h + sys_pad * 1.3f});
  } else if (l_backdrop.visible && ap.shadow_mode == ShadowMode::kCustom) {
    bounds = UnionRect(bounds, ComputeShadowExtent(
                                   RectF{0, 0, panel_w, panel_h},
                                   ap.shadow.radius * s, ap.shadow.spread * s,
                                   ap.shadow.offset_x * s, ap.shadow.offset_y * s));
  }

  if (ap.decorations_enabled && l_border.visible) {
    for (size_t i = 0; i < kFramePieceCount; ++i) {
      const FramePart& fp = ap.frame_parts[i];
      if (fp.asset_id == 0 || fp.img_w <= 0 || fp.img_h <= 0) continue;
      const RectF fr = ComputeFramePieceRect(
          static_cast<FramePiece>(i), static_cast<float>(fp.img_w), static_cast<float>(fp.img_h),
          fp, panel_w, panel_h, s);
      bounds = UnionRect(bounds, fr);
    }
  }

  RectF widget_rect{};
  const bool has_widget = (ap.decorations_enabled && l_widget.visible &&
                           ap.widget_asset_id != 0 && ap.widget_img_w > 0 && ap.widget_img_h > 0 && !rows.empty());
  if (has_widget) {
    const float wh = std::round(ap.widget_height * s);
    const float ww = ComputeWidgetWidth(ap.widget_img_w, ap.widget_img_h, wh);
    widget_rect = ComputeWidgetRect(panel_w, ww, wh, ap.widget_anchor, ap.widget_x * s, ap.widget_y * s);
    const float wx0 = std::round(widget_rect.left);
    const float wy0 = std::round(widget_rect.top);
    widget_rect = RectF{wx0, wy0, wx0 + ww, wy0 + wh};
    bounds = UnionRect(bounds, widget_rect);
  }

  const int margin_l = std::max(0, static_cast<int>(std::ceil(-bounds.left)));
  const int margin_t = std::max(0, static_cast<int>(std::ceil(-bounds.top)));
  const int margin_r = std::max(0, static_cast<int>(std::ceil(bounds.right - panel_w)));
  const int margin_b = std::max(0, static_cast<int>(std::ceil(bounds.bottom - panel_h)));

  list_.panel_x = margin_l;
  list_.panel_y = margin_t;
  list_.panel_w = static_cast<int>(panel_w);
  list_.panel_h = static_cast<int>(panel_h);
  list_.canvas_w = list_.panel_w + margin_l + margin_r;
  list_.canvas_h = list_.panel_h + margin_t + margin_b;
  list_.allow_cleartype = (ap.palette.bg.a == 255 && l_panel.opacity >= 1.0f);

  const float ox = static_cast<float>(margin_l);
  const float oy = static_cast<float>(margin_t);
  const float half_short = std::min(panel_w, panel_h) * 0.5f;
  // 经典模板照搬 Windows 现役规则（0–16 pt，仅受面板短边一半限制）；
  // 胶囊模板在单行横排下全圆角，竖排/多行时限制为单行高度的 55% 以防跑道形裁切内容。
  const float radius = pill_requested
                           ? (single_row_pill ? half_short : std::min(half_short, single_line_h * 0.55f))
                           : std::min(std::clamp(ap.corner_radius, 0.0f, 16.0f) * s * corner_scale, half_short);

  // 3. 阴影层（MinimalInline 模板默认无外框阴影）
  if (!minimal_inline && l_backdrop.visible &&
      (ap.shadow_mode == ShadowMode::kSystem || ap.shadow_mode == ShadowMode::kCustom)) {
    DrawCommand sh{};
    sh.kind = DrawOpKind::kDrawShadow;
    sh.layer = RenderLayer::kBackdrop;
    sh.blend = l_backdrop.blend;
    sh.opacity = l_backdrop.opacity;
    const float spread = (ap.shadow_mode == ShadowMode::kCustom) ? std::round(ap.shadow.spread * s) : 0.0f;
    const float sdx = (ap.shadow_mode == ShadowMode::kCustom) ? std::round(ap.shadow.offset_x * s) : 0.0f;
    const float sdy = (ap.shadow_mode == ShadowMode::kCustom) ? std::round(ap.shadow.offset_y * s) : std::round(3.0f * s);
    sh.rect = RectF{ox - spread + sdx, oy - spread + sdy, ox + panel_w + spread + sdx, oy + panel_h + spread + sdy};
    sh.radius = radius + spread;
    sh.shadow_sigma = (ap.shadow_mode == ShadowMode::kCustom) ? (ap.shadow.radius * s) : (6.0f * s);
    sh.color = (ap.shadow_mode == ShadowMode::kCustom) ? ap.shadow.color : Rgba{0, 0, 0, 42};
    list_.commands.push_back(sh);
  }

  // 4. 面板底色层
  if (l_panel.visible) {
    DrawCommand bg{};
    bg.kind = DrawOpKind::kFillRoundedRect;
    bg.layer = RenderLayer::kPanelFill;
    bg.blend = l_panel.blend;
    bg.material_id = panel_material_id;
    bg.opacity = minimal_inline ? (l_panel.opacity * 0.85f) : l_panel.opacity;
    bg.rect = RectF{ox, oy, ox + panel_w, oy + panel_h};
    bg.radius = minimal_inline ? std::min(radius, 4.0f * s) : radius;
    bg.color = ap.palette.bg;
    list_.commands.push_back(bg);
  }

  // 5. 背景图与蒙版层（裁剪在面板圆角内）
  const bool has_bg_art = (ap.decorations_enabled && l_bg_art.visible &&
                           ap.background_asset_id != 0 && ap.background_img_w > 0 && ap.background_img_h > 0);
  if (has_bg_art) {
    DrawCommand clip_in{};
    clip_in.kind = DrawOpKind::kPushRoundedClip;
    clip_in.layer = RenderLayer::kBackgroundArt;
    clip_in.rect = RectF{ox, oy, ox + panel_w, oy + panel_h};
    clip_in.radius = radius;
    list_.commands.push_back(clip_in);

    if (ap.background_fit == SkinFit::kHeight) {
      BackgroundStripLayout st{};
      if (ComputeBackgroundStrip(panel_w, panel_h, static_cast<float>(ap.background_img_w),
                                 static_cast<float>(ap.background_img_h), ap.background_pixelated,
                                 ap.background_align, ap.background_repeat, ap.background_scroll, st)) {
        float shift = ap.background_scroll
                          ? ComputeScrollOffset(snapshot.elapsed_s, ap.background_scroll_speed * s, st.tile_w)
                          : 0.0f;
        if (ap.background_pixelated) shift = std::round(shift);
        for (int i = 0; i < st.count; ++i) {
          const float x0 = std::round(ox + st.first_x - shift + st.tile_w * static_cast<float>(i));
          const float y0 = std::round(oy + st.y);
          DrawCommand tile{};
          tile.kind = DrawOpKind::kDrawBitmap;
          tile.layer = RenderLayer::kBackgroundArt;
          tile.blend = l_bg_art.blend;
          tile.opacity = l_bg_art.opacity;
          tile.rect = RectF{x0, y0, x0 + std::round(st.tile_w), y0 + std::round(st.tile_h)};
          tile.asset_id = ap.background_asset_id;
          tile.pixelated = ap.background_pixelated;
          list_.commands.push_back(tile);
        }
      }
    } else {
      const RectF ar = ComputeAspectRect(panel_w, panel_h, static_cast<float>(ap.background_img_w),
                                         static_cast<float>(ap.background_img_h),
                                         ap.background_fit == SkinFit::kFill);
      DrawCommand img{};
      img.kind = DrawOpKind::kDrawBitmap;
      img.layer = RenderLayer::kBackgroundArt;
      img.blend = l_bg_art.blend;
      img.opacity = l_bg_art.opacity;
      img.rect = RectF{std::round(ox + ar.left), std::round(oy + ar.top),
                       std::round(ox + ar.right), std::round(oy + ar.bottom)};
      img.asset_id = ap.background_asset_id;
      img.pixelated = ap.background_pixelated;
      list_.commands.push_back(img);
    }

    if (ap.background_mask_color.a > 0) {
      DrawCommand mask{};
      mask.kind = DrawOpKind::kFillRoundedRect;
      mask.layer = RenderLayer::kBackgroundArt;
      mask.blend = l_bg_art.blend;
      mask.opacity = l_bg_art.opacity;
      mask.rect = RectF{ox, oy, ox + panel_w, oy + panel_h};
      mask.radius = 0.0f;
      mask.color = ap.background_mask_color;
      list_.commands.push_back(mask);
    }

    DrawCommand clip_out{};
    clip_out.kind = DrawOpKind::kPopClip;
    clip_out.layer = RenderLayer::kBackgroundArt;
    list_.commands.push_back(clip_out);
  }

  // 6. 预编辑行与候选列表
  if (has_preedit && l_content.visible) {
    const float pre_x = ox + pad_x + cell_pad_x;
    const float pre_y = oy + pad_y + (preedit_row_h - preedit_m.height) * 0.5f;
    DrawCommand cmd{};
    cmd.kind = DrawOpKind::kDrawText;
    cmd.layer = RenderLayer::kContent;
    cmd.blend = l_content.blend;
    cmd.opacity = l_content.opacity;
    cmd.text_role = TextRole::kPreedit;
    cmd.rect = RectF{std::round(pre_x), std::round(pre_y),
                     std::round(pre_x + preedit_m.width), std::round(pre_y + preedit_m.height)};
    cmd.font_size_px = font_px;
    cmd.font_weight = ap.font_weight;
    cmd.color = ap.palette.preedit;
    cmd.text_offset = AppendText(snapshot.preedit);
    cmd.text_length = static_cast<uint32_t>(snapshot.preedit.size());
    list_.commands.push_back(cmd);

    if (has_ai_badge) {
      const float min_bx = pre_x + preedit_m.width + badge_gap;
      const float right_bx = ox + panel_w - pad_x - cell_pad_x - ai_badge_m.width;
      const float bx = std::max(min_bx, right_bx);
      const float by = oy + pad_y + (preedit_row_h - ai_badge_m.height) * 0.5f;
      DrawCommand bcmd{};
      bcmd.kind = DrawOpKind::kDrawText;
      bcmd.layer = RenderLayer::kContent;
      bcmd.blend = l_content.blend;
      bcmd.opacity = l_content.opacity;
      bcmd.text_role = TextRole::kAiBadge;
      bcmd.rect = RectF{std::round(bx), std::round(by),
                        std::round(bx + ai_badge_m.width), std::round(by + ai_badge_m.height)};
      bcmd.font_size_px = font_px;
      bcmd.font_weight = ap.font_weight;
      bcmd.color = ap.palette.badge;
      bcmd.text_offset = AppendText(snapshot.ai_badge);
      bcmd.text_length = static_cast<uint32_t>(snapshot.ai_badge.size());
      list_.commands.push_back(bcmd);
    }
  }

  auto emit_row = [&](const MeasuredRow& r, float cell_x, float cell_y,
                      float cell_w, float cell_h, const RowBaseline& rb) {
    // CardGrid 模板：未选中候选也绘制独立卡片底板与轻描边
    if (card_grid && !r.selected && l_hl.visible) {
      const RectF card_rect{std::round(ox + cell_x), std::round(oy + cell_y - hl_pad_y),
                            std::round(ox + cell_x + cell_w), std::round(oy + cell_y + cell_h + hl_pad_y)};
      const float card_r = std::min(radius, card_rect.Height() * 0.35f);
      DrawCommand cf{};
      cf.kind = DrawOpKind::kFillRoundedRect;
      cf.layer = RenderLayer::kHighlight;
      cf.blend = l_hl.blend;
      cf.opacity = l_hl.opacity * 0.10f;
      cf.rect = card_rect;
      cf.radius = card_r;
      cf.color = ap.palette.text;
      list_.commands.push_back(cf);

      DrawCommand cs{};
      cs.kind = DrawOpKind::kStrokeRoundedRect;
      cs.layer = RenderLayer::kHighlight;
      cs.blend = l_hl.blend;
      cs.opacity = l_hl.opacity * 0.22f;
      cs.rect = RectF{card_rect.left + 0.5f, card_rect.top + 0.5f,
                      card_rect.right - 0.5f, card_rect.bottom - 0.5f};
      cs.radius = std::max(0.0f, card_r - 0.5f);
      cs.stroke_width = 1.0f;
      cs.color = ap.palette.text;
      list_.commands.push_back(cs);
    }

    if (r.selected && l_hl.visible) {
      const RectF hl_rect{std::round(ox + cell_x), std::round(oy + cell_y - hl_pad_y),
                          std::round(ox + cell_x + cell_w), std::round(oy + cell_y + cell_h + hl_pad_y)};
      const float hl_r = std::min(radius, hl_rect.Height() * 0.5f);
      if (ap.highlight_shadow && !minimal_inline) {
        DrawCommand hsh{};
        hsh.kind = DrawOpKind::kDrawShadow;
        hsh.layer = RenderLayer::kHighlight;
        hsh.blend = l_hl.blend;
        hsh.opacity = l_hl.opacity;
        const float sp = std::round(ap.hl_shadow.spread * s);
        hsh.rect = RectF{hl_rect.left - sp + std::round(ap.hl_shadow.offset_x * s),
                         hl_rect.top - sp + std::round(ap.hl_shadow.offset_y * s),
                         hl_rect.right + sp + std::round(ap.hl_shadow.offset_x * s),
                         hl_rect.bottom + sp + std::round(ap.hl_shadow.offset_y * s)};
        hsh.radius = hl_r + sp;
        hsh.shadow_sigma = ap.hl_shadow.radius * s;
        hsh.color = ap.hl_shadow.color;
        list_.commands.push_back(hsh);
      }
      DrawCommand hl{};
      hl.kind = DrawOpKind::kFillRoundedRect;
      hl.layer = RenderLayer::kHighlight;
      hl.blend = l_hl.blend;
      hl.material_id = hl_material_id;
      hl.opacity = l_hl.opacity;
      if (minimal_inline) {
        // MinimalInline 模板：底部细指示条高亮
        const float bar_h = std::max(2.0f, std::round(2.0f * s));
        hl.rect = RectF{hl_rect.left + cell_pad_x, hl_rect.bottom - bar_h,
                        hl_rect.right - cell_pad_x, hl_rect.bottom};
        hl.radius = bar_h * 0.5f;
      } else {
        hl.rect = hl_rect;
        hl.radius = hl_r;
      }
      hl.color = ap.palette.hl_bg;
      hl.selected = true;
      list_.commands.push_back(hl);
    }

    if (!l_content.visible) return;
    float tx = ox + cell_x + cell_pad_x;
    const float label_y = AlignToRow(oy + cell_y, cell_h, rb, r.label_m);
    const float text_y = AlignToRow(oy + cell_y, cell_h, rb, r.text_m);
    const Rgba sel_text_color = minimal_inline ? ap.palette.hl_bg : ap.palette.hl_fg;
    {
      DrawCommand cmd{};
      cmd.kind = DrawOpKind::kDrawText;
      cmd.layer = RenderLayer::kContent;
      cmd.blend = l_content.blend;
      cmd.opacity = l_content.opacity;
      cmd.text_role = TextRole::kLabel;
      cmd.rect = RectF{std::round(tx), label_y, std::round(tx + r.label_m.width), label_y + r.label_m.height};
      cmd.font_size_px = label_px;
      cmd.font_weight = ap.label_weight;
      cmd.selected = r.selected;
      cmd.color = r.selected ? sel_text_color : ap.palette.label;
      cmd.text_offset = AppendText(r.label);
      cmd.text_length = static_cast<uint32_t>(r.label.size());
      list_.commands.push_back(cmd);
    }
    tx += r.label_m.width + label_gap;

    {
      DrawCommand cmd{};
      cmd.kind = DrawOpKind::kDrawText;
      cmd.layer = RenderLayer::kContent;
      cmd.blend = l_content.blend;
      cmd.opacity = l_content.opacity;
      cmd.text_role = TextRole::kCandidate;
      cmd.rect = RectF{std::round(tx), text_y, std::round(tx + r.text_m.width), text_y + r.text_m.height};
      cmd.font_size_px = font_px;
      cmd.font_weight = r.selected ? ap.highlight_weight : ap.font_weight;
      cmd.selected = r.selected;
      cmd.color = r.selected ? sel_text_color : ap.palette.text;
      cmd.text_offset = AppendText(r.text);
      cmd.text_length = static_cast<uint32_t>(r.text.size());
      list_.commands.push_back(cmd);
    }
    tx += r.text_m.width;

    if (!r.comment_text.empty()) {
      tx += comment_gap;
      const float cy = AlignToRow(oy + cell_y, cell_h, rb, r.comment_m);
      DrawCommand cmd{};
      cmd.kind = DrawOpKind::kDrawText;
      cmd.layer = RenderLayer::kContent;
      cmd.blend = l_content.blend;
      cmd.opacity = l_content.opacity;
      cmd.text_role = TextRole::kComment;
      cmd.rect = RectF{std::round(tx), cy, std::round(tx + r.comment_m.width), cy + r.comment_m.height};
      cmd.font_size_px = comment_px;
      cmd.font_weight = ap.font_weight;
      cmd.selected = r.selected;
      cmd.color = r.selected ? sel_text_color : ap.palette.comment;
      cmd.text_offset = AppendText(r.comment_text);
      cmd.text_length = static_cast<uint32_t>(r.comment_text.size());
      list_.commands.push_back(cmd);
      tx += r.comment_m.width;
    }

    if (!r.marks.empty()) {
      tx += comment_gap + r.mark_lead;
      const float my = std::round(oy + cell_y + (cell_h - r.mark_side) * 0.5f - ap.badge_offset_y * s);
      if (!r.parsed_markers.empty()) {
        for (size_t mi = 0; mi < r.parsed_markers.size(); ++mi) {
          const ParsedMarker& pm = r.parsed_markers[mi];
          DrawCommand mcmd{};
          mcmd.kind = DrawOpKind::kDrawMarker;
          mcmd.layer = RenderLayer::kContent;
          mcmd.blend = l_content.blend;
          mcmd.opacity = l_content.opacity * (pm.dim ? 0.35f : 1.0f);
          mcmd.marker_kind = pm.kind;
          mcmd.dim = pm.dim;
          mcmd.rect = RectF{std::round(tx), my, std::round(tx + r.mark_side), my + r.mark_side};
          mcmd.font_size_px = comment_px;
          mcmd.selected = r.selected;
          mcmd.color = r.selected ? sel_text_color : ap.palette.marker;
          mcmd.text_offset = AppendText(pm.symbol);
          mcmd.text_length = static_cast<uint32_t>(pm.symbol.size());
          list_.commands.push_back(mcmd);
          tx += r.mark_side + r.mark_gap;
        }
      } else {
        DrawCommand mcmd{};
        mcmd.kind = DrawOpKind::kDrawMarker;
        mcmd.layer = RenderLayer::kContent;
        mcmd.blend = l_content.blend;
        mcmd.opacity = l_content.opacity;
        mcmd.marker_kind = MarkerKind::kCustom;
        mcmd.rect = RectF{std::round(tx), my, std::round(tx + r.mark_w), my + r.mark_side};
        mcmd.font_size_px = comment_px;
        mcmd.selected = r.selected;
        mcmd.color = r.selected ? sel_text_color : ap.palette.marker;
        mcmd.text_offset = AppendText(r.marks);
        mcmd.text_length = static_cast<uint32_t>(r.marks.size());
        list_.commands.push_back(mcmd);
      }
    }
  };

  float cur_y = rows_top;
  float last_v_row_y = rows_top;
  float last_v_row_h = 0.0f;
  float last_h_end_x = pad_x;
  float last_h_row_y = rows_top;
  float last_h_row_h = 0.0f;

  if (ap.orientation == LayoutOrientation::kHorizontal) {
    for (const HorizontalLine& line : h_lines) {
      // 同一横排行的所有候选共享同一条基线，避免含 Emoji 项与汉字项基线错位
      const RowBaseline line_rb = line.baseline.Resolve(oy + line.y, line.height);
      float cur_x = pad_x;
      for (size_t i = line.start; i < line.end; ++i) {
        emit_row(rows[i], cur_x, line.y, rows[i].total_w, line.height, line_rb);
        cur_x += rows[i].total_w + item_gap;
      }
      last_h_end_x = cur_x;
      last_h_row_y = line.y;
      last_h_row_h = line.height;
    }
  } else {
    for (size_t i = 0; i < rows.size(); ++i) {
      BaselineAccumulator ba;
      ba.Add(rows[i].label_m);
      ba.Add(rows[i].text_m);
      ba.Add(rows[i].comment_m);
      const RowBaseline rb = ba.Resolve(oy + cur_y, rows[i].total_h);
      emit_row(rows[i], pad_x, cur_y, content_w, rows[i].total_h, rb);
      last_v_row_y = cur_y;
      last_v_row_h = rows[i].total_h;
      cur_y += rows[i].total_h + row_gap;
    }
  }

  // 7. 翻页器指令
  if (has_pager && l_content.visible) {
    const float px0 =
        (ap.orientation == LayoutOrientation::kHorizontal)
            ? std::round(ox + last_h_end_x + cell_pad_x)
            : std::round(ox + panel_w - pad_x - (ap.vertical_pager_inline ? cell_pad_x : 0.0f) - pager_w);
    const float py0 =
        (ap.orientation == LayoutOrientation::kHorizontal)
            ? std::round(oy + last_h_row_y + (last_h_row_h - pager_h) * 0.5f)
            : (ap.vertical_pager_inline
                   ? std::round(oy + last_v_row_y + (last_v_row_h - pager_h) * 0.5f)
                   : std::round(oy + cur_y));
    auto push_pager = [&](std::string_view sym, float x, const TextMetrics& m, bool dim) {
      DrawCommand p{};
      p.kind = DrawOpKind::kDrawText;
      p.layer = RenderLayer::kContent;
      p.blend = l_content.blend;
      p.opacity = l_content.opacity * (dim ? 0.3f : 1.0f);
      p.text_role = TextRole::kPager;
      p.dim = dim;
      p.rect = RectF{std::round(x), py0, std::round(x + m.width), py0 + m.height};
      p.font_size_px = label_px;
      p.font_weight = ap.label_weight;
      p.color = ap.palette.label;
      p.text_offset = AppendText(sym);
      p.text_length = static_cast<uint32_t>(sym.size());
      list_.commands.push_back(p);
    };
    push_pager(prev_sym, px0, prev_m, snapshot.page_no <= 0);
    push_pager(next_sym, px0 + prev_m.width + pager_gap, next_m, snapshot.is_last_page);
  }

  // 8. 面板边框（按 stroke_width * 0.5f 内缩，2x 屏下不画到面板外）与九宫格花边
  if (l_border.visible) {
    if (!minimal_inline && ap.border_width > 0.0f && ap.palette.border.a > 0) {
      const float sw = std::max(1.0f, std::round(ap.border_width * s));
      const float inset = sw * 0.5f;
      DrawCommand bd{};
      bd.kind = DrawOpKind::kStrokeRoundedRect;
      bd.layer = RenderLayer::kBorderFrame;
      bd.blend = l_border.blend;
      bd.opacity = l_border.opacity;
      bd.rect = RectF{ox + inset, oy + inset, ox + panel_w - inset, oy + panel_h - inset};
      bd.radius = std::max(0.0f, radius - inset);
      bd.stroke_width = sw;
      bd.color = ap.palette.border;
      list_.commands.push_back(bd);
    }

    if (ap.decorations_enabled) {
      // 先四边再四角，与 Mac / Windows 原版盖缝顺序一致
      for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < kFramePieceCount; ++i) {
          const FramePiece piece = static_cast<FramePiece>(i);
          const bool is_corner = (piece == FramePiece::kTopLeft || piece == FramePiece::kTopRight ||
                                  piece == FramePiece::kBottomLeft || piece == FramePiece::kBottomRight);
          if (is_corner != (pass == 1)) continue;
          const FramePart& fp = ap.frame_parts[i];
          if (fp.asset_id == 0 || fp.img_w <= 0 || fp.img_h <= 0) continue;
          const RectF fr = OffsetRect(
              ComputeFramePieceRect(piece, static_cast<float>(fp.img_w), static_cast<float>(fp.img_h),
                                    fp, panel_w, panel_h, s),
              ox, oy);
          if (is_corner) {
            DrawCommand fc{};
            fc.kind = DrawOpKind::kDrawBitmap;
            fc.layer = RenderLayer::kBorderFrame;
            fc.blend = l_border.blend;
            fc.opacity = l_border.opacity;
            fc.rect = RectF{std::round(fr.left), std::round(fr.top), std::round(fr.right), std::round(fr.bottom)};
            fc.asset_id = fp.asset_id;
            fc.pixelated = fp.pixelated;
            list_.commands.push_back(fc);
          } else {
            const bool horiz = (piece == FramePiece::kTop || piece == FramePiece::kBottom);
            const float span = horiz ? fr.Width() : fr.Height();
            const float seg_len = static_cast<float>(horiz ? fp.img_w : fp.img_h) * fp.scale * s;
            for (const EdgeRun& run : ComputeFrameRuns(span, seg_len, fp.edge, fp.pixelated)) {
              DrawCommand fe{};
              fe.kind = DrawOpKind::kDrawBitmap;
              fe.layer = RenderLayer::kBorderFrame;
              fe.blend = l_border.blend;
              fe.opacity = l_border.opacity;
              fe.rect = horiz
                            ? RectF{std::round(fr.left + run.start), std::round(fr.top),
                                    std::round(fr.left + run.start + run.length), std::round(fr.bottom)}
                            : RectF{std::round(fr.left), std::round(fr.top + run.start),
                                    std::round(fr.right), std::round(fr.top + run.start + run.length)};
              fe.asset_id = fp.asset_id;
              fe.pixelated = fp.pixelated;
              list_.commands.push_back(fe);
            }
          }
        }
      }
    }
  }

  // 9. 顶层挂件（严格 1:1 整数物理像素）
  if (has_widget) {
    DrawCommand wcmd{};
    wcmd.kind = DrawOpKind::kDrawBitmap;
    wcmd.layer = RenderLayer::kOverlayWidget;
    wcmd.blend = l_widget.blend;
    wcmd.opacity = l_widget.opacity;
    wcmd.rect = OffsetRect(widget_rect, ox, oy);
    wcmd.asset_id = ap.widget_asset_id;
    wcmd.flip_x = ap.widget_flipped;
    wcmd.pixelated = ap.widget_pixelated;
    list_.commands.push_back(wcmd);
  }

  return list_;
}

std::vector<HitRegion> CollectHitRegions(const DisplayList& list) {
  std::vector<HitRegion> out;
  if (list.panel_w <= 0 || list.panel_h <= 0) return out;
  const float px = static_cast<float>(list.panel_x);
  const float py = static_cast<float>(list.panel_y);
  out.push_back({HitKind::kPanel, false,
                 RectF{px, py, px + static_cast<float>(list.panel_w), py + static_cast<float>(list.panel_h)}});
  for (const DrawCommand& c : list.commands) {
    HitKind kind = HitKind::kNone;
    if (c.kind == DrawOpKind::kDrawText) {
      switch (c.text_role) {
        case TextRole::kPreedit: kind = HitKind::kPreedit; break;
        case TextRole::kLabel: kind = HitKind::kLabel; break;
        case TextRole::kCandidate: kind = c.selected ? HitKind::kHighlightText : HitKind::kText; break;
        case TextRole::kComment: kind = HitKind::kComment; break;
        case TextRole::kPager: kind = HitKind::kPager; break;
        case TextRole::kAiBadge: kind = HitKind::kAiBadge; break;
      }
    } else if (c.kind == DrawOpKind::kDrawMarker) {
      kind = HitKind::kComment;
    } else if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight && c.selected) {
      kind = HitKind::kHighlight;
    }
    if (kind != HitKind::kNone && !c.rect.Empty()) out.push_back({kind, c.selected, c.rect});
  }
  return out;
}

}  // namespace suzu::render
