#include "suzu/render/display_list.h"

#include <algorithm>
#include <cmath>

#include "decor_ops.h"
#include "layout_parts.h"
#include "suzu/render/comment.h"
#include "suzu/render/skin_geom.h"

namespace suzu::render {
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
  list_.page = snapshot.page_no, list_.vertical = ap.orientation != LayoutOrientation::kHorizontal;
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
  const float comment_px = ap.comment_font_size > 0.0f ? ap.comment_font_size * s : font_px * 0.75f;
  auto snap = [&ap](float v) { return ap.subpixel ? v : std::round(v); };
  // 单独设了的一边用自己的，否则用 fallback（像素）
  auto side = [&](float own, float fallback) { return own >= 0.0f ? snap(own * s * spacing_scale) : fallback; };
  const float pad_t = side(ap.padding_top, snap(ap.padding_y * s * spacing_scale));
  const float pad_b = side(ap.padding_bottom, snap(ap.padding_y * s * spacing_scale));
  const float item_gap = snap(ap.item_gap * s * spacing_scale);
  const float row_gap = snap(ap.row_gap * s * spacing_scale);
  const float label_gap = snap(ap.label_gap * s);
  const float label_rise = ap.label_rise * s;
  const float comment_gap = snap(ap.comment_gap * s);
  const float pre_gap = side(ap.preedit_gap, row_gap);
  const float line_gap = side(ap.line_gap, row_gap);
  const float badge_gap = ap.ai_badge_gap >= 0.0f ? snap(ap.ai_badge_gap * s) : std::round(12.0f * s);
  const float cell_pad_l = ap.item_padding_left >= 0.0f ? snap(ap.item_padding_left * s) : snap(std::max(0.0f, ap.item_padding_x) * 0.5f * s);
  const float cell_pad_r = ap.item_padding_right >= 0.0f ? snap(ap.item_padding_right * s) : snap(std::max(0.0f, ap.item_padding_x) * 0.5f * s);
  const float line_h = (ap.item_height > 0.0f) ? snap(ap.item_height * s) : 0.0f;
  // 选中底板比行高时，每一行都跟着撑高，换选时不跳
  const bool hl_grows = line_h > 0.0f && ap.show_highlight && ap.hl_height > ap.item_height;
  const float min_cell_h = hl_grows ? snap(ap.hl_height * s) : line_h;
  const float preedit_pad_x = ap.preedit_padding_x >= 0.0f ? snap(ap.preedit_padding_x * s) : cell_pad_l;
  const float hl_pad_y = (ap.item_height > 0.0f) ? 0.0f : std::round(3.0f * s);

  // 单独设了字号、字重的用自己的，否则跟随
  auto size_px = [&](float own, float fallback) { return own > 0.0f ? std::clamp(own, 8.0f, 32.0f) * s : fallback; };
  auto weight_of = [](int own, int fallback) { return own > 0 ? own : fallback; };
  const float hl_font_px = size_px(ap.highlight_font_size, font_px);
  const int comment_weight = weight_of(ap.comment_weight, ap.font_weight);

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
    float label_gap = 0.0f;
    TextMetrics text_m;
    TextMetrics comment_m;
    float mark_w = 0.0f;
    float mark_side = 0.0f;
    TextMetrics mark_m;       // 自定义标志按文字排
    float mark_lead = 0.0f;
    float mark_gap = 0.0f;
    float inner_w = 0.0f;
    float total_w = 0.0f;  // 含两侧 cell_pad_x 的完整格子宽度
    float slack = 0.0f;    // 其中因宽度取整多出来的部分
    float total_h = 0.0f;
    bool selected = false;
  };

  std::vector<MeasuredRow> rows;
  rows.reserve(snapshot.candidates.size());
  for (size_t i = 0; i < snapshot.candidates.size(); ++i) {
    const CandidateItem& c = snapshot.candidates[i];
    MeasuredRow r;
    r.selected = (static_cast<int>(i) == snapshot.highlighted);
    r.label = c.label == " " ? std::string() : c.label.empty() ? (std::to_string(i + 1) + ap.label_suffix) : (c.label + ap.label_suffix);
    r.text = c.text;
    if (ap.show_comment && ap.comment_verbatim) {
      r.comment_text = c.comment;
    } else if (ap.show_comment && !c.comment.empty()) {
      const CommentParts parts = SplitCommentUtf8(
          c.comment, ap.show_comment_text, ap.show_model_badge, ap.custom_marks);
      r.comment_text = parts.text;
      r.marks = parts.marks;
    }
    const int text_w = r.selected ? ap.highlight_weight : ap.font_weight;
    const float text_px = r.selected ? hl_font_px : font_px;
    r.label_m = measure(r.label, TextRole::kLabel, label_px, ap.label_weight);
    // 抬高序号等于它的基线上方少一截、下方多一截
    if (r.label_m.baseline > 0.0f) r.label_m.baseline += label_rise;
    r.text_m = measure(r.text, TextRole::kCandidate, text_px, text_w);
    r.comment_m = measure(r.comment_text, TextRole::kComment, comment_px, comment_weight);
    BaselineAccumulator ba;
    ba.Add(r.label_m);
    ba.Add(r.text_m);
    ba.Add(r.comment_m);
    r.total_h = std::max({r.label_m.height, r.text_m.height, r.comment_m.height,
                          ba.Span(), text_px * 1.2f, min_cell_h});
    if (ap.item_height_fixed && min_cell_h > 0.0f) r.total_h = min_cell_h;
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
        r.mark_m = measure(r.marks, TextRole::kComment, comment_px * ap.custom_mark_scale, comment_weight);
        r.mark_w = std::max(bm.side, r.mark_m.width);
        if (!ap.item_height_fixed) r.total_h = std::max(r.total_h, r.mark_m.height);
      }
    }
    r.label_gap = r.label.empty() ? 0.0f : label_gap;   // 标签是空格：不要序号，也不留位置
    r.inner_w = r.label_m.width + r.label_gap + r.text_m.width +
                (r.comment_text.empty() ? 0.0f : (comment_gap + r.comment_m.width)) +
                (r.marks.empty() ? 0.0f : (comment_gap + r.mark_lead + r.mark_w));
    r.slack = ap.subpixel ? std::ceil(r.inner_w / s - 1e-3f) * s - r.inner_w : 0.0f;
    r.total_w = r.inner_w + r.slack + cell_pad_l + cell_pad_r;
    // 横排卡片：右侧至少空出与序号同样的宽度，字才在卡片中间；AI 标志或注释占用的就是这块位置
    if (card_grid && ap.orientation == LayoutOrientation::kHorizontal) {
      const float lead = r.label_m.width + r.label_gap;
      const float trail = r.inner_w - lead - r.text_m.width;
      r.total_w += std::max(0.0f, lead - trail) * (1.0f - ap.card_compact);
    }
    rows.push_back(std::move(r));
  }

  const float preedit_px = size_px(ap.preedit_font_size, font_px), ai_badge_px = size_px(ap.ai_badge_font_size, font_px);
  const int preedit_weight = weight_of(ap.preedit_weight, ap.font_weight), ai_badge_weight = weight_of(ap.ai_badge_weight, ap.font_weight);
  TextMetrics preedit_m{};
  const bool has_preedit = ap.show_preedit && !snapshot.preedit.empty();
  if (has_preedit) {
    preedit_m = measure(snapshot.preedit, TextRole::kPreedit, preedit_px, preedit_weight);
  }
  TextMetrics ai_badge_m{};
  const bool has_ai_badge = has_preedit && ap.show_ai_badge && !snapshot.ai_badge.empty();
  if (has_ai_badge) {
    ai_badge_m = measure(snapshot.ai_badge, TextRole::kAiBadge, ai_badge_px, ai_badge_weight);
  }
  const float preedit_row_h = !has_preedit               ? 0.0f
                              : ap.preedit_height > 0.0f ? snap(ap.preedit_height * s)
                                                         : std::max({preedit_m.height, ai_badge_m.height, line_h});

  // 翻页器（横排显示在最后一行末尾，竖排可选贴在最后一行右侧或单独底行）
  const bool has_pager = ap.show_pager && !rows.empty() && (snapshot.page_no > 0 || !snapshot.is_last_page);
  const std::string_view prev_sym = ap.pager_prev.empty() ? std::string_view("<") : std::string_view(ap.pager_prev);
  const std::string_view next_sym = ap.pager_next.empty() ? std::string_view(">") : std::string_view(ap.pager_next);
  const float pager_px = ap.pager_font_size > 0.0f ? std::clamp(ap.pager_font_size, 8.0f, 28.0f) * s : label_px;
  const int pager_weight = ap.pager_weight > 0 ? ap.pager_weight : ap.label_weight;
  const TextMetrics prev_m = has_pager ? measure(prev_sym, TextRole::kPager, pager_px, pager_weight) : TextMetrics{};
  const TextMetrics next_m = has_pager ? measure(next_sym, TextRole::kPager, pager_px, pager_weight) : TextMetrics{};
  const float pager_gap = std::round(6.0f * s);
  // 固定宽度的翻页格：外侧留 2 dp，两格之间留 pager_spacing
  const float pager_cell = has_pager && ap.pager_cell_width > 0.0f ? ap.pager_cell_width * s : 0.0f;
  const float pager_reserve = pager_cell > 0.0f ? pager_cell * 2.0f + (4.0f + ap.pager_spacing) * s : 0.0f;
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

  const float base_pad_x = snap(ap.padding_x * s * spacing_scale);
  const float pill_pad_x = snap(std::max(ap.padding_x, ap.font_size * 0.9f) * s * spacing_scale);
  const float max_panel_px = (ap.max_width > 0.0f) ? std::round(ap.max_width * s) : 0.0f;
  // 左右各留 pad 时，一行最多能有多宽；0 为不限
  auto line_limit = [&](float pad) {
    const float pads = side(ap.padding_left, pad) + side(ap.padding_right, pad);
    return max_panel_px > pads && !ap.overflow_scroll ? max_panel_px - pads : 0.0f;
  };

  float preedit_row_w = has_preedit
                            ? (preedit_pad_x * 2.0f + (ap.subpixel ? std::ceil(preedit_m.width / s - 1e-3f) * s : preedit_m.width) +
                               (has_ai_badge ? (badge_gap + ai_badge_m.width) : 0.0f))
                            : 0.0f;
  float content_w = preedit_row_w;
  float content_h = has_preedit ? (preedit_row_h + (rows.empty() ? 0.0f : pre_gap)) : 0.0f;
  const float rows_top = pad_t + (ap.preedit_below ? 0.0f : content_h);
  float single_line_h = ap.item_height_fixed && min_cell_h > 0.0f ? min_cell_h : std::max(font_px * 1.2f, min_cell_h);

  // 胶囊模板只在单行横排下全圆角；多行或竖排时限制圆角不超过单行高度一半，避免跑道形裁切内容
  bool single_row_pill = pill_requested && ap.orientation == LayoutOrientation::kHorizontal && !has_preedit && rows.empty();
  if (ap.orientation == LayoutOrientation::kHorizontal) {
    if (!rows.empty()) {
      // 翻页箭头跟在最后一行后面占的宽度
      const float pager_tail = !has_pager ? 0.0f : pager_cell > 0.0f ? pager_reserve : item_gap + cell_pad_l + cell_pad_r + pager_w;
      auto wrap = [&](float limit) {
        std::vector<HorizontalLine> lines;
        auto add = [&](HorizontalLine& line, size_t row) {
          if (line.end > line.start) line.width += item_gap;
          else line.start = row;
          line.width += rows[row].total_w;
          line.height = std::max(line.height, rows[row].total_h);
          line.baseline.Add(rows[row].label_m);
          line.baseline.Add(rows[row].text_m);
          line.baseline.Add(rows[row].comment_m);
          line.end = row + 1;
        };
        HorizontalLine cur{};
        for (size_t i = 0; i < rows.size(); ++i) {
          // 最后一个候选要连同翻页箭头一起放得下；它单独占一行也放不下时，箭头另起一行
          const float tail = i + 1 == rows.size() ? pager_tail : 0.0f;
          if (cur.end > cur.start && limit > 0.0f && cur.width + item_gap + rows[i].total_w + tail > limit) {
            lines.push_back(cur);
            cur = HorizontalLine{};
          }
          add(cur, i);
        }
        lines.push_back(cur);
        if (limit > 0.0f && pager_tail > 0.0f && cur.width + pager_tail > limit) {
          HorizontalLine arrows{};
          arrows.start = arrows.end = rows.size();
          arrows.height = cur.height;
          lines.push_back(arrows);
        }
        return lines;
      };
      // 单行胶囊两头留得更宽：按这个宽度排得下一行才算，排不下就按普通留白换行
      if (pill_requested && !has_preedit) {
        h_lines = wrap(line_limit(pill_pad_x));
        single_row_pill = h_lines.size() <= 1;
      }
      if (!single_row_pill) h_lines = wrap(line_limit(base_pad_x));
      float y = rows_top;
      for (size_t li = 0; li < h_lines.size(); ++li) {
        HorizontalLine& line = h_lines[li];
        if (!ap.item_height_fixed || li + 1 < h_lines.size()) line.height = std::max(line.height, line.baseline.Span());
        line.y = y;
        y += line.height + line_gap;
      }

      for (size_t li = 0; li < h_lines.size(); ++li) {
        float lw = h_lines[li].width;
        list_.rows_w = std::max(list_.rows_w, lw);
        if (has_pager && li + 1 == h_lines.size()) {
          lw += pager_tail;
        }
        content_w = std::max(content_w, lw);
        single_line_h = std::max(single_line_h, h_lines[li].height);
      }
      const HorizontalLine& last = h_lines.back();
      content_h = (ap.preedit_below ? content_h : 0.0f) + (last.y - pad_t) + last.height;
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
        content_w = std::max(content_w, last_row_w + (pager_cell > 0.0f ? pager_reserve : item_gap + cell_pad_l + cell_pad_r + pager_w));
      } else {
        content_h += row_gap + pager_h;
        content_w = std::max(content_w, pager_cell > 0.0f ? pager_reserve : pager_w);
      }
    }
  }

  const float pad_x = single_row_pill ? pill_pad_x : base_pad_x;
  const float pad_l = side(ap.padding_left, pad_x), pad_r = side(ap.padding_right, pad_x);

  float panel_w = std::round(content_w + pad_l + pad_r);
  if (ap.min_width > 0.0f) panel_w = std::max(panel_w, std::round(ap.min_width * s));
  if (ap.max_width > 0.0f) panel_w = std::min(panel_w, std::round(ap.max_width * s));
  content_w = std::max(0.0f, panel_w - pad_l - pad_r);
  float panel_h = std::round(content_h + pad_t + pad_b);
  if (ap.min_height > 0.0f) panel_h = std::max(panel_h, std::round(ap.min_height * s));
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
  const RectF panel_rect{ox, oy, ox + panel_w, oy + panel_h};
  // 固定翻页格不随列表滚动，列表只占它左边的部分
  list_.viewport = RectF{ox + pad_l, oy + rows_top, ox + panel_w - pad_r - pager_reserve,
                         oy + panel_h - pad_b - (ap.preedit_below && has_preedit ? preedit_row_h + pre_gap : 0.0f)};
  const float scroll = ap.overflow_scroll
                           ? std::clamp(ap.scroll_x * s, 0.0f, std::max(0.0f, list_.rows_w - list_.viewport.Width()))
                           : 0.0f;
  const float half_short = std::min(panel_w, panel_h) * 0.5f;
  // 经典模板照搬 Windows 现役规则（仅受面板短边一半限制）；
  // 胶囊模板在单行横排下全圆角，竖排/多行时限制为单行高度的 55% 以防跑道形裁切内容。
  const float radius = pill_requested
                           ? (single_row_pill ? half_short : std::min(half_short, single_line_h * 0.55f))
                           : std::min(std::clamp(ap.corner_radius, 0.0f, kMostCorner) * s * corner_scale, half_short);

  const Corners panel_corners = ResolveCorners(ap.corners, radius, s, half_short);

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
    if (minimal_inline) bg.radius = std::min(radius, 4.0f * s);
    else bg.SetCorners(panel_corners);
    bg.color = ap.palette.bg;
    list_.commands.push_back(bg);
  }

  // 5. 背景图与蒙版层（裁剪在面板圆角内）
  if (l_bg_art.visible) EmitBackground(ap, l_bg_art, panel_rect, radius, s, snapshot.elapsed_s, list_.commands);

  // 6. 预编辑行与候选列表
  if (has_preedit && l_content.visible) {
    const float pre_x = ox + pad_l + preedit_pad_x;
    const float pre_top = ap.preedit_below ? panel_h - pad_b - preedit_row_h : pad_t;
    const float pre_y = oy + pre_top + (preedit_row_h - preedit_m.height) * 0.5f;
    DrawCommand cmd{};
    cmd.kind = DrawOpKind::kDrawText;
    cmd.layer = RenderLayer::kContent;
    cmd.blend = l_content.blend;
    cmd.opacity = l_content.opacity;
    cmd.text_role = TextRole::kPreedit;
    list_.header = RectF{snap(pre_x), snap(pre_y), snap(pre_x + preedit_m.width), snap(pre_y + preedit_m.height)};
    cmd.rect = OffsetRect(list_.header, snap(ap.preedit_offset_x * s), -snap(ap.preedit_offset_y * s));
    cmd.font_size_px = preedit_px;
    cmd.font_weight = preedit_weight;
    cmd.color = ap.palette.preedit;
    cmd.text_offset = AppendText(snapshot.preedit);
    cmd.text_length = static_cast<uint32_t>(snapshot.preedit.size());
    list_.commands.push_back(cmd);

    if (has_ai_badge) {
      const float min_bx = pre_x + preedit_m.width + badge_gap;
      const float right_bx = ox + panel_w - pad_r - cell_pad_r - ai_badge_m.width;
      const float bx = std::max(min_bx, right_bx);
      const float by = oy + pre_top + (preedit_row_h - ai_badge_m.height) * 0.5f;
      DrawCommand bcmd{};
      bcmd.kind = DrawOpKind::kDrawText;
      bcmd.layer = RenderLayer::kContent;
      bcmd.blend = l_content.blend;
      bcmd.opacity = l_content.opacity;
      bcmd.text_role = TextRole::kAiBadge;
      const RectF badge{std::round(bx), std::round(by), std::round(bx + ai_badge_m.width), std::round(by + ai_badge_m.height)};
      list_.header = UnionRect(list_.header, badge);
      bcmd.rect = OffsetRect(badge, std::round(ap.ai_badge_offset_x * s), -std::round(ap.ai_badge_offset_y * s));
      bcmd.font_size_px = ai_badge_px;
      bcmd.font_weight = ai_badge_weight;
      bcmd.color = ap.palette.badge;
      bcmd.text_offset = AppendText(snapshot.ai_badge);
      bcmd.text_length = static_cast<uint32_t>(snapshot.ai_badge.size());
      list_.commands.push_back(bcmd);
    }
  }

  auto emit_row = [&](const MeasuredRow& r, float cell_x, float cell_y,
                      float cell_w, float cell_h, const RowBaseline& rb) {
    list_.cells.push_back(RectF{snap(ox + cell_x), snap(oy + cell_y - hl_pad_y),
                                snap(ox + cell_x + cell_w), snap(oy + cell_y + cell_h + hl_pad_y)});
    // 横向滚动时，底板只画看得见的部分
    auto clip = [&](RectF rect) {
      if (ap.overflow_scroll) {
        rect.left = std::clamp(rect.left, list_.viewport.left, list_.viewport.right);
        rect.right = std::clamp(rect.right, list_.viewport.left, list_.viewport.right);
      }
      return rect;
    };
    // 选中框和未选中的卡片用同一个圆角，换选时外形不变
    auto cell_corners = [&](const RectF& rect) {
      const float most = rect.Height() * 0.5f;
      return ResolveCorners(ap.hl_corners, std::min(ap.hl_corner_radius >= 0.0f ? ap.hl_corner_radius * s : radius, most), s, most);
    };
    // CardGrid 模板：未选中候选也绘制独立卡片底板与轻描边
    const RectF card_rect = clip(RectF{std::round(ox + cell_x), std::round(oy + cell_y - hl_pad_y),
                                       std::round(ox + cell_x + cell_w), std::round(oy + cell_y + cell_h + hl_pad_y)});
    if (card_grid && (!r.selected || !ap.show_highlight) && l_hl.visible && card_rect.Width() >= 2.0f) {
      const Corners card_r = cell_corners(card_rect);
      DrawCommand cf{};
      cf.kind = DrawOpKind::kFillRoundedRect;
      cf.layer = RenderLayer::kHighlight;
      cf.blend = l_hl.blend;
      cf.opacity = l_hl.opacity * 0.10f;
      cf.rect = card_rect;
      cf.SetCorners(card_r);
      cf.color = ap.palette.text;
      list_.commands.push_back(cf);

      DrawCommand cs{};
      cs.kind = DrawOpKind::kStrokeRoundedRect;
      cs.layer = RenderLayer::kHighlight;
      cs.blend = l_hl.blend;
      cs.opacity = l_hl.opacity * 0.22f;
      cs.rect = RectF{card_rect.left + 0.5f, card_rect.top + 0.5f,
                      card_rect.right - 0.5f, card_rect.bottom - 0.5f};
      Corners line = card_r;
      for (float& c : line) c = std::max(0.0f, c - 0.5f);
      cs.SetCorners(line);
      cs.stroke_width = 1.0f;
      cs.color = ap.palette.text;
      list_.commands.push_back(cs);
    }

    if (r.selected && l_hl.visible) {
      RectF hl_rect = clip(RectF{snap(ox + cell_x), snap(oy + cell_y - hl_pad_y),
                                 snap(ox + cell_x + cell_w), snap(oy + cell_y + cell_h + hl_pad_y)});
      if (ap.hl_height > 0.0f) {
        const float inset = snap(std::max(0.0f, hl_rect.Height() - ap.hl_height * s) * 0.5f);
        hl_rect.top += inset;
        hl_rect.bottom -= inset;
      }
      const Corners hl_r = cell_corners(hl_rect);
      if (ap.highlight_shadow && ap.show_highlight && !minimal_inline) {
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
        hsh.radius = Largest(hl_r) + sp;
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
        hl.rect = RectF{hl_rect.left + cell_pad_l, hl_rect.bottom - bar_h,
                        hl_rect.right - cell_pad_r, hl_rect.bottom};
        hl.radius = bar_h * 0.5f;
      } else {
        hl.rect = hl_rect;
        hl.SetCorners(hl_r);
      }
      hl.color = ap.palette.hl_bg;
      hl.selected = true;
      if (!ap.show_highlight) hl.opacity = 0.0f;   // 位置还要留给点选
      list_.selected = static_cast<int>(list_.cells.size()) - 1, list_.highlight = hl.rect;
      list_.commands.push_back(hl);
    }

    if (!l_content.visible) return;
    // 格子宽度取整多出来的部分两侧平分，文字仍居中。卡片右侧补的宽度不算在内
    float tx = ox + cell_x + cell_pad_l + r.slack * 0.5f;
    auto align = [&](const TextMetrics& m) {
      if (!ap.subpixel) return AlignToRow(oy + cell_y, cell_h, rb, m);
      return rb.valid && m.baseline > 0.0f ? rb.baseline_y - m.baseline : oy + cell_y + (cell_h - m.height) * 0.5f;
    };
    const float label_y = align(r.label_m) - snap(ap.label_offset_y * s);
    const float text_y = align(r.text_m) - snap(ap.text_offset_y * s);
    const float label_dx = snap(ap.label_offset_x * s), text_dx = snap(ap.text_offset_x * s);
    const float comment_dx = snap(ap.comment_offset_x * s), comment_dy = snap(ap.comment_offset_y * s);
    const Rgba sel_text_color = minimal_inline ? ap.palette.hl_bg : ap.palette.hl_fg;
    Rgba sel_secondary = sel_text_color;
    sel_secondary.a = static_cast<uint8_t>(std::lround(sel_text_color.a * std::clamp(ap.secondary_opacity, 0.0f, 1.0f)));
    if (!r.label.empty()) {
      DrawCommand cmd{};
      cmd.kind = DrawOpKind::kDrawText;
      cmd.layer = RenderLayer::kContent;
      cmd.blend = l_content.blend;
      cmd.opacity = l_content.opacity;
      cmd.text_role = TextRole::kLabel;
      cmd.rect = RectF{snap(tx) + label_dx, label_y, snap(tx + r.label_m.width) + label_dx, label_y + r.label_m.height};
      cmd.font_size_px = label_px;
      cmd.font_weight = ap.label_weight;
      cmd.selected = r.selected;
      cmd.color = r.selected ? ap.palette.hl_label.value_or(sel_secondary) : ap.palette.label;
      cmd.text_offset = AppendText(r.label);
      cmd.text_length = static_cast<uint32_t>(r.label.size());
      list_.commands.push_back(cmd);
    }
    tx += r.label_m.width + r.label_gap;

    {
      DrawCommand cmd{};
      cmd.kind = DrawOpKind::kDrawText;
      cmd.layer = RenderLayer::kContent;
      cmd.blend = l_content.blend;
      cmd.opacity = l_content.opacity;
      cmd.text_role = TextRole::kCandidate;
      cmd.rect = RectF{snap(tx) + text_dx, text_y, snap(tx + r.text_m.width) + text_dx, text_y + r.text_m.height};
      cmd.font_size_px = r.selected ? hl_font_px : font_px;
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
      const float cy = align(r.comment_m) - comment_dy;
      DrawCommand cmd{};
      cmd.kind = DrawOpKind::kDrawText;
      cmd.layer = RenderLayer::kContent;
      cmd.blend = l_content.blend;
      cmd.opacity = l_content.opacity;
      cmd.text_role = TextRole::kComment;
      cmd.rect = RectF{snap(tx) + comment_dx, cy, snap(tx + r.comment_m.width) + comment_dx, cy + r.comment_m.height};
      cmd.font_size_px = comment_px;
      cmd.font_weight = comment_weight;
      cmd.selected = r.selected;
      cmd.color = r.selected ? ap.palette.hl_comment.value_or(sel_secondary) : ap.palette.comment;
      cmd.text_offset = AppendText(r.comment_text);
      cmd.text_length = static_cast<uint32_t>(r.comment_text.size());
      list_.commands.push_back(cmd);
      tx += r.comment_m.width;
    }

    if (!r.marks.empty()) {
      tx += comment_gap + r.mark_lead + snap(ap.badge_shift_x * s);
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
          mcmd.font_weight = comment_weight;
          mcmd.color = r.selected ? ap.palette.hl_marker.value_or(sel_text_color) : ap.palette.marker;
          mcmd.text_offset = AppendText(pm.symbol);
          mcmd.text_length = static_cast<uint32_t>(pm.symbol.size());
          list_.commands.push_back(mcmd);
          tx += r.mark_side + r.mark_gap;
        }
      } else {
        const float mark_y = align(r.mark_m) - snap(ap.badge_offset_y * s);   // 与候选文字同一条基线
        DrawCommand mcmd{};
        mcmd.kind = DrawOpKind::kDrawMarker;
        mcmd.layer = RenderLayer::kContent;
        mcmd.blend = l_content.blend;
        mcmd.opacity = l_content.opacity;
        mcmd.marker_kind = MarkerKind::kCustom;
        mcmd.rect = RectF{std::round(tx), mark_y, std::round(tx + r.mark_w), mark_y + r.mark_m.height};
        mcmd.font_size_px = comment_px * ap.custom_mark_scale;
        mcmd.selected = r.selected;
        mcmd.font_weight = comment_weight;
        mcmd.color = r.selected ? ap.palette.hl_marker.value_or(sel_text_color) : ap.palette.marker;
        mcmd.text_offset = AppendText(r.marks);
        mcmd.text_length = static_cast<uint32_t>(r.marks.size());
        list_.commands.push_back(mcmd);
      }
    }
  };

  float cur_y = rows_top;
  float last_v_row_y = rows_top;
  float last_v_row_h = 0.0f;
  float last_h_end_x = pad_l;
  float last_h_row_y = rows_top;
  float last_h_row_h = 0.0f;

  if (ap.orientation == LayoutOrientation::kHorizontal) {
    for (const HorizontalLine& line : h_lines) {
      // 同一横排行的所有候选共享同一条基线，避免含 Emoji 项与汉字项基线错位
      const RowBaseline line_rb = line.baseline.Resolve(oy + line.y, line.height);
      float cur_x = pad_l - scroll;
      for (size_t i = line.start; i < line.end; ++i) {
        RowBaseline rb = line_rb;
        if (ap.subpixel) {  // Mac 每格各自居中
          BaselineAccumulator own;
          own.Add(rows[i].label_m);
          own.Add(rows[i].text_m);
          own.Add(rows[i].comment_m);
          rb = own.Resolve(oy + line.y, line.height);
        }
        emit_row(rows[i], cur_x, line.y, rows[i].total_w, line.height, rb);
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
      emit_row(rows[i], pad_l, cur_y, content_w, rows[i].total_h, rb);
      last_v_row_y = cur_y;
      last_v_row_h = rows[i].total_h;
      cur_y += rows[i].total_h + row_gap;
    }
  }

  // 7. 翻页器指令
  if (has_pager && l_content.visible) {
    const float px0 =
        (ap.orientation == LayoutOrientation::kHorizontal)
            ? std::round(ox + last_h_end_x + cell_pad_l)
            : std::round(ox + panel_w - pad_r - (ap.vertical_pager_inline ? cell_pad_r : 0.0f) - pager_w);
    const float lift = ap.pager_lift * s;
    const float py0 =
        (ap.orientation == LayoutOrientation::kHorizontal)
            ? std::round(oy + last_h_row_y + (last_h_row_h - pager_h) * 0.5f - lift)
            : (ap.vertical_pager_inline
                   ? std::round(oy + last_v_row_y + (last_v_row_h - pager_h) * 0.5f - lift)
                   : std::round(oy + cur_y));
    auto push_pager = [&](std::string_view sym, float x, const TextMetrics& m, bool dim) {
      DrawCommand p{};
      p.kind = DrawOpKind::kDrawText;
      p.layer = RenderLayer::kContent;
      p.blend = l_content.blend;
      p.opacity = l_content.opacity * (dim ? 0.3f : 1.0f);
      p.text_role = TextRole::kPager;
      p.dim = dim;
      p.rect = OffsetRect(RectF{std::round(x), py0, std::round(x + m.width), py0 + m.height},
                          snap(ap.pager_offset_x * s), -snap(ap.pager_offset_y * s));
      p.font_size_px = pager_px;
      p.font_weight = pager_weight;
      p.color = ap.palette.pager.value_or(ap.palette.label);
      p.text_offset = AppendText(sym);
      p.text_length = static_cast<uint32_t>(sym.size());
      list_.commands.push_back(p);
    };
    float prev_x = px0, next_x = px0 + prev_m.width + pager_gap;
    if (pager_cell > 0.0f) {
      const float right = ox + panel_w - pad_r - 2.0f * s;
      next_x = right - pager_cell * 0.5f - next_m.width * 0.5f;
      prev_x = right - ap.pager_spacing * s - pager_cell * 1.5f - prev_m.width * 0.5f;
    }
    push_pager(prev_sym, prev_x, prev_m, snapshot.page_no <= 0);
    push_pager(next_sym, next_x, next_m, snapshot.is_last_page);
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

    EmitFrame(ap, l_border, panel_rect, s, list_.commands);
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

const DisplayList& RenderSession::BuildNotice(int width, int height, float radius, bool as_selected) {
  list_.Clear();
  list_.canvas_w = list_.panel_w = std::max(0, width);
  list_.canvas_h = list_.panel_h = std::max(0, height);
  DrawCommand panel{};
  panel.selected = as_selected;
  panel.layer = as_selected ? RenderLayer::kHighlight : RenderLayer::kPanelFill;
  panel.rect = RectF{0.0f, 0.0f, static_cast<float>(list_.panel_w), static_cast<float>(list_.panel_h)};
  panel.radius = std::min(std::max(0.0f, radius), std::min(panel.rect.right, panel.rect.bottom) * 0.5f);
  list_.commands.push_back(panel);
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
      kind = HitKind::kMarker;
    } else if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight) {
      kind = c.selected ? HitKind::kHighlight : HitKind::kCard;
    }
    if (kind != HitKind::kNone && !c.rect.Empty()) out.push_back({kind, c.selected, c.rect});
  }
  return out;
}

}  // namespace suzu::render
