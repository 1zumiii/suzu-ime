#pragma once
#include <guiddef.h>

namespace suzu::win::tip {
// GUID_LBI_INPUTMODE from the Windows SDK (not declared by every msctf.h).
inline constexpr GUID kInputModeItem = {
    0x2c77a81e, 0x41cc, 0x4178, {0xa3, 0xa7, 0x5f, 0x8a, 0x98, 0x75, 0x68, 0xe6}};
}  // namespace suzu::win::tip
