#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <suzu/win/protocol/messages.h>

namespace suzu::win::tip {

// Non-activating topmost popup window for desktop candidate display.
class CandidateWindow {
 public:
  CandidateWindow() = default;
  ~CandidateWindow();

  CandidateWindow(const CandidateWindow&) = delete;
  CandidateWindow& operator=(const CandidateWindow&) = delete;

  void Update(const protocol::SnapshotResponse& snapshot,
              const RECT& anchor_rect);
  void Reposition(const RECT& anchor_rect);
  void Hide();
  void Destroy();

  static void SetModuleInstance(HINSTANCE instance) noexcept;
  static void UnregisterWindowClass() noexcept;

  static LRESULT CALLBACK WndProc(HWND hwnd,
                                  UINT msg,
                                  WPARAM wparam,
                                  LPARAM lparam);

 private:
  bool EnsureCreated();
  void Paint(HDC hdc);

  HWND hwnd_ = nullptr;
  HFONT font_ = nullptr;
  protocol::SnapshotResponse snapshot_;
};

}  // namespace suzu::win::tip
