#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace suzu::win::tip {

// 中/英提示框的定位点能不能用：要有高度（真正的插入点有行高；WezTerm 没在组字时报的是
// 屏幕角落上高度为 0 的点），左上角要落在宿主窗口内。
bool IsUsableToastAnchor(const RECT& anchor, const RECT& window) noexcept;

// 定位点不能用时，把提示框放在宿主窗口中央。
RECT WindowToastAnchor(const RECT& window) noexcept;

}  // namespace suzu::win::tip
