#pragma once

#include <guiddef.h>

namespace suzu::win::tip {

// {8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01}
inline constexpr GUID kClsidSuzuTextService = {
    0x8e4a6d53,
    0x9f72,
    0x4c6b,
    {0x9e, 0x8f, 0x3c, 0x2a, 0x1b, 0x5e, 0x7d, 0x01}};

// {8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D02}
inline constexpr GUID kGuidSuzuProfile = {
    0x8e4a6d53,
    0x9f72,
    0x4c6b,
    {0x9e, 0x8f, 0x3c, 0x2a, 0x1b, 0x5e, 0x7d, 0x02}};

}  // namespace suzu::win::tip
