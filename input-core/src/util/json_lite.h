// 最小 JSON：只覆盖 C ABI 用到的两件事。
//   - 写：转义字符串、格式化数字，由调用方拼接。
//   - 读：一层对象 {"键": 标量}，值只能是数字、true/false、null 或字符串，不支持嵌套。
// 输入来自前端或设置页，按不可信数据处理：格式不对时返回 false，不抛异常。
#pragma once

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace suzu::input::json {

std::string quote(const std::string & s);     // 带引号并转义
std::string number(double v);                 // 有限数，最多 15 位有效数字；NaN、无穷写成 null

// 复制成 malloc 分配的字符串，交给调用方用 suzu_string_free 释放。内存不足时返回 nullptr
char * dup(const std::string & s);

struct Value {
    enum Kind { Null, Bool, Number, String, Nested } kind = Null;
    bool b = false;
    double num = 0;
    std::string str;
};

// 解析一层对象。重复的键保留最后一个。失败时 *err 为原因
bool parse_flat_object(const std::string & text, std::vector<std::pair<std::string, Value>> * out, std::string * err);

}  // namespace suzu::input::json
