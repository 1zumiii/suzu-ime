#include "appearance_store.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "suzu_core.h"
#include "util/json_lite.h"

namespace suzu::win::server {

namespace {

using JsonKV = std::vector<std::pair<std::string, suzu::input::json::Value>>;
using suzu::input::json::Value;

const Value* FindField(const JsonKV& kv, const std::string& key) {
  for (const auto& item : kv) {
    if (item.first == key) return &item.second;
  }
  return nullptr;
}

// 外观文件全部平铺成一层（parse_flat_object 不认嵌套），键名和范围见 memdb-docs
// ime/tasks/2026-12-18-windows-appearance-gallery-task.md 的附录，与 Mac 的 AppearanceSettings 一一对应。
// 尺寸单位是 96 DPI 下的像素，数值可以带小数。

struct NumberSpec {
  const char* key;
  double min;
  double max;
  double def;
  bool integer = false;
};
struct BoolSpec {
  const char* key;
  bool def;
};
struct ColorSpec {
  const char* key;
  const char* def;
};
struct EnumSpec {
  const char* key;
  const char* def;
  const char* options;  // 用 | 分隔并包在两侧，如 "|a|b|"
};

// 基础样式：开关个性装饰时整组和 other_* 互换。
constexpr NumberSpec kBasicNumbers[] = {
    {"font_size", 12, 24, 16},
    {"label_font_size", 9, 24, 16},
    // 字重 100～900；高亮词、序号 0 为跟随（高亮按 bold_highlight，序号跟候选文字）
    {"font_weight", 100, 900, 400, true},
    {"highlight_font_weight", 0, 900, 0, true},
    {"label_font_weight", 0, 900, 0, true},
    // 翻页箭头：字号、字重 0 和间距 -1 为跟随序号
    {"pager_font_size", 0, 28, 0},
    {"pager_font_weight", 0, 900, 0, true},
    {"pager_spacing", -1, 24, -1},
    {"corner_radius", 0, 16, 6},
    {"item_height", 18, 44, 24},
    {"item_padding_x", 0, 28, 8},
    {"item_spacing", 0, 16, 6},
    {"panel_padding_x", 0, 24, 8},
    {"panel_padding_y", 0, 20, 7},
    {"border_width", 0, 8, 0},
    {"border_top", 0, 8, 0},
    {"border_right", 0, 8, 0},
    {"border_bottom", 0, 8, 0},
    {"border_left", 0, 8, 0},
    {"shadow_spread", 0, 20, 0},
    {"shadow_radius", 0, 30, 8},
    {"shadow_offset_x", -20, 20, 0},
    {"shadow_offset_y", -20, 20, 3},
    {"highlight_shadow_spread", 0, 20, 0},
    {"highlight_shadow_radius", 0, 30, 3},
    {"highlight_shadow_offset_x", -20, 20, 0},
    {"highlight_shadow_offset_y", -20, 20, 1},
    {"scene_light", 0, 2, 1},
    {"scene_shadow", 0, 2, 1},
    {"scene_speed", 0, 2, 1},
    {"badge_scale", 0.5, 2, 1},
    {"badge_offset_x", -8, 8, 0},
    {"badge_offset_y", -8, 8, 0},
    {"panel_gradient_angle", -360, 360, 135},
    {"highlight_gradient_angle", -360, 360, 0},
};
constexpr BoolSpec kBasicBools[] = {
    {"bold_highlight", false},
    {"show_pagination", true},
    {"show_ai_badge", true},
    {"scene_custom_colors", false},
    {"border_per_side", false},
    {"highlight_shadow", false},
    {"glass_sheen", false},
};
// 自定义配色（theme 为 custom 时候选框使用）。默认值为内置浅色配色，便于从“浅色”改起。
constexpr ColorSpec kBasicColors[] = {
    {"color_panel_bg", "#FCFCFD"},
    {"color_highlight_bg", "#E0EEFF"},
    {"color_text", "#1F2937"},
    {"color_highlight_text", "#0F4C9C"},
    {"color_label", "#1F2937"},
    {"color_comment", "#6B7280"},
    {"border_color", "#C8C8CC"},
    {"shadow_color", "#00000059"},
    {"highlight_shadow_color", "#00000040"},
};
constexpr EnumSpec kBasicEnums[] = {
    {"theme", "system", "|system|light|dark|custom|"},
    {"shadow_mode", "system", "|system|custom|none|"},
    {"render_template", "classic", "|classic|pill|card_grid|minimal_inline|"},
};

// 行为项：不属于基础样式。
constexpr NumberSpec kBehaviorNumbers[] = {
    {"page_size", 3, 9, 5, true},
};
constexpr BoolSpec kBehaviorBools[] = {
    {"show_preedit", false},
    {"show_comment", true},
    {"show_comment_text", true},
    {"show_model_badge", true},
};
constexpr EnumSpec kBehaviorEnums[] = {
    {"layout", "horizontal", "|horizontal|vertical|"},
};

// 个性装饰
constexpr NumberSpec kDecorNumbers[] = {
    {"background_mask_opacity", 0, 0.95, 0},
    {"background_scroll_speed", 2, 80, 12},
    {"widget_size", 16, 160, 40},
    {"widget_x", -600, 600, 8},
    {"widget_y", -160, 160, 0},
    {"frame_slice_top", 0, 16384, 0, true},
    {"frame_slice_right", 0, 16384, 0, true},
    {"frame_slice_bottom", 0, 16384, 0, true},
    {"frame_slice_left", 0, 16384, 0, true},
    {"frame_scale", 0.25, 8, 2},
};
constexpr BoolSpec kDecorBools[] = {
    {"background_restore_pixels", true},
    {"background_pixelated", false},
    {"background_repeat", false},
    {"background_scroll", false},
    {"widget_remove_background", true},
    {"widget_restore_pixels", true},
    {"widget_pixelated", false},
    {"widget_flipped", false},
    {"frame_remove_background", false},
    {"frame_restore_pixels", true},
    {"frame_pixelated", false},
};
constexpr ColorSpec kDecorColors[] = {
    {"background_mask_color", "#000000"},
};
constexpr EnumSpec kDecorEnums[] = {
    {"background_fit", "height", "|height|fill|fit|tile|"},
    {"frame_mode", "whole", "|whole|pieces|"},
    {"frame_edge", "tile", "|tile|stretch|"},
};
constexpr const char* kFiles[] = {"background_image", "background_source", "widget_image",
                                  "widget_source", "frame_image", "frame_source"};
constexpr const char* kPieces[] = {"top_left", "top", "top_right", "left",
                                   "right", "bottom_left", "bottom", "bottom_right"};

constexpr size_t kMaxFontFamilyBytes = 128;
constexpr size_t kMaxFileNameBytes = 180;

bool IsHexColor(const std::string& s) {
  if ((s.size() != 7 && s.size() != 9) || s[0] != '#') return false;
  for (size_t i = 1; i < s.size(); ++i) {
    const char c = s[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
          (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

std::string Upper(std::string s) {
  for (char& c : s) {
    if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
  }
  return s;
}

bool IsValidFontFamily(const std::string& s) {
  if (s.size() > kMaxFontFamilyBytes) return false;
  // 候选框按最简单的方式读这个字符串，不处理转义：引号和反斜杠一律不收
  for (unsigned char c : s) {
    if (c < 0x20 || c == 0x7F || c == '"' || c == '\\') return false;
  }
  return true;
}

// 图片只记 skins 目录下的文件名，不收路径
bool IsValidFileName(const std::string& s) {
  if (s.empty()) return true;
  if (s.size() > kMaxFileNameBytes || s[0] == '.' || s.find("..") != std::string::npos) return false;
  for (unsigned char c : s) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

// 整数照原样写，小数最多保留四位，去掉末尾的 0
std::string FormatNumber(double v) {
  if (v == static_cast<double>(static_cast<long long>(v))) {
    return std::to_string(static_cast<long long>(v));
  }
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.4f", v);
  std::string s = buf;
  while (!s.empty() && s.back() == '0') s.pop_back();
  if (!s.empty() && s.back() == '.') s.pop_back();
  return s;
}

// 按规格逐项读出并写进规范化 JSON。prefix 用于 other_* 一组。
class Writer {
 public:
  Writer(const JsonKV& kv, std::ostringstream& out, std::string& error)
      : kv_(kv), out_(out), error_(error) {}

  bool Number(const NumberSpec& n, const std::string& prefix = "") {
    const std::string key = prefix + n.key;
    double value = n.def;
    if (const auto* v = FindField(kv_, key)) {
      if (v->kind != Value::Number || v->num < n.min || v->num > n.max) {
        error_ = key + " 必须在 " + FormatNumber(n.min) + " 到 " + FormatNumber(n.max) + " 之间";
        return false;
      }
      value = n.integer ? std::clamp(std::round(v->num), n.min, n.max) : v->num;
    }
    Emit(key, FormatNumber(value));
    return true;
  }

  bool Bool(const BoolSpec& b, const std::string& prefix = "") {
    const std::string key = prefix + b.key;
    bool value = b.def;
    if (const auto* v = FindField(kv_, key)) {
      if (v->kind != Value::Bool) {
        error_ = key + " 必须为布尔值";
        return false;
      }
      value = v->b;
    }
    Emit(key, value ? "true" : "false");
    return true;
  }

  bool Color(const ColorSpec& c, const std::string& prefix = "") {
    const std::string key = prefix + c.key;
    std::string value = c.def;
    if (const auto* v = FindField(kv_, key)) {
      if (v->kind != Value::String || !IsHexColor(v->str)) {
        error_ = key + " 必须是 #RRGGBB 或 #RRGGBBAA 格式的颜色";
        return false;
      }
      value = Upper(v->str);
    }
    Emit(key, suzu::input::json::quote(value));
    return true;
  }

  bool OptionalColor(const std::string& key) {
    std::string value;
    if (const auto* v = FindField(kv_, key)) {
      if (v->kind != Value::String || (!v->str.empty() && !IsHexColor(v->str))) {
        error_ = key + " 必须是空字符串或 #RRGGBB / #RRGGBBAA 格式的颜色";
        return false;
      }
      value = v->str.empty() ? "" : Upper(v->str);
    }
    Emit(key, suzu::input::json::quote(value));
    return true;
  }

  bool Enum(const EnumSpec& e, const std::string& prefix = "") {
    const std::string key = prefix + e.key;
    std::string value = e.def;
    if (const auto* v = FindField(kv_, key)) {
      const bool ok = v->kind == Value::String && !v->str.empty() &&
                      std::string(e.options).find("|" + v->str + "|") != std::string::npos;
      if (!ok) {
        error_ = key + " 的取值无效";
        return false;
      }
      value = v->str;
    }
    Emit(key, suzu::input::json::quote(value));
    return true;
  }

  bool FontFamily(const std::string& key) {
    std::string value;
    if (const auto* v = FindField(kv_, key)) {
      if (v->kind != Value::String || !IsValidFontFamily(v->str)) {
        error_ = key + " 必须是不含控制字符、引号和反斜杠，不超过 128 字节的字体名";
        return false;
      }
      value = v->str;
    }
    Emit(key, suzu::input::json::quote(value));
    return true;
  }

  // 场景主题：scenes 目录下不含扩展名的文件名
  bool SceneTheme(const std::string& prefix) {
    const std::string key = prefix + "scene_theme";
    std::string value;
    // 旧键 experimental_shader 的取值就是同名的场景主题，新键没有值时沿用
    for (const std::string& from : {key, prefix + "experimental_shader"}) {
      const auto* v = FindField(kv_, from);
      if (v == nullptr || !value.empty()) continue;
      if (v->kind != Value::String || !IsValidFileName(v->str)) {
        error_ = from + " 必须是场景主题的文件名";
        return false;
      }
      value = v->str;
    }
    Emit(key, suzu::input::json::quote(value));
    return true;
  }

  // 返回读到的文件名，出错时 ok 为 false
  std::string File(const std::string& key, bool& ok) {
    ok = true;
    std::string value;
    if (const auto* v = FindField(kv_, key)) {
      if (v->kind != Value::String || !IsValidFileName(v->str)) {
        error_ = key + " 必须是 skins 目录下的文件名";
        ok = false;
        return {};
      }
      value = v->str;
    }
    Emit(key, suzu::input::json::quote(value));
    return value;
  }

  // 左、中、右三档：0、0.5、1
  bool Anchor(const std::string& key, double def) {
    double value = def;
    if (const auto* v = FindField(kv_, key)) {
      if (v->kind != Value::Number || v->num < 0 || v->num > 1) {
        error_ = key + " 必须在 0 到 1 之间";
        return false;
      }
      value = v->num < 0.25 ? 0 : (v->num > 0.75 ? 1 : 0.5);
    }
    Emit(key, FormatNumber(value));
    return true;
  }

  bool Has(const std::string& key) const { return FindField(kv_, key) != nullptr; }

  const Value* Find(const std::string& key) const { return FindField(kv_, key); }

  void Emit(const std::string& key, const std::string& raw) {
    out_ << (first_ ? "{" : ",") << suzu::input::json::quote(key) << ":" << raw;
    first_ = false;
  }

 private:
  const JsonKV& kv_;
  std::ostringstream& out_;
  std::string& error_;
  bool first_ = true;
};

// 基础样式一组。prefix 为空时是当前样式，为 "other_" 时是另一种开关状态的样式。
bool WriteBasic(Writer& w, const std::string& prefix) {
  for (const EnumSpec& e : kBasicEnums) {
    if (!w.Enum(e, prefix)) return false;
  }
  if (!w.FontFamily(prefix + "font_family")) return false;
  if (!w.SceneTheme(prefix)) return false;
  for (const NumberSpec& n : kBasicNumbers) {
    if (!w.Number(n, prefix)) return false;
  }
  for (const BoolSpec& b : kBasicBools) {
    if (!w.Bool(b, prefix)) return false;
  }
  for (const ColorSpec& c : kBasicColors) {
    if (!w.Color(c, prefix)) return false;
  }
  return w.OptionalColor(prefix + "color_ai_badge") &&
         w.OptionalColor(prefix + "color_pager") &&
         w.OptionalColor(prefix + "panel_gradient_end") &&
         w.OptionalColor(prefix + "highlight_gradient_end");
}

// 分块边框的一块：有图片时才写缩放、偏移等参数。像素画缩放取 1～8 的整数，其余 0.25～2。
// 一项分块参数都没写时沿用整体的 frame_scale / frame_edge / frame_pixelated，与候选窗和 Mac clamped() 一致（W8）。
bool WritePiece(Writer& w, const std::string& piece, double global_scale, const char* global_edge,
                bool global_pixelated) {
  bool ok = true;
  const std::string image = w.File("frame_piece_" + piece, ok);
  if (!ok) return false;
  w.File("frame_piece_" + piece + "_source", ok);
  if (!ok || image.empty()) return ok;

  const std::string p = "frame_part_" + piece + "_";
  const bool explicit_part = w.Has(p + "scale") || w.Has(p + "x") || w.Has(p + "y") ||
                             w.Has(p + "edge") || w.Has(p + "pixelated") ||
                             w.Has(p + "remove_background") || w.Has(p + "restore_pixels");
  bool pixelated = explicit_part ? false : global_pixelated;
  if (const auto* v = w.Find(p + "pixelated"); v && v->kind == Value::Bool) pixelated = v->b;
  double scale = explicit_part ? 0.5 : global_scale;
  if (const auto* v = w.Find(p + "scale")) {
    if (v->kind != Value::Number || v->num < 0.25 || v->num > 8) {
      return w.Number(NumberSpec{"scale", 0.25, 8, 0.5}, p);  // 借用统一的报错
    }
    scale = v->num;
  }
  scale = pixelated ? std::clamp(std::round(scale), 1.0, 8.0) : std::clamp(scale, 0.25, 2.0);
  w.Emit(p + "scale", FormatNumber(scale));
  if (!w.Number(NumberSpec{"x", -64, 64, 0}, p)) return false;
  if (!w.Number(NumberSpec{"y", -64, 64, 0}, p)) return false;
  if (!w.Enum(EnumSpec{"edge", explicit_part ? "stretch" : global_edge, "|tile|stretch|"}, p)) {
    return false;
  }
  if (!w.Bool(BoolSpec{"pixelated", explicit_part ? false : global_pixelated}, p)) return false;
  if (!w.Bool(BoolSpec{"remove_background", false}, p)) return false;
  return w.Bool(BoolSpec{"restore_pixels", false}, p);
}

// 校验并补全缺省项，输出规范化的 JSON。缺的键取默认值，不认识的键忽略。
bool Normalize(const JsonKV& kv, std::string& out_json, std::string& out_error) {
  std::ostringstream norm;
  Writer w(kv, norm, out_error);

  for (const EnumSpec& e : kBehaviorEnums) {
    if (!w.Enum(e)) return false;
  }
  for (const NumberSpec& n : kBehaviorNumbers) {
    if (!w.Number(n)) return false;
  }
  for (const BoolSpec& b : kBehaviorBools) {
    if (!w.Bool(b)) return false;
  }
  if (!WriteBasic(w, "")) return false;

  // 另一套基础样式，只在存过时写出
  bool other_saved = false;
  if (const auto* v = w.Find("other_style_saved")) {
    if (v->kind != Value::Bool) {
      out_error = "other_style_saved 必须为布尔值";
      return false;
    }
    other_saved = v->b;
  }
  w.Emit("other_style_saved", other_saved ? "true" : "false");
  if (other_saved && !WriteBasic(w, "other_")) return false;

  for (const EnumSpec& e : kDecorEnums) {
    if (!w.Enum(e)) return false;
  }
  for (const NumberSpec& n : kDecorNumbers) {
    if (!w.Number(n)) return false;
  }
  for (const BoolSpec& b : kDecorBools) {
    if (!w.Bool(b)) return false;
  }
  for (const ColorSpec& c : kDecorColors) {
    if (!w.Color(c)) return false;
  }
  if (!w.Anchor("background_align", 0) || !w.Anchor("widget_anchor", 0)) return false;

  // 记录整体边框参数，供分块缺省值沿用与 decorations_enabled 推断（W8）
  const auto* fm_val = w.Find("frame_mode");
  const bool frame_pieces_mode = (fm_val && fm_val->kind == Value::String && fm_val->str == "pieces");
  double global_scale = 2.0;
  if (const auto* fs_val = w.Find("frame_scale"); fs_val && fs_val->kind == Value::Number) {
    global_scale = fs_val->num;
  }
  const char* global_edge = "tile";
  if (const auto* fe_val = w.Find("frame_edge"); fe_val && fe_val->kind == Value::String && fe_val->str == "stretch") {
    global_edge = "stretch";
  }
  bool global_pixelated = false;
  if (const auto* fp_val = w.Find("frame_pixelated"); fp_val && fp_val->kind == Value::Bool) {
    global_pixelated = fp_val->b;
  }

  bool has_image = false;
  for (const char* key : kFiles) {
    bool ok = true;
    const std::string name = w.File(key, ok);
    if (!ok) return false;
    const std::string k = key;
    if (!name.empty() && k.find("_source") == std::string::npos) {
      if (k == "frame_image") {
        if (!frame_pieces_mode) has_image = true;
      } else {
        has_image = true;
      }
    }
  }
  for (const char* piece : kPieces) {
    if (!WritePiece(w, piece, global_scale, global_edge, global_pixelated)) return false;
    if (frame_pieces_mode) {
      if (const auto* v = w.Find(std::string("frame_piece_") + piece);
          v && v->kind == Value::String && !v->str.empty()) {
        has_image = true;
      }
    }
  }
  // 总开关：旧文件没有这个键时，按原来有没有装饰推断
  bool decorations = has_image;
  if (const auto* v = w.Find("decorations_enabled")) {
    if (v->kind != Value::Bool) {
      out_error = "decorations_enabled 必须为布尔值";
      return false;
    }
    decorations = v->b;
  }
  w.Emit("decorations_enabled", decorations ? "true" : "false");
  norm << "}\n";
  out_json = norm.str();
  return true;
}

int PageSizeOf(const std::string& normalized) {
  JsonKV kv;
  std::string err;
  if (suzu::input::json::parse_flat_object(normalized, &kv, &err)) {
    if (const auto* v = FindField(kv, "page_size"); v && v->kind == Value::Number) {
      return static_cast<int>(v->num);
    }
  }
  return 5;
}

}  // namespace

std::string DefaultAppearanceJson() {
  std::string out, err;
  Normalize(JsonKV{}, out, err);
  return out;
}

std::string ReadAppearanceJson(const std::string& user_dir_utf8) {
  std::filesystem::path p =
      std::filesystem::u8path(user_dir_utf8) / "suzu_appearance.json";
  std::ifstream in(p, std::ios::binary);
  if (in) {
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string content = ss.str();
    if (!content.empty()) return content;
  }
  return DefaultAppearanceJson();
}

uint32_t WriteAppearanceJson(const std::string& user_dir_utf8,
                             const std::string& payload_json,
                             std::string& out_result_json) {
  JsonKV kv;
  std::string perr;
  if (!suzu::input::json::parse_flat_object(payload_json, &kv, &perr)) {
    out_result_json = "{\"error\":\"外观 JSON 格式无效\"}";
    return SUZU_E_VALIDATION;
  }
  std::string normalized, verr;
  if (!Normalize(kv, normalized, verr)) {
    out_result_json = "{\"error\":" + suzu::input::json::quote(verr) + "}";
    return SUZU_E_VALIDATION;
  }
  const int page_size = PageSizeOf(normalized);

  std::ostringstream norm;
  norm << normalized;

  std::filesystem::path p =
      std::filesystem::u8path(user_dir_utf8) / "suzu_appearance.json";
  std::error_code ec;
  std::filesystem::create_directories(p.parent_path(), ec);
  std::filesystem::path tmp = p;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) {
      out_result_json = "{\"error\":\"写入外观配置文件失败\"}";
      return SUZU_E_IO;
    }
    out << norm.str();
  }
  std::filesystem::rename(tmp, p, ec);
  if (ec) {
    std::filesystem::remove(p, ec);
    ec.clear();
    std::filesystem::rename(tmp, p, ec);
  }
  if (ec) {
    out_result_json = "{\"error\":\"原子替换外观配置文件失败\"}";
    return SUZU_E_IO;
  }

  // Also write suzu_appearance.yaml so Rime applies menu/page_size on deploy.
  std::filesystem::path yaml_p =
      std::filesystem::u8path(user_dir_utf8) / "suzu_appearance.yaml";
  std::filesystem::path yaml_tmp = yaml_p;
  yaml_tmp += ".tmp";
  {
    std::ofstream y_out(yaml_tmp, std::ios::binary | std::ios::trunc);
    if (y_out) {
      y_out << "patch:\n  menu/page_size: " << page_size << "\n";
    }
  }
  std::error_code y_ec;
  std::filesystem::rename(yaml_tmp, yaml_p, y_ec);
  if (y_ec) {
    std::filesystem::remove(yaml_p, y_ec);
    y_ec.clear();
    std::filesystem::rename(yaml_tmp, yaml_p, y_ec);
  }

  out_result_json = "{\"saved\":true}";
  return SUZU_OK;
}

void MigrateLegacyShowPreedit(const std::string& user_dir_utf8) {
  if (user_dir_utf8.empty()) return;
  const std::filesystem::path dir = std::filesystem::u8path(user_dir_utf8);
  std::error_code ec;
  // 新用户由 MarkNewUserForDefaultTheme 标记，保持默认 show_preedit = false
  if (std::filesystem::exists(dir / ".default-theme-pending", ec)) return;
  const std::filesystem::path p = dir / "suzu_appearance.json";
  const bool has_appearance = std::filesystem::exists(p, ec);
  const bool has_install = std::filesystem::exists(dir / "installation.yaml", ec);
  if (!has_appearance && !has_install) return;

  if (!has_appearance) {
    std::string ignored;
    (void)WriteAppearanceJson(user_dir_utf8, R"({"show_preedit":true})", ignored);
    return;
  }

  std::ifstream in(p, std::ios::binary);
  if (!in) return;
  std::ostringstream ss;
  ss << in.rdbuf();
  in.close();
  const std::string content = ss.str();
  JsonKV kv;
  std::string perr;
  if (!suzu::input::json::parse_flat_object(content, &kv, &perr)) return;
  for (const auto& item : kv) {
    if (item.first == "show_preedit") return;
  }
  const size_t close = content.rfind('}');
  if (close == std::string::npos) return;
  const std::string prefix = kv.empty() ? R"("show_preedit":true)" : R"(,"show_preedit":true)";
  std::string updated = content;
  updated.insert(close, prefix);
  std::string ignored;
  (void)WriteAppearanceJson(user_dir_utf8, updated, ignored);
}

}  // namespace suzu::win::server
