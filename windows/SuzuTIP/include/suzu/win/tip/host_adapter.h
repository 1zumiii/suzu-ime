#pragma once

#include <cstdint>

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

// Extension point invoked on TSF ActivateEx to decide candidate presentation,
// context source, and transport availability. Stage 1 defaults to Desktop.
HostCapabilities ProbeHostCapabilities(uint32_t tsf_activate_flags) noexcept;

}  // namespace suzu::win::tip
