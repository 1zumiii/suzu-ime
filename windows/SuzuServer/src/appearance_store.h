#pragma once

#include <cstdint>
#include <string>

namespace suzu::win::server {

// Full default appearance (every key, normalized), used when no file exists.
std::string DefaultAppearanceJson();

// Reads suzu_appearance.json from user_dir (returning defaults if absent).
std::string ReadAppearanceJson(const std::string& user_dir_utf8);

// Validates and atomically writes suzu_appearance.json.
// Returns SUZU_OK on success, SUZU_E_VALIDATION or SUZU_E_IO on failure.
uint32_t WriteAppearanceJson(const std::string& user_dir_utf8,
                             const std::string& payload_json,
                             std::string& out_result_json);

// 老用户升级迁移：新用户目录（带 .default-theme-pending）保持默认关闭 show_preedit；
// 已有 installation.yaml 或 suzu_appearance.json 且未显式设置 show_preedit 的老用户，
// 补写 "show_preedit": true，保留原显示行为。
void MigrateLegacyShowPreedit(const std::string& user_dir_utf8);

}  // namespace suzu::win::server
