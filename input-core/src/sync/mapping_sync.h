#pragma once

#include <string>

namespace suzu::input::sync {

bool export_mapping(const std::string & dir, std::string * out, std::string * err);
bool merge_mapping(const std::string & dir, const std::string & data, std::string * err);

}  // namespace suzu::input::sync
