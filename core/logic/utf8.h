// UTF-8 小工具：与 Lua 5.4 的 utf8 库行为一致（非法序列视为无法解码）。
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace suzu::logic {

// 解码全部码位。遇到非法 UTF-8 返回 false（out 里留着已解出的部分），与 utf8.codes 报错对应
bool utf8_decode(std::string_view s, std::vector<uint32_t> & out);

// 码位数；非法 UTF-8 返回 -1（Lua 的 utf8.len 返回 nil）
int utf8_len(std::string_view s);

// 码位编码成 UTF-8
std::string utf8_char(uint32_t cp);

// 按码位切开，每段是一个字符的 UTF-8 字节；非法时返回空
std::vector<std::string> utf8_chars(std::string_view s);

// 最后 n 个字符（不足 n 个时返回全部；非法 UTF-8 返回空串）
std::string utf8_last(std::string_view s, int n);

// 汉字数（基本区 4E00–9FFF 与扩展 A 3400–4DBF），非法 UTF-8 时只数到出错前
int han_count(std::string_view s);

// 含任一汉字（3400–9FFF、F900–FAFF、20000–2FFFF），input_log 的判定
bool has_han_wide(std::string_view s);

// 含非 ASCII 字节
bool has_non_ascii(std::string_view s);

// 含一个 3 字节、首字节 E4–E9 的字（Lua 模式 [\228-\233][\128-\191][\128-\191]，粗略的“含汉字”）
bool has_cjk3(std::string_view s);

// 全串是 [a-z]+（非空）
bool is_lower_alpha(std::string_view s);

}  // namespace suzu::logic
