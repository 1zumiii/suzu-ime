#pragma once
// 排版用到的小工具：图层开关、行内文字的公共基线、推理标识的拆分。

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "suzu/render/display_list.h"

namespace suzu::render {

struct EffectiveLayer {
  bool visible = true;
  float opacity = 1.0f;
  BlendMode blend = BlendMode::kNormal;
};

inline EffectiveLayer ResolveLayer(const RenderPipelineConfig* pipeline, RenderLayer layer) noexcept {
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

inline float AlignToRow(float cell_top, float cell_h, const RowBaseline& rb,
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
inline bool ParseBuiltInMarkers(std::string_view marks, std::vector<ParsedMarker>& out) {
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

}  // namespace suzu::render
