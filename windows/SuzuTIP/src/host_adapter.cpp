#include <suzu/win/tip/host_adapter.h>

namespace suzu::win::tip {

HostCapabilities ProbeHostCapabilities(uint32_t /*tsf_activate_flags*/,
                                       bool is_app_container) noexcept {
  HostCapabilities caps;
  if (is_app_container) {
    caps.kind = HostKind::kImmersiveRestricted;
    caps.can_connect_desktop_pipe = false;
    caps.can_show_floating_window = false;
    return caps;
  }
  caps.kind = HostKind::kDesktop;
  caps.can_connect_desktop_pipe = true;
  caps.can_show_floating_window = true;
  return caps;
}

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
