#pragma once

// 设备同步（ime-201）服务进程里与系统 API 无关的小函数，单测直接覆盖。

#include <cstdint>
#include <string>
#include <string_view>

namespace suzu::win::server::sync_util {

// suzu_sync/peers.tsv 里有没有当前已配对的设备：解除配对的设备仍留一行（公钥列为空，保留历史同步状态），不算
inline bool HasPairedPeers(std::string_view tsv) {
  size_t start = 0;
  while (start < tsv.size()) {
    size_t end = tsv.find('\n', start);
    if (end == std::string_view::npos) end = tsv.size();
    std::string_view line = tsv.substr(start, end - start);
    start = end + 1;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty() || line.front() == '#') continue;
    // 第 4 列（下标 3）是公钥
    size_t col = 0, pos = 0;
    while (col < 3) {
      const size_t tab = line.find('\t', pos);
      if (tab == std::string_view::npos) break;
      pos = tab + 1;
      col++;
    }
    if (col < 3) continue;
    const size_t tab = line.find('\t', pos);
    const std::string_view pub = line.substr(pos, tab == std::string_view::npos ? std::string_view::npos : tab - pos);
    if (!pub.empty()) return true;
  }
  return false;
}

}  // namespace suzu::win::server::sync_util
