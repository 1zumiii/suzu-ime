// 同步内容的压缩：按位预测加算术编码，只用整数运算，各平台结果逐字节相同，不依赖外部库。
// 对词典快照这类文本比 zlib 小两三成。内容只来自已配对、已认证的设备。
#pragma once
#include <cstddef>
#include <string>

namespace suzu::input::sync {

std::string pack(const std::string & plain);
// 原文超过 limit、数据不完整或校验不符时返回 false
bool unpack(const std::string & packed, size_t limit, std::string * plain);

}  // namespace suzu::input::sync
