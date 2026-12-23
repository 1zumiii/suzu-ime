#pragma once

#include <cstdint>
#include <string>

#include "suzu_core.h"

namespace suzu::win::server {

// Full default appearance (every key, normalized), used when no file exists.
std::string DefaultAppearanceJson();

// Reads suzu_appearance.json from user_dir (returning defaults if absent).
std::string ReadAppearanceJson(const std::string& user_dir_utf8);

// 按共享外观配置（core/render/include/suzu/appearance）校验并补全，再整份替换 suzu_appearance.json。
// 旧版文件第一次被改写前，原样留一份 suzu_appearance.v1.json。
// Returns SUZU_OK on success, SUZU_E_VALIDATION or SUZU_E_IO on failure.
uint32_t WriteAppearanceJson(const std::string& user_dir_utf8,
                             const std::string& payload_json,
                             std::string& out_result_json);

// 外观文件里的每页候选数，没有文件或没写时为 0。
int AppearancePageSize(const std::string& user_dir_utf8);

// 每页候选数归输入核心管：数值变了才写进 suzu_settings.yaml，并删掉旧版单独放它的 suzu_appearance.yaml。
// 返回有没有改动核心的设置。
bool ApplyPageSize(const std::string& user_dir_utf8,
                   decltype(&suzu_settings_write_json) settings_write,
                   decltype(&suzu_string_free) string_free);

// 老用户升级迁移：新用户目录（带 .default-theme-pending）保持默认关闭 show_preedit；
// 已有 installation.yaml 或 suzu_appearance.json 且未显式设置 show_preedit 的老用户，
// 补写 "show_preedit": true，保留原显示行为。
void MigrateLegacyShowPreedit(const std::string& user_dir_utf8);

}  // namespace suzu::win::server
