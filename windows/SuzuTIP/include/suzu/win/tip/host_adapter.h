#pragma once

#include <cstdint>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace suzu::win::tip {

enum class HostKind : uint8_t {
  kUnknown = 0,
  kDesktop = 1,
  kImmersiveRestricted = 2,
};

struct HostCapabilities {
  HostKind kind = HostKind::kDesktop;
  bool can_connect_desktop_pipe = true;
  bool can_show_floating_window = true;
};

// TSF ActivateEx 时决定宿主能力。只有进程令牌是 AppContainer（UWP 沙盒）时才按受限宿主处理。
// 激活标志里的 TF_TMF_IMMERSIVEMODE 不作依据：Windows Terminal 是普通桌面程序，激活 TSF 时
// 也带这个标志（实测 0x40000040），以前据此把它当沙盒，所有按键都不经过 Suzu。
HostCapabilities ProbeHostCapabilities(uint32_t tsf_activate_flags,
                                       bool is_app_container) noexcept;

// 中/英提示框的定位点能不能用：要有高度（真正的插入点有行高；WezTerm 没在组字时报的是
// 屏幕角落上高度为 0 的点），左上角要落在宿主窗口内。
bool IsUsableToastAnchor(const RECT& anchor, const RECT& window) noexcept;

// 定位点不能用时，把提示框放在宿主窗口中央。
RECT WindowToastAnchor(const RECT& window) noexcept;

}  // namespace suzu::win::tip
