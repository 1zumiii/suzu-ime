#pragma once
#include <windows.h>
#include <suzu/win/protocol/render.h>
namespace suzu::win::tip {
RECT ResolveFallbackToastAnchor() noexcept;
UINT DpiForAnchor(const RECT&) noexcept;
// 候选框左上角放在哪：左边对齐光标，放在光标下方，放不下就放到上方。
// reach 是装置伸出候选框的范围，与候选框一起避开光标、留在 work 内。
POINT PlacePanel(const RECT& anchor, const RECT& work, int width, int height, const render::Reach& reach) noexcept;
}
