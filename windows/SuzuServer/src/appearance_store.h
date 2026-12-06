#pragma once

#include <cstdint>
#include <string>

namespace suzu::win::server {

// Reads suzu_appearance.json from user_dir (returning defaults if absent).
std::string ReadAppearanceJson(const std::string& user_dir_utf8);

// Validates and atomically writes suzu_appearance.json.
// Returns SUZU_OK on success, SUZU_E_VALIDATION or SUZU_E_IO on failure.
uint32_t WriteAppearanceJson(const std::string& user_dir_utf8,
                             const std::string& payload_json,
                             std::string& out_result_json);

}  // namespace suzu::win::server
