#pragma once

#include <algorithm>
#include <cstdint>

namespace suzu::win::tip {

// 预编辑里光标的位置。核心的 preedit_caret 按 UTF-16 码元计（suzu_core.h），与 TSF 的位置同一单位；
// 负数或越界时放到末尾或收进范围。
inline long PreeditCaretPos(int32_t preedit_caret, long preedit_units) {
  if (preedit_caret < 0) return preedit_units;
  return std::clamp<long>(preedit_caret, 0, preedit_units);
}

}  // namespace suzu::win::tip
