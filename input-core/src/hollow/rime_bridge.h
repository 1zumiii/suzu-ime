// 新引擎还要向 librime 取的两样东西：部署好的方案配置、旧用户词库。只有 rime_bridge.cpp 包含 Rime 的 C++ 头文件。
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace suzu::input::hollow {

// 部署好的配置展平成 session::FlatConfig 的写法。读不到时为空
std::optional<std::string> flatten_config(const std::string & config_id);

// 旧引擎在 user.yaml 里记住的开关
std::vector<std::pair<std::string, bool>> read_kept_options(const std::vector<std::string> & names);

}  // namespace suzu::input::hollow
