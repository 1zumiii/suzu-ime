#include <suzu/win/tip/host_adapter.h>

namespace suzu::win::tip {

bool IsUsableToastAnchor(const RECT& anchor, const RECT& window) noexcept {
  if (anchor.bottom <= anchor.top || anchor.right < anchor.left) {
    return false;
  }
  if (window.right <= window.left || window.bottom <= window.top) {
    return false;
  }
  return anchor.left >= window.left && anchor.left < window.right &&
         anchor.top >= window.top && anchor.top < window.bottom;
}

RECT WindowToastAnchor(const RECT& window) noexcept {
  const LONG cx = window.left + (window.right - window.left) / 2;
  const LONG cy = window.top + (window.bottom - window.top) / 2;
  return RECT{cx, cy, cx, cy};
}

}  // namespace suzu::win::tip
