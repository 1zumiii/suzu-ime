#include "candidate_anchor.h"
namespace suzu::win::tip {
RECT ResolveFallbackToastAnchor() noexcept {
  GUITHREADINFO gti{};
  gti.cbSize = sizeof(gti);
  if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) &&
      gti.hwndCaret != nullptr &&
      (gti.rcCaret.right > gti.rcCaret.left ||
       gti.rcCaret.bottom > gti.rcCaret.top)) {
    POINT tl{gti.rcCaret.left, gti.rcCaret.top};
    POINT br{gti.rcCaret.right, gti.rcCaret.bottom};
    if (ClientToScreen(gti.hwndCaret, &tl) &&
        ClientToScreen(gti.hwndCaret, &br)) {
      return RECT{tl.x, tl.y, br.x, br.y};
    }
  }
  POINT pt{};
  if (GetCursorPos(&pt)) {
    return RECT{pt.x + 8, pt.y + 8, pt.x + 8, pt.y + 8};
  }
  return RECT{200, 200, 200, 200};
}
UINT DpiForAnchor(const RECT& anchor) noexcept {
  using GetThreadCtxFn = void*(WINAPI*)();
  using GetAwarenessFn = int(WINAPI*)(void*);
  using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);

  HMODULE user32 = GetModuleHandleW(L"user32.dll");
  int awareness = -1;  // unknown
  if (user32 != nullptr) {
    auto get_ctx = reinterpret_cast<GetThreadCtxFn>(
        GetProcAddress(user32, "GetThreadDpiAwarenessContext"));
    auto get_aw = reinterpret_cast<GetAwarenessFn>(
        GetProcAddress(user32, "GetAwarenessFromDpiAwarenessContext"));
    if (get_ctx != nullptr && get_aw != nullptr) {
      awareness = get_aw(get_ctx());  // 0 unaware, 1 system, 2 per monitor
    }
  }
  if (awareness == 0) {
    return 96;
  }
  if (awareness == 2) {
    static GetDpiForMonitorFn get_mon_dpi = []() -> GetDpiForMonitorFn {
      HMODULE shcore =
          LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      return shcore != nullptr ? reinterpret_cast<GetDpiForMonitorFn>(
                                     GetProcAddress(shcore, "GetDpiForMonitor"))
                               : nullptr;
    }();
    if (get_mon_dpi != nullptr) {
      UINT dx = 0, dy = 0;
      HMONITOR mon = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
      if (SUCCEEDED(get_mon_dpi(mon, 0 /*MDT_EFFECTIVE_DPI*/, &dx, &dy)) &&
          dy >= 48) {
        return dy;
      }
    }
  }
  HDC screen = GetDC(nullptr);
  const int dpi = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
  if (screen != nullptr) ReleaseDC(nullptr, screen);
  return dpi >= 48 ? static_cast<UINT>(dpi) : 96;
}
POINT PlacePanel(const RECT& anchor, const RECT& work, int width, int height, const render::Reach& reach) noexcept {
  const int w = reach.left + width + reach.right, h = reach.top + height + reach.bottom;
  int x = anchor.left - reach.left, y = anchor.bottom + 4;
  if (x + w > work.right) x = work.right - w;
  if (x < work.left) x = work.left;
  if (y + h > work.bottom) y = anchor.top - h - 4;
  if (y < work.top) y = work.top;
  return {x + reach.left, y + reach.top};
}
}
