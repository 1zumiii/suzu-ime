#pragma once

#include <string>

namespace suzu::win::tip {

// 握手时报给服务的客户端名（HelloRequest::client_name），服务把它写进日志。
// 默认是 "SuzuTIP"；作为内核加载时由 core_main.cpp 补上版本信息。
inline std::string& ClientName() {
  static std::string name = "SuzuTIP";
  return name;
}

}  // namespace suzu::win::tip
