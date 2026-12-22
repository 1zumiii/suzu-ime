#pragma once

#include <cstdint>
#include <type_traits>
#include <utility>

#include <suzu/win/protocol/messages.h>

namespace suzu::win::server {

// SuzuSnapshot 末尾的 page_token 与 commit_id（ime-136 新增）。suzu_core.h 还没有这两个字段时
// 照常编译，值恒为 0；头文件加上后自动生效。接入层合入后可改成直接赋值。
template <class Snapshot, class = void>
struct HasPageFields : std::false_type {};
template <class Snapshot>
struct HasPageFields<Snapshot, std::void_t<decltype(std::declval<Snapshot>().page_token),
                                           decltype(std::declval<Snapshot>().commit_id)>>
    : std::true_type {};

template <class Snapshot>
void CopyPageFields(const Snapshot& src, protocol::SnapshotResponse& out) {
  if constexpr (HasPageFields<Snapshot>::value) {
    if (src.struct_size >= sizeof(Snapshot)) {  // 核心比本头文件旧时没有这两项
      out.page_token = src.page_token;
      out.commit_id = src.commit_id;
    }
  } else {
    (void)src;
    (void)out;
  }
}

}  // namespace suzu::win::server
