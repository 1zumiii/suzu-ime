#include "suzu/appearance/appearance.h"
#include "suzu/appearance/c_api.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#include "json_edit.h"
#include "nodes.h"
#include "scene_editor.h"
#include "suzu/render/text_style.h"

namespace suzu::appearance {
namespace {

enum class Kind { kNumber, kInteger, kAnchor, kBool, kColor, kOptionalColor, kChoice, kText, kFile, kScene, kRamp };
// 行为项不随个性装饰开关变化，也不进外观包；other_* 是旧版给装饰开关另一种状态存的样式，只原样保留；分块边框只写有图片的位置
enum class Group { kBehavior, kBasic, kDecoration, kPiece };
constexpr const char* kKindNames[] = {"number", "integer", "anchor", "bool", "color", "optional_color", "choice", "text", "file", "scene", "ramp"};
constexpr const char* kGroupNames[] = {"behavior", "basic", "decoration", "piece"};

struct Key {
  std::string key;
  Kind kind;
  Group group;
  Value def;
  double min = 0, max = 0;
  std::vector<std::string> options;
  std::string mac;         // Mac 外观文件与外观包里的键名，空为不写
  double least = 0;        // 大于 0：取 0 表示跟随，其余不小于它
  bool sparse = false;     // 外观包里等于默认值时不写，旧版读到的和以前一样
  bool recent = false;     // kStrokesSince 才有的：外观包用到时标上最低版本
  bool latest = false;     // kRecentSceneSince 才有的，同上
  bool newest = false;     // kSurroundingsSince 才有的，同上
  bool nested = false;     // Mac 的键收在 nodeStyles 里，新增时 Swift 不用加字段
  bool can_off = false;    // 颜色可以写 none：明确不要，也不跟随
};

constexpr std::array<std::pair<const char*, const char*>, 8> kPieces{{{"top_left", "topLeft"}, {"top", "top"}, {"top_right", "topRight"}, {"left", "left"},
                                                                    {"right", "right"}, {"bottom_left", "bottomLeft"}, {"bottom", "bottom"}, {"bottom_right", "bottomRight"}}};
constexpr std::array<std::pair<const char*, const char*>, 7> kPartFields{{{"scale", "scale"}, {"x", "x"}, {"y", "y"}, {"edge", "edge"}, {"pixelated", "pixelated"},
                                                                        {"remove_background", "removeBackground"}, {"restore_pixels", "restorePixels"}}};

std::string Camel(const std::string& snake) {
  std::string out;
  for (size_t i = 0; i < snake.size(); ++i) {
    if (snake[i] != '_') out += snake[i];
    else if (++i < snake.size()) out += static_cast<char>(snake[i] - 'a' + 'A');
  }
  return out;
}

const std::vector<Key>& Keys() {
  static const auto* keys = [] {
    auto* t = new std::vector<Key>();
    auto num = [&](Group g, const char* key, double def, double lo, double hi, bool shared = true) -> Key& {
      t->push_back({key, Kind::kNumber, g, Number(def), lo, hi, {}, shared ? Camel(key) : ""});
      return t->back();
    };
    auto whole = [&](Group g, const char* key, double def, double lo, double hi, bool shared = true) -> Key& {
      Key& k = num(g, key, def, lo, hi, shared);
      k.kind = Kind::kInteger;
      return k;
    };
    auto flag = [&](Group g, const char* key, bool def, bool shared = true) -> Key& {
      t->push_back({key, Kind::kBool, g, Bool(def), 0, 0, {}, shared ? Camel(key) : ""});
      return t->back();
    };
    auto color = [&](Group g, const char* key, const char* def, const char* mac) -> Key& {
      t->push_back({key, *def == '\0' ? Kind::kOptionalColor : Kind::kColor, g, String(def), 0, 0, {}, mac});
      return t->back();
    };
    auto pick = [&](Group g, const char* key, std::vector<std::string> options, bool shared = true) -> Key& {
      t->push_back({key, Kind::kChoice, g, String(options[0]), 0, 0, options, shared ? Camel(key) : ""});
      return t->back();
    };
    auto name = [&](Kind kind, Group g, const char* key) { t->push_back({key, kind, g, String(""), 0, 0, {}, Camel(key)}); };

    constexpr Group B = Group::kBehavior, S = Group::kBasic, D = Group::kDecoration, P = Group::kPiece;
    pick(B, "layout", {"horizontal", "vertical"}, false);
    whole(B, "page_size", 5, 3, 9, false);
    flag(B, "show_preedit", false, false);
    flag(B, "show_comment", true, false);
    flag(B, "show_comment_text", true, false);
    flag(B, "show_model_badge", true, false);

    pick(S, "theme", {"system", "light", "dark", "custom"}, false);
    name(Kind::kText, S, "font_family");
    name(Kind::kScene, S, "scene_theme");
    flag(S, "scene_custom_colors", false);
    num(S, "scene_light", 1, 0, 2);
    num(S, "scene_shadow", 1, 0, 2);
    num(S, "scene_speed", 1, 0, 2);
    num(S, "font_size", 16, 12, 24);
    num(S, "label_font_size", 16, 9, 24);
    flag(S, "bold_highlight", false);
    // 字重 100～900。高亮词、序号 0 为跟随：高亮按 bold_highlight（开时至少 600），序号跟候选文字
    whole(S, "font_weight", 400, 100, 900);
    whole(S, "highlight_font_weight", 0, 0, 900).least = 100;
    whole(S, "label_font_weight", 0, 0, 900).least = 100;
    // 默认配色与内置的浅色相同，便于从“浅色”改起
    color(S, "color_panel_bg", "#FCFCFD", "panelBackgroundHex");
    color(S, "color_highlight_bg", "#E0EEFF", "highlightBackgroundHex");
    color(S, "color_text", "#1F2937", "textColorHex");
    color(S, "color_highlight_text", "#0F4C9C", "highlightTextColorHex");
    color(S, "color_label", "#1F2937", "labelColorHex");
    color(S, "color_comment", "#6B7280", "commentColorHex");
    num(S, "corner_radius", 6, 0, 40);
    num(S, "item_height", 24, 18, 44);
    num(S, "item_padding_x", 8, 0, 28);
    num(S, "item_spacing", 6, 0, 16);
    num(S, "panel_padding_x", 8, 0, 24);
    num(S, "panel_padding_y", 7, 0, 20);
    flag(S, "show_pagination", true);
    // 翻页箭头。没有颜色、字号字重 0、间距 -1 都是跟随序号；Mac 没有“跟随”，不写由它取默认
    color(S, "color_pager", "", "pagerColorHex").sparse = true;
    Key& pager_size = num(S, "pager_font_size", 0, 0, 28);
    pager_size.least = 8, pager_size.sparse = true;
    Key& pager_weight = whole(S, "pager_font_weight", 0, 0, 900);
    pager_weight.least = 100, pager_weight.sparse = true;
    num(S, "pager_spacing", -1, -1, 24).sparse = true;
    flag(S, "show_ai_badge", true, false);
    color(S, "color_ai_badge", "", "aiBadgeColorHex");

    // 描边。只有四边粗细的是旧样式，角上逐渐收细；segmented 时四边、四角各画各的
    auto segments = [&](const std::string& prefix) {
      flag(S, (prefix + "segmented").c_str(), false).sparse = true;
      for (const char* c : {"top_left", "top_right", "bottom_right", "bottom_left"}) num(S, (prefix + "corner_" + c).c_str(), 0, 0, 8).sparse = true;
      for (const char* e : {"top", "right", "bottom", "left"}) num(S, (prefix + "span_" + e).c_str(), 0.8, 0, 1).sparse = true;
      flag(S, (prefix + "round_caps").c_str(), false).sparse = true;
    };
    color(S, "border_color", "#C8C8CC", "borderColorHex");
    num(S, "border_width", 0, 0, 8);
    flag(S, "border_per_side", false);
    for (const char* e : {"border_top", "border_right", "border_bottom", "border_left"}) num(S, e, 0, 0, 8);
    segments("border_");
    color(S, "highlight_border_color", "#0F6CBD", "highlightBorderColorHex").sparse = true;
    num(S, "highlight_border_width", 0, 0, 8).sparse = true;
    for (const char* e : {"highlight_border_top", "highlight_border_right", "highlight_border_bottom", "highlight_border_left"}) num(S, e, 0, 0, 8).sparse = true;
    segments("highlight_border_");

    pick(S, "shadow_mode", {"system", "custom", "none"});
    color(S, "shadow_color", "#00000059", "shadowColorHex");
    num(S, "shadow_spread", 0, 0, 20);
    num(S, "shadow_radius", 8, 0, 30);
    num(S, "shadow_offset_x", 0, -20, 20);
    num(S, "shadow_offset_y", 3, -20, 20);
    flag(S, "highlight_shadow", false);
    color(S, "highlight_shadow_color", "#00000040", "highlightShadowColorHex");
    num(S, "highlight_shadow_spread", 0, 0, 20);
    num(S, "highlight_shadow_radius", 3, 0, 30);
    num(S, "highlight_shadow_offset_x", 0, -20, 20);
    num(S, "highlight_shadow_offset_y", 1, -20, 20);
    num(S, "badge_scale", 1, 0.5, 2);
    num(S, "badge_offset_x", 0, -8, 8);
    num(S, "badge_offset_y", 0, -8, 8);

    // 每种文字和容器的基础属性。默认都是跟随（字号、字重、宽高 0，间距、内边距、圆角 -1，颜色、字体为空），画出来与没有这些键时一样
    const auto recent = [](Key& k) -> Key& { k.sparse = k.recent = true; return k; };
    const auto follow = [&](Key& k, double least) { recent(k).least = least; };
    for (const char* k : {"label_font_family", "comment_font_family", "preedit_font_family", "ai_badge_font_family", "pager_font_family"}) {
      name(Kind::kText, S, k);
      recent(t->back());
    }
    for (const char* k : {"highlight_font_size", "comment_font_size", "preedit_font_size", "ai_badge_font_size"}) follow(num(S, k, 0, 0, 28), 8);
    for (const char* k : {"comment_font_weight", "preedit_font_weight", "ai_badge_font_weight"}) follow(whole(S, k, 0, 0, 900), 100);
    recent(color(S, "color_marker", "", "markerColorHex"));
    recent(color(S, "color_preedit", "", "preeditColorHex"));
    recent(color(S, "color_highlight_label", "", "highlightLabelColorHex"));
    recent(color(S, "color_highlight_comment", "", "highlightCommentColorHex"));
    recent(color(S, "color_highlight_marker", "", "highlightMarkerColorHex"));
    recent(num(S, "badge_stroke", 1, 0.5, 3));   // AI 标记的线宽，相对默认的倍数
    for (const char* k : {"label_offset_x", "label_offset_y", "text_offset_x", "text_offset_y", "comment_offset_x", "comment_offset_y", "badge_shift_x",
                          "preedit_offset_x", "preedit_offset_y", "ai_badge_offset_x", "ai_badge_offset_y", "pager_offset_x", "pager_offset_y"}) {
      recent(num(S, k, 0, -20, 20));
    }
    for (const char* k : {"label_spacing", "comment_spacing", "preedit_spacing", "line_spacing"}) recent(num(S, k, -1, -1, 24));
    recent(num(S, "ai_badge_spacing", -1, -1, 60));
    for (const char* k : {"panel_padding_top", "panel_padding_right", "panel_padding_bottom", "panel_padding_left", "item_padding_left", "item_padding_right",
                          "preedit_padding_x"}) {
      recent(num(S, k, -1, -1, 60));
    }
    recent(num(S, "highlight_corner_radius", -1, -1, 40));
    follow(num(S, "highlight_height", 0, 0, 60), 8);
    follow(num(S, "preedit_height", 0, 0, 60), 16);
    follow(num(S, "panel_min_width", 0, 0, 800), 40);
    follow(num(S, "panel_max_width", 0, 0, 1600), 200);
    // 文字的发光，每种文字、每个状态同一组。没设时选中跟随平时，其余文字跟随同状态的候选文字，箭头没设就是不发光。
    // 强度 0 是调到了 0，效果还在；-1 才是没设。颜色写 none 是明确不要
    for (const char* k : {"text", "highlight_text", "label", "highlight_label", "comment", "highlight_comment", "marker", "highlight_marker", "pager", "disabled_pager"}) {
      const std::string prefix = std::string(k) + "_glow_";
      const std::string_view name(k);
      const bool own = name != "text" && name != "highlight_text";
      const auto add = [own](Key& key) -> Key& { key.sparse = key.latest = true, key.nested = own; return key; };
      add(color(S, (prefix + "color").c_str(), "", (Camel(prefix + "color") + "Hex").c_str())).can_off = name != "text";
      add(num(S, (prefix + "size").c_str(), 0, 0, 12)).least = 1;
      add(num(S, (prefix + "strength").c_str(), -1, -1, 2));
    }
    // 序号和注释的默认颜色从哪来：own 用自己的，text 跟随候选文字。自己的颜色照样存着，关掉跟随就回来
    for (const char* k : {"label_color_from", "comment_color_from"}) {
      Key& from = pick(S, k, {"own", "text"});
      from.sparse = from.latest = from.nested = true;
    }
    Key& disabled = color(S, "color_disabled_pager", "", "disabledPagerColorHex");
    disabled.sparse = disabled.latest = disabled.nested = true;
    // 四个角分开设，-1 跟随统一的圆角；选中底板可以不画
    const auto newest = [](Key& k) -> Key& { k.sparse = k.newest = k.nested = true; return k; };
    for (const char* p : {"corner_", "highlight_corner_"}) {
      for (const char* c : {"top_left", "top_right", "bottom_right", "bottom_left"}) newest(num(S, (std::string(p) + c).c_str(), -1, -1, 40));
    }
    newest(flag(S, "show_highlight", true));
    // 两个翻页箭头看得见的边之间的距离，-1 为没设，仍按 pager_spacing
    newest(num(S, "pager_gap", -1, -1, 40));
    // 字间距和斜体，两种状态共用
    for (const char* k : {"text", "label", "comment", "preedit", "ai_badge"}) {
      newest(num(S, (std::string(k) + "_letter_spacing").c_str(), 0, -2, 20));      newest(flag(S, (std::string(k) + "_italic").c_str(), false));
    }
    // 文字的填充和模糊各状态自己设；描边、投影、内发光、内阴影的跟随关系与发光相同，没写颜色时整组跟随，写了颜色就整组用自己的
    for (const char* k : {"text", "highlight_text", "label", "highlight_label", "comment", "highlight_comment", "marker", "highlight_marker", "pager", "disabled_pager"}) {
      const std::string prefix = std::string(k) + "_outline_";
      newest(color(S, (prefix + "color").c_str(), "", (Camel(prefix + "color") + "Hex").c_str())).can_off = std::string_view(k) != "text";
      newest(num(S, (prefix + "width").c_str(), 1, 0, 4));
      newest(pick(S, (prefix + "position").c_str(), {"outside", "center", "inside"}));
      name(Kind::kRamp, S, (prefix + "ramp").c_str());
      newest(t->back());
      newest(num(S, (prefix + "angle").c_str(), 90, 0, 360));
      const std::string own = std::string(k) + "_";
      newest(pick(S, (own + "fill").c_str(), {"solid", "linear", "radial", "image"}));
      name(Kind::kRamp, S, (own + "fill_ramp").c_str());
      newest(t->back());
      newest(num(S, (own + "fill_angle").c_str(), 90, 0, 360));
      name(Kind::kFile, S, (own + "fill_image").c_str());
      newest(t->back());
      newest(num(S, (own + "blur").c_str(), 0, 0, 8));
      const auto effect = [&](const char* id) {
        const std::string head = own + id + "_";
        newest(color(S, (head + "color").c_str(), "", (Camel(head + "color") + "Hex").c_str())).can_off = std::string_view(k) != "text";
        return head;
      };
      for (const char* id : {"shadow", "inner_shadow"}) {
        const std::string head = effect(id);
        newest(num(S, (head + "x").c_str(), 0, -20, 20));
        newest(num(S, (head + "y").c_str(), 1, -20, 20));
        newest(num(S, (head + "blur").c_str(), 2, 0, 20));
      }
      const std::string head = effect("inner_glow");
      newest(num(S, (head + "size").c_str(), 2, 0, 12));
      newest(num(S, (head + "strength").c_str(), 1, 0, 2));
    }
    pick(S, "render_template", {"classic", "pill", "card_grid", "minimal_inline"});
    color(S, "panel_gradient_end", "", "panelGradientEndHex");
    num(S, "panel_gradient_angle", 135, -360, 360);
    color(S, "highlight_gradient_end", "", "highlightGradientEndHex");
    num(S, "highlight_gradient_angle", 0, -360, 360);
    flag(S, "glass_sheen", false);

    flag(D, "decorations_enabled", false);
    name(Kind::kFile, D, "background_image");
    name(Kind::kFile, D, "background_source");
    pick(D, "background_fit", {"height", "fill", "fit", "tile"});
    color(D, "background_mask_color", "#000000", "backgroundMaskHex");
    num(D, "background_mask_opacity", 0, 0, 0.95);
    flag(D, "background_restore_pixels", true);
    flag(D, "background_pixelated", false);
    num(D, "background_align", 0, 0, 1).kind = Kind::kAnchor;
    flag(D, "background_repeat", false);
    flag(D, "background_scroll", false);
    num(D, "background_scroll_speed", 12, 2, 80);
    name(Kind::kFile, D, "widget_image");
    name(Kind::kFile, D, "widget_source");
    flag(D, "widget_remove_background", true);
    flag(D, "widget_restore_pixels", true);
    flag(D, "widget_pixelated", false);
    flag(D, "widget_flipped", false);
    num(D, "widget_size", 40, 16, 160);
    num(D, "widget_anchor", 0, 0, 1).kind = Kind::kAnchor;
    num(D, "widget_x", 8, -600, 600);
    num(D, "widget_y", 0, -160, 160);
    pick(D, "frame_mode", {"whole", "pieces"});
    name(Kind::kFile, D, "frame_image");
    name(Kind::kFile, D, "frame_source");
    flag(D, "frame_remove_background", false);
    flag(D, "frame_restore_pixels", true);
    flag(D, "frame_pixelated", false);
    for (const char* e : {"frame_slice_top", "frame_slice_right", "frame_slice_bottom", "frame_slice_left"}) whole(D, e, 0, 0, 16384);
    pick(D, "frame_edge", {"tile", "stretch"});
    num(D, "frame_scale", 2, 0.25, 8);

    for (const auto& piece : kPieces) {
      const std::string image = std::string("frame_piece_") + piece.first, part = std::string("frame_part_") + piece.first + "_";
      t->push_back({image, Kind::kFile, P, String(""), 0, 0, {}, ""});
      t->push_back({image + "_source", Kind::kFile, P, String(""), 0, 0, {}, ""});
      num(P, (part + "scale").c_str(), 0.5, 0.25, 8, false);
      num(P, (part + "x").c_str(), 0, -64, 64, false);
      num(P, (part + "y").c_str(), 0, -64, 64, false);
      pick(P, (part + "edge").c_str(), {"stretch", "tile"}, false);
      flag(P, (part + "pixelated").c_str(), false, false);
      flag(P, (part + "remove_background").c_str(), false, false);
      flag(P, (part + "restore_pixels").c_str(), false, false);
    }
    return t;
  }();
  return *keys;
}

const Key* FindKey(std::string_view key) {
  static const auto* by_key = [] {
    auto* m = new std::map<std::string, const Key*, std::less<>>();
    for (const Key& k : Keys()) (*m)[k.key] = &k;
    return m;
  }();
  const auto it = by_key->find(key);
  return it != by_key->end() ? it->second : nullptr;
}

bool IsColor(const std::string& s) {
  return (s.size() == 7 || s.size() == 9) && s[0] == '#' && s.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos;
}
// 只收目录下的文件名，不收路径
bool IsFileName(const std::string& s) {
  return s.empty() || (s.size() <= 180 && s[0] != '.' && s.find("..") == std::string::npos &&
                       s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == std::string::npos);
}
bool IsFontFamily(const std::string& s) {
  return s.size() <= 128 && std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F || c == '"' || c == '\\'; });
}

std::string Text(double v) { return Write(Number(std::round(v * 10000) / 10000)); }

// 收好一个值。写坏时 why 说明原因，返回能收进范围的值或默认值
Value Coerce(const Key& k, const Value* v, std::string& why) {
  if (v == nullptr) return k.def;
  const bool text = v->Is(Value::Kind::kString);
  switch (k.kind) {
    case Kind::kNumber:
    case Kind::kInteger:
    case Kind::kAnchor: {
      const bool number = v->Is(Value::Kind::kNumber);
      if (!number || v->number < k.min || v->number > k.max) why = "必须在 " + Text(k.min) + " 到 " + Text(k.max) + " 之间";
      if (!number) return k.def;
      double n = std::clamp(v->number, k.min, k.max);
      if (k.kind == Kind::kAnchor) n = n < 0.25 ? 0 : n > 0.75 ? 1 : 0.5;  // 左、中、右三档
      if (k.kind == Kind::kInteger) n = std::round(n);
      if (k.least > 0 && n > 0) n = std::max(n, k.least);
      if (k.min == -1 && n < 0) n = -1;  // 间距：负数一律是跟随
      return Number(std::round(n * 10000) / 10000);
    }
    case Kind::kBool:
      if (v->Is(Value::Kind::kBool)) return *v;
      why = "必须为布尔值";
      return k.def;
    case Kind::kColor:
    case Kind::kOptionalColor: {
      if (text && v->string.empty() && k.kind == Kind::kOptionalColor) return *v;
      if (text && k.can_off && v->string == "none") return *v;
      if (!text || !IsColor(v->string)) {
        why = k.kind == Kind::kColor ? "必须是 #RRGGBB 或 #RRGGBBAA 格式的颜色" : "必须是空字符串或 #RRGGBB / #RRGGBBAA 格式的颜色";
        return k.def;
      }
      std::string s = v->string;
      for (char& c : s) {
        if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
      }
      return String(s);
    }
    case Kind::kChoice:
      if (text && std::find(k.options.begin(), k.options.end(), v->string) != k.options.end()) return *v;
      why = "的取值无效";
      return k.def;
    case Kind::kText:
      if (text && IsFontFamily(v->string)) return *v;
      why = "必须是不含控制字符、引号和反斜杠，不超过 128 字节的字体名";
      return k.def;
    case Kind::kRamp: {
      if (text && v->string.empty()) return *v;
      render::ColorRamp ramp;
      if (text && render::ParseRamp(v->string, ramp)) {
        std::string s;
        char one[24];
        for (size_t i = 0; i < static_cast<size_t>(ramp.count); ++i) {
          const render::Rgba& c = ramp.color[i];
          std::snprintf(one, sizeof(one), "%s#%02X%02X%02X@", i > 0 ? "," : "", c.r, c.g, c.b);
          s += one + Text(std::round(ramp.at[i] * 1000.0) / 1000.0);
        }
        return String(s);
      }
      why = "必须是 2 到 4 个由小到大排的色标，如 #FF0000@0,#0000FF@1";
      return k.def;
    }
    case Kind::kFile:
    case Kind::kScene:
      if (text && IsFileName(v->string)) return *v;
      why = k.kind == Kind::kFile ? "必须是 skins 目录下的文件名" : "必须是场景主题的文件名";
      return k.def;
  }
  return k.def;
}

// 补全并收好整份外观。error 为空指针时写坏的值取默认值，否则遇到第一个就停
bool Complete(const Value& raw, Value& out, std::string* error) {
  bool ok = true;
  auto read = [&](const Key& k, const std::string& prefix = {}) {
    std::string why, from = prefix + k.key;
    const Value* v = raw.Find(from);
    // 旧键 experimental_shader 的取值就是同名的场景主题，新键没有值时沿用
    if (k.kind == Kind::kScene && (v == nullptr || (v->Is(Value::Kind::kString) && v->string.empty()))) {
      if (const Value* old = raw.Find(prefix + "experimental_shader")) v = old, from = prefix + "experimental_shader";
    }
    Value value = Coerce(k, v, why);
    if (!why.empty() && error != nullptr && ok) {
      *error = from + " " + why;
      ok = false;
    }
    return value;
  };

  out = Object({{"version", Number(kVersion)}});
  for (const Key& k : Keys()) {
    if (k.group == Group::kBehavior || k.group == Group::kBasic) out.object.emplace_back(k.key, read(k));
  }
  // 另一种装饰开关状态下的基础样式，只在存过时写出
  const Value* saved = raw.Find("other_style_saved");
  if (saved != nullptr && !saved->Is(Value::Kind::kBool) && error != nullptr && ok) *error = "other_style_saved 必须为布尔值", ok = false;
  const bool other = FlagOf(&raw, "other_style_saved");
  out.object.emplace_back("other_style_saved", Bool(other));
  for (const Key& k : Keys()) {
    if (other && k.group == Group::kBasic) out.object.emplace_back("other_" + k.key, read(k, "other_"));
  }

  Value decor = Object();
  for (const Key& k : Keys()) {
    if (k.group == Group::kDecoration) decor.object.emplace_back(k.key, read(k));
  }
  const bool pieces = StringOf(&decor, "frame_mode") == "pieces";
  bool shown = !StringOf(&decor, "background_image").empty() || !StringOf(&decor, "widget_image").empty() ||
               (!pieces && !StringOf(&decor, "frame_image").empty());
  Value parts = Object();
  for (const auto& piece : kPieces) {
    const std::string image = std::string("frame_piece_") + piece.first, prefix = std::string("frame_part_") + piece.first + "_";
    const Value file = read(*FindKey(image)), source = read(*FindKey(image + "_source"));
    const bool has = !file.string.empty();
    parts.object.emplace_back(image, file);
    parts.object.emplace_back(image + "_source", source);
    if (!has) continue;
    shown = shown || pieces;
    // 一项参数都没写的旧文件沿用整张图的设置，写了的按分块自己的默认值补
    const bool own = std::any_of(kPartFields.begin(), kPartFields.end(), [&](const auto& f) { return raw.Find(prefix + f.first) != nullptr; });
    Value part = Object();
    for (const auto& f : kPartFields) part.object.emplace_back(prefix + f.first, read(*FindKey(prefix + f.first)));
    if (!own) {
      Set(part, prefix + "scale", *decor.Find("frame_scale"));
      Set(part, prefix + "edge", *decor.Find("frame_edge"));
      Set(part, prefix + "pixelated", *decor.Find("frame_pixelated"));
    }
    // 像素画按整数倍放大，其余 0.25～2 倍
    const double scale = NumberOf(&part, prefix + "scale", 0.5);
    Set(part, prefix + "scale", Number(FlagOf(&part, prefix + "pixelated") ? std::clamp(std::round(scale), 1.0, 8.0) : std::clamp(scale, 0.25, 2.0)));
    for (auto& f : part.object) parts.object.push_back(std::move(f));
  }
  // 旧文件没有装饰开关：原来显示着装饰就算开着
  if (raw.Find("decorations_enabled") == nullptr) Set(decor, "decorations_enabled", Bool(shown));
  for (Value* group : {&decor, &parts}) {
    for (auto& f : group->object) out.object.push_back(std::move(f));
  }
  return ok;
}

bool Same(const Value& a, const Value& b) { return Write(a) == Write(b); }

Value Tidy(const Value& args, std::string_view key) {
  const Value* v = FindObject(&args, key);
  Value out;
  Complete(v != nullptr ? *v : Object(), out, nullptr);
  return out;
}

Value Describe(const Key& k) {
  Value o = Object({{"key", String(k.key)}, {"kind", String(kKindNames[static_cast<size_t>(k.kind)])}, {"group", String(kGroupNames[static_cast<size_t>(k.group)])},
                    {"default", k.def}});
  if (k.min != k.max) Set(o, "min", Number(k.min)), Set(o, "max", Number(k.max));
  if (!k.options.empty()) Set(o, "options", Strings(k.options));
  if (!k.mac.empty()) Set(o, "mac", String(k.mac));
  if (k.nested) Set(o, "nested", Bool(true));
  if (k.can_off) Set(o, "can_off", Bool(true));
  if (k.least > 0) Set(o, "least", Number(k.least));
  return o;
}

Value Schema() {
  Value keys = Array(), pieces = Array();
  for (const Key& k : Keys()) {
    keys.array.push_back(Describe(k));
  }
  for (const auto& p : kPieces) pieces.array.push_back(Strings({p.first, p.second}));
  return Object({{"version", Number(kVersion)}, {"keys", std::move(keys)}, {"pieces", std::move(pieces)}});
}

// 开关装饰只管图片显不显示，配色、排版和场景都不动
Value SetDecorations(const Value& args) {
  Value flat = Tidy(args, "flat");
  const bool on = FlagOf(&args, "on");
  Set(flat, "decorations_enabled", Bool(on));
  return flat;
}

// 导入外观包后保留本机另一种开关状态的基础样式和行为项；包里带的那套属于作者，不用
Value Adopt(const Value& args) {
  Value next = Tidy(args, "imported");
  const Value current = Tidy(args, "current");
  const bool same = Same(*next.Find("decorations_enabled"), *current.Find("decorations_enabled"));
  Set(next, "other_style_saved", Bool(!same || FlagOf(&current, "other_style_saved")));
  for (const Key& k : Keys()) {
    if (k.group == Group::kBehavior) Set(next, k.key, *current.Find(k.key));
    if (k.group != Group::kBasic) continue;
    const Value* v = current.Find((same ? "other_" : "") + k.key);
    if (v != nullptr) Set(next, "other_" + k.key, *v);
    else Remove(next, "other_" + k.key);
  }
  return Tidy(Object({{"flat", std::move(next)}}), "flat");
}

// 外观包里的 appearance.json（驼峰键，分块边框是嵌套的对象）。包里没有配色方案，一律按自定义
Value FromPackage(const Value& args) {
  const Value* mac = FindObject(&args, "package");
  if (mac == nullptr) return Object({{"error", String("not an object")}});
  Value flat = Object();
  for (const Key& k : Keys()) {
    const Value* from = k.nested ? FindObject(mac, "nodeStyles") : mac;
    const Value* v = k.mac.empty() || from == nullptr ? nullptr : from->Find(k.mac);
    if (v != nullptr) flat.object.emplace_back(k.key, *v);
  }
  if (const Value* old = mac->Find("experimentalShader")) flat.object.emplace_back("experimental_shader", *old);
  flat.object.emplace_back("theme", String("custom"));
  for (const auto& [piece, name] : kPieces) {
    const std::string image = std::string("frame_piece_") + piece;
    if (const Value* o = FindObject(mac, "framePieces"); o != nullptr && o->Find(name) != nullptr) flat.object.emplace_back(image, *o->Find(name));
    if (const Value* o = FindObject(mac, "framePieceSources"); o != nullptr && o->Find(name) != nullptr) flat.object.emplace_back(image + "_source", *o->Find(name));
    if (const Value* o = FindObject(FindObject(mac, "frameParts"), name)) {
      for (const auto& f : kPartFields) {
        if (const Value* v = o->Find(f.second)) flat.object.emplace_back(std::string("frame_part_") + piece + "_" + f.first, *v);
      }
    }
  }
  return Tidy(Object({{"flat", std::move(flat)}}), "flat");
}

// colors 是实际显示的配色（跟随系统、浅色、深色时为内置配色），names 把本机文件名换成包里的。
// 不写行为项、配色方案和另一套样式
Value ToPackage(const Value& args) {
  Value flat = Tidy(args, "flat");
  if (const Value* colors = FindObject(&args, "colors")) {
    for (const auto& c : colors->object) {
      const Key* k = FindKey(c.first);  // 只收颜色：别的键没经过整理，混进来会缺配套的键
      if (k != nullptr && (k->kind == Kind::kColor || k->kind == Kind::kOptionalColor)) Set(flat, c.first, c.second);
    }
  }
  const Value* names = FindObject(&args, "names");
  auto packed = [&](const Value& v) { return String(StringOf(names, v.string, v.string)); };
  Value mac = Object(), nested = Object();
  for (const Key& k : Keys()) {
    const Value* v = flat.Find(k.key);  // 没用到的切片，整理时不写它的键
    if (v == nullptr || k.mac.empty() || (k.sparse && Same(*v, k.def))) continue;
    Set(k.nested ? nested : mac, k.mac, k.kind == Kind::kFile && !v->string.empty() ? packed(*v) : *v);
  }
  if (!nested.object.empty()) Set(mac, "nodeStyles", std::move(nested));
  Value pieces = Object(), sources = Object(), parts = Object();
  for (const auto& [piece, name] : kPieces) {
    const std::string image = std::string("frame_piece_") + piece;
    if (StringOf(&flat, image).empty()) continue;
    Set(pieces, name, packed(*flat.Find(image)));
    if (!StringOf(&flat, image + "_source").empty()) Set(sources, name, packed(*flat.Find(image + "_source")));
    Value part = Object();
    for (const auto& f : kPartFields) Set(part, f.second, *flat.Find(std::string("frame_part_") + piece + "_" + f.first));
    Set(parts, name, std::move(part));
  }
  Set(mac, "framePieces", std::move(pieces));
  Set(mac, "framePieceSources", std::move(sources));
  Set(mac, "frameParts", std::move(parts));
  Set(mac, "suzuThemeVersion", Number(1));
  // 旧版不认识这些，画出来会不一样。画廊据此标最低版本
  bool newer = false, newest = false;
  for (const Key& k : Keys()) {
    const bool used = (k.recent || k.latest) && !Same(*flat.Find(k.key), k.def);
    newer |= used && k.recent, newest |= used && k.latest;
  }
  const bool round = NumberOf(&flat, "corner_radius", 0) > 16 || NumberOf(&flat, "highlight_corner_radius", 0) > 24;   // 旧版的圆角没有这么大
  if (round || std::any_of(Keys().begin(), Keys().end(), [&](const Key& k) { return k.newest && !Same(*flat.Find(k.key), k.def); })) {
    Set(mac, "minAppVersion", String(kSurroundingsSince));
  } else if (newest) {
    Set(mac, "minAppVersion", String(kRecentSceneSince));
  } else if (newer || FlagOf(&flat, "border_segmented") || FlagOf(&flat, "highlight_border_segmented") || NumberOf(&flat, "highlight_border_width", 0) > 0) {
    Set(mac, "minAppVersion", String(kStrokesSince));
  }
  return mac;
}

// 换描边的分法，返回要改的键。name 是 border 或 highlight_border，mode：
// whole 四边一样粗；segments 四边、四角各画各的，从现在的样子起；left_bar 只留左侧一段短竖条
Value BorderMode(const Value& args) {
  static constexpr std::array<const char*, 4> kEdges{"top", "right", "bottom", "left"};
  static constexpr std::array<const char*, 4> kCornerNames{"top_left", "top_right", "bottom_right", "bottom_left"};
  const Value flat = Tidy(args, "flat");
  const std::string prefix = StringOf(&args, "name") + "_", mode = StringOf(&args, "mode");
  if (FindKey(prefix + "segmented") == nullptr) return Object({{"error", String("unknown border")}});
  const bool segmented = FlagOf(&flat, prefix + "segmented"), per_side = FlagOf(&flat, prefix + "per_side");
  auto n = [&](const std::string& key) { return NumberOf(&flat, prefix + key, 0); };
  std::array<double, 4> sides{}, corners{};
  for (size_t i = 0; i < 4; ++i) sides[i] = segmented || per_side ? n(kEdges[i]) : n("width");
  for (size_t i = 0; i < 4; ++i) corners[i] = segmented ? n(std::string("corner_") + kCornerNames[i]) : std::min(sides[i], sides[(i + 3) % 4]);
  const double widest = std::max(*std::max_element(sides.begin(), sides.end()), *std::max_element(corners.begin(), corners.end()));

  Value out = Object();
  auto set = [&](const std::string& key, Value v) {
    if (FindKey(prefix + key) != nullptr) Set(out, prefix + key, std::move(v));
  };
  if (mode == "whole") {
    set("width", Number(widest));
    set("segmented", Bool(false));
    set("per_side", Bool(false));
    return out;
  }
  const bool bar = mode == "left_bar";
  if (!bar && mode != "segments") return Object({{"error", String("unknown mode")}});
  for (size_t i = 0; i < 4; ++i) {
    set(kEdges[i], Number(!bar ? sides[i] : i == 3 ? kLeftBar.width : 0));
    set(std::string("corner_") + kCornerNames[i], Number(bar ? 0 : corners[i]));
    if (bar || !segmented) set(std::string("span_") + kEdges[i], Number(bar && i == 3 ? kLeftBar.span : 0.8));
  }
  if (bar) set("round_caps", Bool(true));
  set("segmented", Bool(true));
  return out;
}

Value CoerceOne(const Value& args) {
  std::string key = StringOf(&args, "key"), why;
  if (key.compare(0, 6, "other_") == 0) key.erase(0, 6);
  const Key* k = FindKey(key);
  return k != nullptr ? Object({{"value", Coerce(*k, args.Find("value"), why)}}) : Object({{"error", String("unknown key")}});
}

bool Read(std::string_view json, Value& out) {
  if (json.substr(0, 3) == "\xEF\xBB\xBF") json.remove_prefix(3);
  std::string error;
  return render::json::Parse(json, out, error, true) && out.Is(Value::Kind::kObject);
}

}  // namespace

Value KeyInfo(std::string_view key) {
  const Key* k = FindKey(key);
  return k != nullptr ? Describe(*k) : Null();
}

bool Normalize(std::string_view flat_json, std::string& out) {
  Value raw, flat;
  if (!Read(flat_json, raw)) return false;
  Complete(raw, flat, nullptr);
  out = Write(flat);
  return true;
}

bool Validate(std::string_view flat_json, std::string& out, std::string& error) {
  Value raw, flat;
  if (!Read(flat_json, raw)) {
    error = "外观 JSON 格式无效";
    return false;
  }
  if (!Complete(raw, flat, &error)) return false;
  out = Write(flat);
  return true;
}

bool Flat::Load(std::string_view flat_json) {
  Value raw, flat;
  if (!Read(flat_json, raw)) return false;
  Complete(raw, flat, nullptr);
  items_.clear();
  for (auto& [key, v] : flat.object) items_[key] = Item{v.number, v.boolean, std::move(v.string)};
  return true;
}
const Flat::Item* Flat::Find(const std::string& key) const {
  const auto it = items_.find(key);
  return it != items_.end() ? &it->second : nullptr;
}
double Flat::Number(const std::string& key) const {
  const Item* i = Find(key);
  return i != nullptr ? i->number : 0.0;
}
bool Flat::Flag(const std::string& key) const {
  const Item* i = Find(key);
  return i != nullptr && i->flag;
}
std::string Flat::Text(const std::string& key) const {
  const Item* i = Find(key);
  return i != nullptr ? i->text : std::string();
}

std::string Call(std::string_view method, std::string_view args_json) {
  Value args;
  if (!Read(args_json.empty() ? "{}" : args_json, args)) return R"({"error":"bad arguments"})";
  if (method == "schema") return Write(Schema());
  if (method == "nodes") return Write(Nodes());
  if (method == "coerce") return Write(CoerceOne(args));
  if (method == "normalize") return Write(Tidy(args, "flat"));
  if (method == "set_decorations") return Write(SetDecorations(args));
  if (method == "adopt") return Write(Adopt(args));
  if (method == "from_package") return Write(FromPackage(args));
  if (method == "to_package") return Write(ToPackage(args));
  if (method == "border_mode") return Write(BorderMode(args));
  if (method == "scene.view") return Write(SceneView(args));
  if (method == "scene.edit") return Write(SceneEdit(args));
  if (method == "scene.blank") return Write(SceneBlank(args));
  if (method == "scene.identity") return Write(SceneIdentity(args));
  return R"({"error":"unknown method"})";
}

}  // namespace suzu::appearance

extern "C" {

char* suzu_appearance_call(const char* method_utf8, const char* args_json_utf8) {
  std::string text;
  try {
    text = suzu::appearance::Call(method_utf8 != nullptr ? method_utf8 : "", args_json_utf8 != nullptr ? args_json_utf8 : "");
  } catch (...) {
    text.clear();
  }
  const char* from = text.empty() ? R"({"error":"internal error"})" : text.c_str();
  char* out = static_cast<char*>(std::malloc(std::strlen(from) + 1));
  if (out != nullptr) std::memcpy(out, from, std::strlen(from) + 1);
  return out;
}

void suzu_appearance_free(char* text) { std::free(text); }

}  // extern "C"
