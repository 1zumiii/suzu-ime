#include "appearance_store.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <vector>

#include "suzu/appearance/appearance.h"
#include "util/json_lite.h"

namespace suzu::win::server {

namespace {

using JsonKV = std::vector<std::pair<std::string, suzu::input::json::Value>>;

std::string ReadFile(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  if (in) ss << in.rdbuf();
  return ss.str();
}

bool WriteFile(const std::filesystem::path& p, const std::string& text) {
  std::filesystem::path tmp = p;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out || !(out << text) || !out.flush()) return false;
  }
  std::error_code ec;
  std::filesystem::rename(tmp, p, ec);
  if (ec) {
    std::filesystem::remove(p, ec);
    ec.clear();
    std::filesystem::rename(tmp, p, ec);
  }
  return !ec;
}

const suzu::input::json::Value* FindField(const JsonKV& kv, const char* key) {
  for (const auto& item : kv) {
    if (item.first == key) return &item.second;
  }
  return nullptr;
}

std::filesystem::path AppearanceFile(const std::string& user_dir_utf8) {
  return std::filesystem::u8path(user_dir_utf8) / "suzu_appearance.json";
}

}  // namespace

std::string DefaultAppearanceJson() {
  std::string out;
  suzu::appearance::Normalize("{}", out);
  return out;
}

std::string ReadAppearanceJson(const std::string& user_dir_utf8) {
  std::string content = ReadFile(AppearanceFile(user_dir_utf8));
  return content.empty() ? DefaultAppearanceJson() : content;
}

uint32_t WriteAppearanceJson(const std::string& user_dir_utf8,
                             const std::string& payload_json,
                             std::string& out_result_json) {
  std::string normalized, error;
  if (!suzu::appearance::Validate(payload_json, normalized, error)) {
    out_result_json = "{\"error\":" + suzu::input::json::quote(error) + "}";
    return SUZU_E_VALIDATION;
  }
  const std::filesystem::path p = AppearanceFile(user_dir_utf8);
  std::error_code ec;
  std::filesystem::create_directories(p.parent_path(), ec);

  // 第一次改写旧版的外观文件前留一份原样的
  const std::string old = ReadFile(p);
  JsonKV kv;
  std::string ignored;
  if (!old.empty() && (!suzu::input::json::parse_flat_object(old, &kv, &ignored) || FindField(kv, "version") == nullptr)) {
    std::filesystem::copy_file(p, p.parent_path() / "suzu_appearance.v1.json",
                               std::filesystem::copy_options::skip_existing, ec);
  }
  if (!WriteFile(p, normalized + "\n")) {
    out_result_json = "{\"error\":\"写入外观配置文件失败\"}";
    return SUZU_E_IO;
  }
  out_result_json = "{\"saved\":true}";
  return SUZU_OK;
}

int AppearancePageSize(const std::string& user_dir_utf8) {
  JsonKV kv;
  std::string ignored;
  if (suzu::input::json::parse_flat_object(ReadFile(AppearanceFile(user_dir_utf8)), &kv, &ignored)) {
    if (const auto* v = FindField(kv, "page_size"); v && v->kind == suzu::input::json::Value::Number) {
      return static_cast<int>(v->num);
    }
  }
  return 0;
}

bool ApplyPageSize(const std::string& user_dir_utf8,
                   decltype(&suzu_settings_write_json) settings_write,
                   decltype(&suzu_string_free) string_free) {
  const int page_size = AppearancePageSize(user_dir_utf8);
  if (page_size == 0 || settings_write == nullptr) return false;
  const std::filesystem::path dir = std::filesystem::u8path(user_dir_utf8);
  const std::string value = std::to_string(page_size);
  bool changed = false;
  if (ReadFile(dir / "suzu_settings.yaml").find("\"menu/page_size\": " + value + "\n") == std::string::npos) {
    char* errors = nullptr;
    const std::string change = "{\"menu/page_size\":" + value + "}";
    const SuzuStatus st = settings_write(user_dir_utf8.c_str(), change.c_str(), &errors);
    if (errors != nullptr && string_free != nullptr) string_free(errors);
    if (st != SUZU_OK) return false;
    changed = true;
  }
  // 旧版把它单独放在这个文件里，每次保存外观都重写，输入核心跟着整个重新加载
  std::error_code ec;
  std::filesystem::remove(dir / "suzu_appearance.yaml", ec);
  return changed;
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
  if (FindField(kv, "show_preedit") != nullptr) return;
  const size_t close = content.rfind('}');
  if (close == std::string::npos) return;
  const std::string prefix = kv.empty() ? R"("show_preedit":true)" : R"(,"show_preedit":true)";
  std::string updated = content;
  updated.insert(close, prefix);
  std::string ignored;
  (void)WriteAppearanceJson(user_dir_utf8, updated, ignored);
}

}  // namespace suzu::win::server
