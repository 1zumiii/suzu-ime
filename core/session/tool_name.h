#pragma once
#include <optional>
#include <string>

namespace suzu::session {

// 引擎组件名里的工具部分：suzu_native_translator@x、suzu_native_slot@translator:x → x
inline std::optional<std::string> tool_name(const std::string & entry, const std::string & kind) {
    for (const std::string & prefix : {"suzu_native_" + kind + "@", "suzu_native_slot@" + kind + ":"})
        if (entry.compare(0, prefix.size(), prefix) == 0) return entry.substr(prefix.size());
    return std::nullopt;
}

}  // namespace suzu::session
