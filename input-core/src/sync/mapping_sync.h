#pragma once

#include <string>

namespace suzu::input::sync {

bool export_mapping(const std::string & dir, std::string * out, std::string * err);
bool merge_mapping(const std::string & dir, const std::string & data, std::string * err);
// 一次取出并入前的内容、并入 remote（为空时不并入）、取出并入后的内容，见 habits_sync.h 的 exchange_cold_state
bool exchange_mapping(const std::string & dir, const std::string * remote, std::string * before, std::string * after, std::string * err);

}  // namespace suzu::input::sync
