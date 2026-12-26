#include "input_watch.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <utility>

namespace suzu::win::tip {

namespace {

constexpr UINT kPointerWheel = 0x024E;   // WM_POINTERWHEEL
constexpr UINT kPointerHWheel = 0x024F;  // WM_POINTERHWHEEL
constexpr UINT kPointerDown = 0x0246;    // WM_POINTERDOWN

thread_local HHOOK g_hook = nullptr;
thread_local bool g_used = false;

bool IsOtherInput(const MSG& m) noexcept {
  switch (m.message) {
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case kPointerWheel:
    case kPointerHWheel:
    case kPointerDown:
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
    case WM_NCLBUTTONDOWN:
    case WM_NCRBUTTONDOWN:
      return true;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
      return m.wParam != VK_CONTROL;
    default:
      return false;
  }
}

LRESULT CALLBACK WatchProc(int code, WPARAM wparam, LPARAM lparam) noexcept {
  if (code == HC_ACTION && wparam == PM_REMOVE && lparam != 0 && IsOtherInput(*reinterpret_cast<const MSG*>(lparam))) {
    g_used = true;
  }
  return CallNextHookEx(nullptr, code, wparam, lparam);
}

}  // namespace

void InputWatch::Start() noexcept {
  g_used = false;
  if (g_hook == nullptr) g_hook = SetWindowsHookExW(WH_GETMESSAGE, WatchProc, nullptr, GetCurrentThreadId());
}

bool InputWatch::Stop() noexcept {
  if (g_hook != nullptr) UnhookWindowsHookEx(std::exchange(g_hook, nullptr));
  return std::exchange(g_used, false);
}

}  // namespace suzu::win::tip
