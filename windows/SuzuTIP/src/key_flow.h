#pragma once

#include <cstdint>

#include "key_translator.h"

namespace suzu::win::tip {

// Pure keystroke policy for the TSF key event sink. It never talks to the
// server: the OnTest* questions only read local state, so TSF may call them
// any number of times (or never follow them with OnKeyDown) without changing
// what Rime sees. Only the On*Real* calls, made from OnKeyDown/OnKeyUp, change
// state that leads to server traffic.
class KeyFlow {
 public:
  // True for Shift/Ctrl/Alt/Win/CapsLock and similar keys that are never
  // eaten on key down.
  static bool IsModifierKey(uint32_t vk) noexcept;

  // True when the key is plain text input (letters, digits, punctuation).
  static bool IsPrintableKeysym(int32_t keycode) noexcept;

  // OnTestKeyDown: should the TIP claim this key? No side effects on Rime.
  // Records a pending Shift press (local, idempotent) so a later Shift
  // release can toggle Rime's ascii mode.
  bool TestKeyDown(const KeyStateInput& ks, const TranslatedKey& tk) noexcept;

  // OnTestKeyUp: claim the key up only for a lone Shift tap.
  bool TestKeyUp(const KeyStateInput& ks) const noexcept;

  // OnKeyUp for a claimed Shift release: consumes the pending tap.
  // Returns true when the caller must send Shift press + release to Rime.
  bool TakeShiftTap(const KeyStateInput& ks) noexcept;

  // Updates the mirror of Rime state from a server snapshot.
  void OnSnapshot(bool composing, bool ascii_mode) noexcept;

  // The host ended our composition (ITfCompositionSink). Rime still holds
  // the old input; the next real key must first clear it on the server.
  void OnCompositionTerminated() noexcept;

  // Returns true once after OnCompositionTerminated.
  bool TakeClearPending() noexcept;

  // Focus moved or the server connection was reset: forget mirrored state.
  void Reset() noexcept;

  bool composing() const noexcept { return composing_; }
  bool ascii_mode() const noexcept { return ascii_mode_; }

 private:
  bool composing_ = false;
  bool ascii_mode_ = false;
  bool clear_pending_ = false;
  uint32_t shift_pending_vk_ = 0;
};

}  // namespace suzu::win::tip
