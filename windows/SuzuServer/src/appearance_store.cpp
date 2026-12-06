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

const suzu::input::json::Value* FindField(const JsonKV& kv,
                                          const std::string& key) {
  for (const auto& item : kv) {
    if (item.first == key) return &item.second;
  }
  return nullptr;
}

}  // namespace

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
  return "{\"layout\":\"horizontal\",\"font_size\":16,\"page_size\":5,\"theme\":\"system\",\"show_comment\":true}";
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

  std::string layout = "horizontal";
  int font_size = 16;
  int page_size = 5;
  std::string theme = "system";
  bool show_comment = true;

  if (const auto* v = FindField(kv, "layout")) {
    if (v->kind != suzu::input::json::Value::String ||
        (v->str != "horizontal" && v->str != "vertical")) {
      out_result_json = "{\"error\":\"layout 只能为 horizontal 或 vertical\"}";
      return SUZU_E_VALIDATION;
    }
    layout = v->str;
  }
  if (const auto* v = FindField(kv, "font_size")) {
    if (v->kind != suzu::input::json::Value::Number || v->num < 12 ||
        v->num > 24) {
      out_result_json = "{\"error\":\"font_size 必须在 12 到 24 之间\"}";
      return SUZU_E_VALIDATION;
    }
    font_size = static_cast<int>(v->num);
  }
  if (const auto* v = FindField(kv, "page_size")) {
    if (v->kind != suzu::input::json::Value::Number || v->num < 3 ||
        v->num > 9) {
      out_result_json = "{\"error\":\"page_size 必须在 3 到 9 之间\"}";
      return SUZU_E_VALIDATION;
    }
    page_size = static_cast<int>(v->num);
  }
  if (const auto* v = FindField(kv, "theme")) {
    if (v->kind != suzu::input::json::Value::String ||
        (v->str != "system" && v->str != "light" && v->str != "dark")) {
      out_result_json = "{\"error\":\"theme 只能为 system、light 或 dark\"}";
      return SUZU_E_VALIDATION;
    }
    theme = v->str;
  }
  if (const auto* v = FindField(kv, "show_comment")) {
    if (v->kind != suzu::input::json::Value::Bool) {
      out_result_json = "{\"error\":\"show_comment 必须为布尔值\"}";
      return SUZU_E_VALIDATION;
    }
    show_comment = v->b;
  }

  std::ostringstream norm;
  norm << "{\"layout\":" << suzu::input::json::quote(layout)
       << ",\"font_size\":" << font_size
       << ",\"page_size\":" << page_size
       << ",\"theme\":" << suzu::input::json::quote(theme)
       << ",\"show_comment\":" << (show_comment ? "true" : "false")
       << "}\n";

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
