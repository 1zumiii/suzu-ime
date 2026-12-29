// 输入工具（日期、农历、计算器、符号等）的开关，三端设置页的“输入工具”一组。没写的都算打开。
#pragma once
#include <string>
#include <string_view>

#include "logic/host.h"

namespace suzu::logic::tools {

inline constexpr char kDate[] = "suzu_tools/date";
inline constexpr char kLunar[] = "suzu_tools/lunar";
inline constexpr char kToLunar[] = "suzu_tools/to_lunar";
inline constexpr char kCalculator[] = "suzu_tools/calculator";
inline constexpr char kAmount[] = "suzu_tools/amount";
inline constexpr char kUnicode[] = "suzu_tools/unicode";
inline constexpr char kUuid[] = "suzu_tools/uuid";
inline constexpr char kSymbols[] = "suzu_tools/symbols";
inline constexpr char kParts[] = "suzu_tools/parts";
inline constexpr char kPartsFilter[] = "suzu_tools/parts_filter";

inline bool on(const ConfigReader & cfg, const char * key) { return cfg.get_bool(key).value_or(true); }

// 方案里的识别规则归哪个工具管；网址、邮箱等不归工具管的返回空
inline const char * of_rule(std::string_view tag) {
    if (tag == "gregorian_to_lunar") return kToLunar;
    if (tag == "calculator") return kCalculator;
    if (tag == "number") return kAmount;
    if (tag == "unicode") return kUnicode;
    if (tag == "punct") return kSymbols;
    if (tag == "radical_lookup") return kParts;
    return nullptr;
}

}  // namespace suzu::logic::tools
