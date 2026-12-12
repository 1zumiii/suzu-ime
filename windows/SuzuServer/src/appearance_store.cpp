#include "appearance_store.h"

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

// 数值项：键名、范围、默认值。与设置程序和候选框的取值范围一致。
struct NumberSpec {
  const char* key;
  int min;
  int max;
  int def;
};
constexpr NumberSpec kNumbers[] = {
    {"font_size", 12, 24, 16},
    {"page_size", 3, 9, 5},
    {"label_font_size", 9, 24, 16},
    {"corner_radius", 0, 16, 6},
    {"item_height", 18, 44, 24},
    {"item_padding_x", 0, 28, 8},
    {"item_spacing", 0, 16, 6},
    {"panel_padding_x", 0, 16, 8},
    {"panel_padding_y", 0, 14, 7},
};

struct BoolSpec {
  const char* key;
  bool def;
};
constexpr BoolSpec kBools[] = {
    {"show_comment", true},
    {"bold_highlight", false},
    {"show_pagination", true},
};

// 自定义配色（theme 为 custom 时候选框使用）。默认值为内置浅色配色，便于从“浅色”改起。
struct ColorSpec {
  const char* key;
  const char* def;
};
constexpr ColorSpec kColors[] = {
    {"color_panel_bg", "#FCFCFD"},
    {"color_highlight_bg", "#E0EEFF"},
    {"color_text", "#1F2937"},
    {"color_highlight_text", "#0F4C9C"},
    {"color_label", "#1F2937"},
    {"color_comment", "#6B7280"},
};

constexpr size_t kMaxFontFamilyBytes = 128;

bool IsHexColor(const std::string& s) {
  if (s.size() != 7 || s[0] != '#') return false;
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

// 校验并补全缺省项，输出规范化的 JSON。缺的键取默认值，不认识的键忽略。
bool Normalize(const JsonKV& kv, std::string& out_json, std::string& out_error) {
  std::string layout = "horizontal";
  std::string theme = "system";
  std::string font_family;

  if (const auto* v = FindField(kv, "layout")) {
    if (v->kind != Value::String ||
        (v->str != "horizontal" && v->str != "vertical")) {
      out_error = "layout 只能为 horizontal 或 vertical";
      return false;
    }
    layout = v->str;
  }
  if (const auto* v = FindField(kv, "theme")) {
    if (v->kind != Value::String ||
        (v->str != "system" && v->str != "light" && v->str != "dark" &&
         v->str != "custom")) {
      out_error = "theme 只能为 system、light、dark 或 custom";
      return false;
    }
    theme = v->str;
  }
  if (const auto* v = FindField(kv, "font_family")) {
    if (v->kind != Value::String || !IsValidFontFamily(v->str)) {
      out_error = "font_family 必须是不含控制字符、引号和反斜杠，不超过 128 字节的字体名";
      return false;
    }
    font_family = v->str;
  }

  std::ostringstream norm;
  norm << "{\"layout\":" << suzu::input::json::quote(layout)
       << ",\"theme\":" << suzu::input::json::quote(theme)
       << ",\"font_family\":" << suzu::input::json::quote(font_family);
  for (const NumberSpec& n : kNumbers) {
    int value = n.def;
    if (const auto* v = FindField(kv, n.key)) {
      if (v->kind != Value::Number || v->num < n.min || v->num > n.max) {
        out_error = std::string(n.key) + " 必须在 " + std::to_string(n.min) +
                    " 到 " + std::to_string(n.max) + " 之间";
        return false;
      }
      value = static_cast<int>(v->num);
    }
    norm << ",\"" << n.key << "\":" << value;
  }
  for (const BoolSpec& b : kBools) {
    bool value = b.def;
    if (const auto* v = FindField(kv, b.key)) {
      if (v->kind != Value::Bool) {
        out_error = std::string(b.key) + " 必须为布尔值";
        return false;
      }
      value = v->b;
    }
    norm << ",\"" << b.key << "\":" << (value ? "true" : "false");
  }
  for (const ColorSpec& c : kColors) {
    std::string value = c.def;
    if (const auto* v = FindField(kv, c.key)) {
      if (v->kind != Value::String || !IsHexColor(v->str)) {
        out_error = std::string(c.key) + " 必须是 #RRGGBB 格式的颜色";
        return false;
      }
      value = Upper(v->str);
    }
    norm << ",\"" << c.key << "\":" << suzu::input::json::quote(value);
  }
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

}  // namespace suzu::win::server
