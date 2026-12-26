// 中英切换键（key_binder/toggle_ascii_mode）的写法，设置页的校验与输入会话共用。
// 可以是单独的 Shift、Control、Alt（不分左右，短按才算），也可以是组合键或 F 键。不能留空，免得切到英文后没有键切回来。
#pragma once
#include <string_view>

namespace suzu::logic {

constexpr char kSwitchKeyPath[] = "key_binder/toggle_ascii_mode";
constexpr char kSwitchKeyDefault[] = "Shift";

// 只读的会话选项：切换键是不是单独的 Control。Windows 的 TIP 只在它为真时才跟踪单按 Ctrl
constexpr char kCtrlSwitchOption[] = "switch_key_ctrl";

// Windows 上单独按 Alt 会激活应用的菜单，按下 Alt 的消息也不一定送到输入法，所以不开放
#ifdef _WIN32
constexpr bool kLoneAlt = false;
#else
constexpr bool kLoneAlt = true;
#endif

inline bool is_modifier_name(std::string_view s) {
    return s == "Shift" || s == "Control" || s == "Alt" || s == "Super";
}
inline bool lone_switch_key(std::string_view s, bool alt = kLoneAlt) {
    return s == "Shift" || s == "Control" || (alt && s == "Alt");
}

}  // namespace suzu::logic
