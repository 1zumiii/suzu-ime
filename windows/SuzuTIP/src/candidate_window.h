#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwrite.h>

#include <string>
#include <vector>

#include <suzu/win/protocol/messages.h>

struct ID2D1Factory;
struct ID2D1DCRenderTarget;
struct IDWriteFactory;
struct IDWriteTextFormat;
struct IDWriteTextLayout;

namespace suzu::win::tip {

// Non-activating topmost popup window for desktop candidate display.
// Text is drawn with Direct2D/DirectWrite so color fonts (emoji) render in
// color; sizes follow the DPI of the monitor the anchor is on.
class CandidateWindow {
 public:
  CandidateWindow() = default;
  ~CandidateWindow();

  CandidateWindow(const CandidateWindow&) = delete;
  CandidateWindow& operator=(const CandidateWindow&) = delete;

  // has_anchor=false: the host has no caret position yet (e.g. Chromium
  // before layout). A hidden window then waits for Reposition() instead of
  // appearing at a made-up spot; a visible window stays where it is.
  void Update(const protocol::SnapshotResponse& snapshot,
              const RECT& anchor_rect,
              bool has_anchor = true);
  void ShowModeToast(bool ascii_mode,
                     const RECT& anchor_rect,
                     bool has_anchor = true);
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
  enum class Role { kPreedit, kBadge, kCandidate, kComment, kToast };
  enum class ThemeMode { kSystem, kLight, kDark };
  struct AppearanceConfig {
    bool vertical = false;
    float font_size = 16.0f;
    bool show_comment = true;
    ThemeMode theme = ThemeMode::kSystem;
  };
  struct Run {
    IDWriteTextLayout* layout = nullptr;
    float x = 0;
    float y = 0;
    Role role = Role::kCandidate;
    bool selected = false;
    // 注释里的“暗标记”（标记后跟 U+FE0E），画成半透明，与 Android 一致。
    std::vector<DWRITE_TEXT_RANGE> dim_ranges;
  };

  bool EnsureCreated();
  bool EnsureTextFormat(UINT dpi);
  void ReloadAppearanceIfNeeded();
  void ReleaseRuns();
  IDWriteTextLayout* MakeLayout(const std::wstring& text,
                                float& width,
                                float& height);
  void Paint(HDC hdc);
  void PlaceAt(const RECT& anchor_rect, int width, int height, bool show);

  HWND hwnd_ = nullptr;
  ID2D1Factory* d2d_ = nullptr;
  IDWriteFactory* dwrite_ = nullptr;
  ID2D1DCRenderTarget* rt_ = nullptr;
  IDWriteTextFormat* format_ = nullptr;
  UINT format_dpi_ = 0;
  float format_font_size_ = 0.0f;
  float scale_ = 1.0f;
  AppearanceConfig appearance_{};
  FILETIME appearance_mtime_{};
  bool appearance_loaded_ = false;
  ULONGLONG last_appearance_check_ms_ = 0;
  std::vector<Run> runs_;
  // Highlight rectangle of the selected candidate, in pixels.
  float hl_left_ = 0, hl_top_ = 0, hl_right_ = 0, hl_bottom_ = 0;
  bool has_highlight_ = false;
  int width_ = 0;
  int height_ = 0;
  bool pending_show_ = false;
  bool toast_mode_ = false;
};

}  // namespace suzu::win::tip
