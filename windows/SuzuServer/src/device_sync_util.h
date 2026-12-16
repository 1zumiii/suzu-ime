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

// DNS-SD 服务实例名的第一段（设备名）：去掉点号和控制字符，UTF-8 不超过 63 字节且不截断半个字
inline std::string InstanceLabel(std::string_view name) {
  std::string out;
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) continue;
    out += (c == '.') ? '-' : c;
  }
  if (out.size() > 63) {
    size_t cut = 63;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) cut--;
    out.resize(cut);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out.empty() ? std::string("Windows") : out;
}

// 从完整实例名（"名称._suzu-sync._tcp.local"）取出名称；不是本服务类型时返回空
inline std::string InstanceNameOf(std::string_view full) {
  static constexpr std::string_view kSuffix = "._suzu-sync._tcp.local";
  while (!full.empty() && full.back() == '.') full.remove_suffix(1);
  if (full.size() <= kSuffix.size()) return {};
  const std::string_view tail = full.substr(full.size() - kSuffix.size());
  for (size_t i = 0; i < kSuffix.size(); i++) {
    char a = tail[i], b = kSuffix[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
    if (a != b) return {};
  }
  return std::string(full.substr(0, full.size() - kSuffix.size()));
}

}  // namespace suzu::win::server::sync_util
