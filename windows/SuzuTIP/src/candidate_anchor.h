#pragma once
#include <windows.h>
namespace suzu::win::tip {
RECT ResolveFallbackToastAnchor() noexcept;
UINT DpiForAnchor(const RECT&) noexcept;
}
