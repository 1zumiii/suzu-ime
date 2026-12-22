#include "appearance_config.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

struct JsonValue {
  enum Kind { kString, kNumber, kBool, kOther };
  Kind kind = kOther;
  std::string str;
  double num = 0;
  bool b = false;
};
using JsonMap = std::unordered_map<std::string, JsonValue>;

// 只认一层对象（服务端 parse_flat_object 写出的格式）。按完整键名查，
// "x" 不会匹配到 "other_x" 或 "x_source"；嵌套的值整体跳过。
class FlatJsonScanner {
 public:
  explicit FlatJsonScanner(const std::string& s) : s_(s) {}

  bool ParseObject(JsonMap& out) {
    if (s_.compare(0, 3, "\xEF\xBB\xBF") == 0) i_ = 3;   // UTF-8 BOM
    SkipWs();
    if (!Eat('{')) return false;
    SkipWs();
    if (Eat('}')) return true;
    for (;;) {
      std::string key;
      SkipWs();
      if (!ParseString(key)) return false;
      SkipWs();
      if (!Eat(':')) return false;
      SkipWs();
      JsonValue v;
      if (!ParseValue(v, 0)) return false;
      out[key] = std::move(v);
      SkipWs();
      if (Eat(',')) continue;
      return Eat('}');
    }
  }

 private:
  void SkipWs() {
    while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\r' || s_[i_] == '\n')) ++i_;
  }
  bool Eat(char c) {
    if (i_ < s_.size() && s_[i_] == c) {
      ++i_;
      return true;
    }
    return false;
  }
  static void AppendUtf8(uint32_t cp, std::string& out) {
    if (cp < 0x80) {
      out += static_cast<char>(cp);
    } else if (cp < 0x800) {
      out += static_cast<char>(0xC0 | (cp >> 6));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += static_cast<char>(0xE0 | (cp >> 12));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (cp >> 18));
      out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    }
  }
  bool Hex4(uint32_t& out) {
    if (i_ + 4 > s_.size()) return false;
    out = 0;
    for (int k = 0; k < 4; ++k) {
      const char c = s_[i_++];
      out <<= 4;
      if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(c - 'A' + 10);
      else return false;
    }
    return true;
  }
  bool ParseString(std::string& out) {
    if (!Eat('"')) return false;
    while (i_ < s_.size()) {
      const char c = s_[i_++];
      if (c == '"') return true;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (i_ >= s_.size()) return false;
      const char e = s_[i_++];
      switch (e) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          uint32_t cp = 0;
          if (!Hex4(cp)) return false;
          if (cp >= 0xD800 && cp <= 0xDBFF && i_ + 1 < s_.size() && s_[i_] == '\\' &&
              s_[i_ + 1] == 'u') {
            i_ += 2;
            uint32_t lo = 0;
            if (!Hex4(lo)) return false;
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else {
              AppendUtf8(0xFFFD, out);
              cp = lo;
            }
          } else if (cp >= 0xD800 && cp <= 0xDFFF) {
            cp = 0xFFFD;
          }
          AppendUtf8(cp, out);
          break;
        }
        default:
          return false;
      }
    }
    return false;
  }
  bool ParseValue(JsonValue& v, int depth) {
    if (i_ >= s_.size() || depth > 32) return false;
    const char c = s_[i_];
    if (c == '"') {
      v.kind = JsonValue::kString;
      return ParseString(v.str);
    }
    if (s_.compare(i_, 4, "true") == 0) {
      i_ += 4;
      v.kind = JsonValue::kBool;
      v.b = true;
      return true;
    }
    if (s_.compare(i_, 5, "false") == 0) {
      i_ += 5;
      v.kind = JsonValue::kBool;
      v.b = false;
      return true;
    }
    if (s_.compare(i_, 4, "null") == 0) {
      i_ += 4;
      return true;
    }
    if (c == '{' || c == '[') {
      // 嵌套的对象或数组：不读内容，跳到配对的括号后面
      const char close = c == '{' ? '}' : ']';
      ++i_;
      SkipWs();
      if (Eat(close)) return true;
      for (;;) {
        SkipWs();
        JsonValue ignored;
        if (c == '{') {
          std::string key;
          if (!ParseString(key)) return false;
          SkipWs();
          if (!Eat(':')) return false;
          SkipWs();
        }
        if (!ParseValue(ignored, depth + 1)) return false;
        SkipWs();
        if (Eat(',')) continue;
        return Eat(close);
      }
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      const char* start = s_.c_str() + i_;
      char* end = nullptr;
      const double d = std::strtod(start, &end);
      if (end == start) return false;
      i_ += static_cast<size_t>(end - start);
      v.kind = JsonValue::kNumber;
      v.num = d;
      return true;
    }
    return false;
  }

  const std::string& s_;
  size_t i_ = 0;
};

class Reader {
 public:
  explicit Reader(const JsonMap& m) : m_(m) {}

  const JsonValue* Find(const std::string& key, JsonValue::Kind kind) const {
    const auto it = m_.find(key);
    return it != m_.end() && it->second.kind == kind ? &it->second : nullptr;
  }
  bool Has(const std::string& key) const { return m_.find(key) != m_.end(); }
  bool Str(const std::string& key, std::string& dst) const {
    const JsonValue* v = Find(key, JsonValue::kString);
    if (v != nullptr) dst = v->str;
    return v != nullptr;
  }
  bool Num(const std::string& key, float lo, float hi, float& dst) const {
    const JsonValue* v = Find(key, JsonValue::kNumber);
    if (v == nullptr || !std::isfinite(v->num)) return false;
    dst = std::clamp(static_cast<float>(v->num), lo, hi);
    return true;
  }
  void Int(const std::string& key, int lo, int hi, int& dst) const {
    const JsonValue* v = Find(key, JsonValue::kNumber);
    if (v == nullptr || !std::isfinite(v->num)) return;
    dst = static_cast<int>(std::clamp(std::round(v->num), static_cast<double>(lo),
                                      static_cast<double>(hi)));
  }
  bool Bool(const std::string& key, bool& dst) const {
    const JsonValue* v = Find(key, JsonValue::kBool);
    if (v != nullptr) dst = v->b;
    return v != nullptr;
  }
  void Color(const std::string& key, uint32_t& dst) const {
    const JsonValue* v = Find(key, JsonValue::kString);
    uint32_t c = 0;
    if (v != nullptr && ParseHexColor(v->str, c)) dst = c;
  }
  // 0、0.5、1 三档，与 Mac clamped() 相同
  void Snap3(const std::string& key, float& dst) const {
    float v = 0;
    if (Num(key, -1e6f, 1e6f, v)) dst = v < 0.25f ? 0.0f : (v > 0.75f ? 1.0f : 0.5f);
  }
  void Edge(const std::string& key, FrameEdge& dst) const {
    std::string s;
    if (!Str(key, s)) return;
    if (s == "tile") dst = FrameEdge::kTile;
    else if (s == "stretch") dst = FrameEdge::kStretch;
  }
  void Shadow(const std::string& prefix, ShadowStyle& dst) const {
    Color(prefix + "_color", dst.color);
    Num(prefix + "_spread", 0.0f, 20.0f, dst.spread);
    Num(prefix + "_radius", 0.0f, 30.0f, dst.radius);
    Num(prefix + "_offset_x", -20.0f, 20.0f, dst.offset_x);
    Num(prefix + "_offset_y", -20.0f, 20.0f, dst.offset_y);
  }

 private:
  const JsonMap& m_;
};

void ReadFrame(const Reader& r, AppearanceConfig& cfg) {
  std::string mode;
  if (r.Str("frame_mode", mode)) cfg.frame_pieces_mode = mode == "pieces";
  r.Str("frame_image", cfg.frame_image);
  r.Int("frame_slice_top", 0, 16384, cfg.frame_slice_top);
  r.Int("frame_slice_right", 0, 16384, cfg.frame_slice_right);
  r.Int("frame_slice_bottom", 0, 16384, cfg.frame_slice_bottom);
  r.Int("frame_slice_left", 0, 16384, cfg.frame_slice_left);
  FramePart global;
  global.scale = 2.0f;
  global.edge = FrameEdge::kTile;
  r.Num("frame_scale", 0.25f, 8.0f, global.scale);
  r.Edge("frame_edge", global.edge);
  r.Bool("frame_pixelated", global.pixelated);
  for (int i = 0; i < kFramePieceCount; ++i) {
    const std::string key = FramePieceKey(static_cast<FramePiece>(i));
    cfg.frame_pieces[i].clear();
    r.Str("frame_piece_" + key, cfg.frame_pieces[i]);
    if (!cfg.frame_pieces_mode) {
      cfg.frame_parts[i] = global;
      continue;
    }
    if (cfg.frame_pieces[i].empty()) {
      cfg.frame_parts[i] = FramePart{};
      continue;
    }
    // 写了分块参数就按分块的默认值补缺项；一项都没写（旧配置）时沿用整体设置，与 Mac clamped() 相同
    const std::string p = "frame_part_" + key + "_";
    const bool explicit_part = r.Has(p + "scale") || r.Has(p + "x") || r.Has(p + "y") ||
                               r.Has(p + "edge") || r.Has(p + "pixelated");
    FramePart part = explicit_part ? FramePart{} : global;
    r.Num(p + "scale", 0.0f, 8.0f, part.scale);
    r.Num(p + "x", -64.0f, 64.0f, part.x);
    r.Num(p + "y", -64.0f, 64.0f, part.y);
    r.Edge(p + "edge", part.edge);
    r.Bool(p + "pixelated", part.pixelated);
    part.scale = part.pixelated ? std::clamp(std::round(part.scale), 1.0f, 8.0f)
                                : std::clamp(part.scale, 0.25f, 2.0f);
    cfg.frame_parts[i] = part;
  }
}

}  // namespace

const char* FramePieceKey(FramePiece piece) noexcept {
  switch (piece) {
    case FramePiece::kTopLeft: return "top_left";
    case FramePiece::kTop: return "top";
    case FramePiece::kTopRight: return "top_right";
    case FramePiece::kLeft: return "left";
    case FramePiece::kRight: return "right";
    case FramePiece::kBottomLeft: return "bottom_left";
    case FramePiece::kBottom: return "bottom";
    case FramePiece::kBottomRight: return "bottom_right";
  }
  return "";
}

bool IsCornerPiece(FramePiece piece) noexcept {
  return piece == FramePiece::kTopLeft || piece == FramePiece::kTopRight ||
         piece == FramePiece::kBottomLeft || piece == FramePiece::kBottomRight;
}

void AppearanceConfig::BorderInsets(float& top, float& right, float& bottom,
                                    float& left) const noexcept {
  if (border_per_side) {
    top = border_top;
    right = border_right;
    bottom = border_bottom;
    left = border_left;
  } else {
    top = right = bottom = left = border_width;
  }
}

bool AppearanceConfig::HasBorder() const noexcept {
  float t = 0, r = 0, b = 0, l = 0;
  BorderInsets(t, r, b, l);
  return std::max(std::max(t, r), std::max(b, l)) > 0.0f;
}

bool AppearanceConfig::HasFrame() const noexcept {
  if (!frame_pieces_mode) return !frame_image.empty();
  for (const std::string& p : frame_pieces) {
    if (!p.empty()) return true;
  }
  return false;
}

int AppearanceConfig::HighlightWeight() const noexcept {
  if (highlight_font_weight > 0) return highlight_font_weight;
  return bold_highlight ? std::max(600, font_weight) : font_weight;
}

int AppearanceConfig::LabelWeight() const noexcept {
  return label_font_weight > 0 ? label_font_weight : font_weight;
}

bool ParseHexColor(std::string_view s, uint32_t& out) noexcept {
  if ((s.size() != 7 && s.size() != 9) || s[0] != '#') return false;
  uint32_t v = 0;
  for (size_t i = 1; i < s.size(); ++i) {
    const char c = s[i];
    v <<= 4;
    if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
    else return false;
  }
  out = s.size() == 7 ? ((v << 8) | 0xFFu) : v;
  return true;
}

bool ParseAppearanceJson(const std::string& json, AppearanceConfig& cfg) {
  JsonMap map;
  if (!FlatJsonScanner(json).ParseObject(map)) return false;
  const Reader r(map);

  std::string s;
  if (r.Str("layout", s)) cfg.vertical = s == "vertical";
  r.Bool("show_preedit", cfg.show_preedit);
  r.Bool("show_comment", cfg.show_comment);
  r.Bool("show_comment_text", cfg.show_comment_text);
  r.Bool("show_model_badge", cfg.show_model_badge);
  if (r.Str("theme", s)) {
    cfg.theme = s == "light"    ? ThemeMode::kLight
                : s == "dark"   ? ThemeMode::kDark
                : s == "custom" ? ThemeMode::kCustom
                                : ThemeMode::kSystem;
  }
  if (r.Str("font_family", s) && s.size() <= 128) {
    std::wstring w;
    if (transport::Utf8ToWide(s, w)) cfg.font_family = w;
  }
  r.Num("font_size", 12.0f, 24.0f, cfg.font_size);
  r.Num("label_font_size", 9.0f, 24.0f, cfg.label_font_size);
  r.Num("corner_radius", 0.0f, 16.0f, cfg.corner_radius);
  r.Num("item_height", 18.0f, 44.0f, cfg.item_height);
  r.Num("item_padding_x", 0.0f, 28.0f, cfg.item_padding_x);
  r.Num("item_spacing", 0.0f, 16.0f, cfg.item_spacing);
  r.Num("panel_padding_x", 0.0f, 24.0f, cfg.panel_padding_x);
  r.Num("panel_padding_y", 0.0f, 20.0f, cfg.panel_padding_y);
  r.Bool("bold_highlight", cfg.bold_highlight);
  r.Int("font_weight", 100, 900, cfg.font_weight);
  // 高亮、序号 0 为跟随；1～99 当作 100
  r.Int("highlight_font_weight", 0, 900, cfg.highlight_font_weight);
  r.Int("label_font_weight", 0, 900, cfg.label_font_weight);
  if (cfg.highlight_font_weight > 0) cfg.highlight_font_weight = std::max(cfg.highlight_font_weight, 100);
  if (cfg.label_font_weight > 0) cfg.label_font_weight = std::max(cfg.label_font_weight, 100);
  r.Bool("show_pagination", cfg.show_pagination);
  r.Num("pager_font_size", 0.0f, 28.0f, cfg.pager_font_size);
  r.Int("pager_font_weight", 0, 900, cfg.pager_font_weight);
  r.Num("pager_spacing", -1.0f, 24.0f, cfg.pager_spacing);
  if (cfg.pager_font_size > 0.0f) cfg.pager_font_size = std::max(cfg.pager_font_size, 8.0f);
  if (cfg.pager_font_weight > 0) cfg.pager_font_weight = std::max(cfg.pager_font_weight, 100);
  if (cfg.pager_spacing < 0.0f) cfg.pager_spacing = -1.0f;
  if (r.Str("color_pager", s) && !s.empty() && ParseHexColor(s, cfg.pager_color)) {
    cfg.has_pager_color = true;
  }
  r.Bool("show_ai_badge", cfg.show_ai_badge);
  if (r.Str("color_ai_badge", s) && !s.empty() && ParseHexColor(s, cfg.ai_badge_color)) {
    cfg.has_ai_badge_color = true;
  }
  r.Color("color_panel_bg", cfg.panel_bg);
  r.Color("color_highlight_bg", cfg.highlight_bg);
  r.Color("color_text", cfg.text);
  r.Color("color_highlight_text", cfg.highlight_text);
  r.Color("color_label", cfg.label);
  r.Color("color_comment", cfg.comment);

  r.Color("border_color", cfg.border_color);
  r.Num("border_width", 0.0f, 8.0f, cfg.border_width);
  r.Bool("border_per_side", cfg.border_per_side);
  r.Num("border_top", 0.0f, 8.0f, cfg.border_top);
  r.Num("border_right", 0.0f, 8.0f, cfg.border_right);
  r.Num("border_bottom", 0.0f, 8.0f, cfg.border_bottom);
  r.Num("border_left", 0.0f, 8.0f, cfg.border_left);

  if (r.Str("shadow_mode", s)) {
    cfg.shadow_mode = s == "custom" ? ShadowMode::kCustom
                      : s == "none" ? ShadowMode::kNone
                                    : ShadowMode::kSystem;
  }
  r.Shadow("shadow", cfg.shadow);
  r.Bool("highlight_shadow", cfg.highlight_shadow);
  r.Shadow("highlight_shadow", cfg.hl_shadow);
  r.Num("badge_scale", 0.5f, 2.0f, cfg.badge_scale);
  r.Num("badge_offset_x", -8.0f, 8.0f, cfg.badge_offset_x);
  r.Num("badge_offset_y", -8.0f, 8.0f, cfg.badge_offset_y);

  r.Str("background_image", cfg.background_image);
  if (r.Str("background_fit", s)) {
    cfg.background_fit = s == "fill"   ? SkinFit::kFill
                         : s == "fit"  ? SkinFit::kFit
                         : s == "tile" ? SkinFit::kTile
                                       : SkinFit::kHeight;
  }
  r.Color("background_mask_color", cfg.background_mask_color);
  r.Num("background_mask_opacity", 0.0f, 0.95f, cfg.background_mask_opacity);
  r.Bool("background_pixelated", cfg.background_pixelated);
  r.Snap3("background_align", cfg.background_align);
  r.Bool("background_repeat", cfg.background_repeat);
  r.Bool("background_scroll", cfg.background_scroll);
  r.Num("background_scroll_speed", 2.0f, 80.0f, cfg.background_scroll_speed);

  r.Str("widget_image", cfg.widget_image);
  r.Bool("widget_pixelated", cfg.widget_pixelated);
  r.Bool("widget_flipped", cfg.widget_flipped);
  r.Num("widget_size", 16.0f, 160.0f, cfg.widget_size);
  r.Snap3("widget_anchor", cfg.widget_anchor);
  r.Num("widget_x", -600.0f, 600.0f, cfg.widget_x);
  r.Num("widget_y", -160.0f, 160.0f, cfg.widget_y);

  ReadFrame(r, cfg);
  // Render Core 实验管线字段（可选，缺省保持经典模式）
  r.Str("scene_theme", cfg.scene_theme);
  // 旧键：当年的专用效果已改成同名的场景主题
  if (cfg.scene_theme.empty()) r.Str("experimental_shader", cfg.scene_theme);
  r.Bool("scene_custom_colors", cfg.scene_custom_colors);
  r.Num("scene_light", 0.0f, 2.0f, cfg.scene_light);
  r.Num("scene_shadow", 0.0f, 2.0f, cfg.scene_shadow);
  r.Num("scene_speed", 0.0f, 2.0f, cfg.scene_speed);
  r.Str("render_template", cfg.render_template);
  if (r.Has("panel_gradient_end")) {
    uint32_t c = 0;
    const uint32_t sentinel = 0x12345678u;
    c = sentinel;
    r.Color("panel_gradient_end", c);
    if (c != sentinel) {
      cfg.has_panel_gradient = true;
      cfg.panel_gradient_end = c;
    }
  }
  r.Num("panel_gradient_angle", -360.0f, 360.0f, cfg.panel_gradient_angle);
  if (r.Has("highlight_gradient_end")) {
    uint32_t c = 0;
    const uint32_t sentinel = 0x12345678u;
    c = sentinel;
    r.Color("highlight_gradient_end", c);
    if (c != sentinel) {
      cfg.has_highlight_gradient = true;
      cfg.highlight_gradient_end = c;
    }
  }
  r.Num("highlight_gradient_angle", -360.0f, 360.0f, cfg.highlight_gradient_angle);
  r.Bool("glass_sheen", cfg.glass_sheen);
  // 缺开关的旧配置：原来显示着装饰就算开着
  if (!r.Bool("decorations_enabled", cfg.decorations_enabled)) {
    cfg.decorations_enabled =
        !cfg.background_image.empty() || !cfg.widget_image.empty() || cfg.HasFrame();
  }
  return true;
}

CommentParts SplitComment(const std::wstring& comment, const AppearanceConfig& cfg) {
  CommentParts out;
  const size_t n = comment.size();
  for (size_t i = 0; i < n; ++i) {
    const wchar_t ch = comment[i];
    if (ch == 0x25C7 || ch == 0x25C8 || ch == 0x2756) {
      out.marks.push_back(ch);
      if (i + 1 < n && comment[i + 1] == 0xFE0E) out.marks.push_back(comment[++i]);
    } else {
      out.text.push_back(ch);
    }
  }
  const size_t first = out.text.find_first_not_of(L' ');
  out.text = first == std::wstring::npos
                 ? std::wstring{}
                 : out.text.substr(first, out.text.find_last_not_of(L' ') - first + 1);
  if (!cfg.show_comment || !cfg.show_comment_text) out.text.clear();
  if (!cfg.show_comment || !cfg.show_model_badge) out.marks.clear();
  return out;
}

}  // namespace suzu::win::tip
