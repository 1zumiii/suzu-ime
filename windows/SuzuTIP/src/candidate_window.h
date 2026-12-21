#pragma once
#include <suzu/win/protocol/render.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_client.h>

namespace suzu::win::tip {
class CandidateWindow {
 public:
  CandidateWindow() = default;
  ~CandidateWindow();
  CandidateWindow(const CandidateWindow&) = delete;
  CandidateWindow& operator=(const CandidateWindow&) = delete;
  void Update(const protocol::SnapshotResponse&, const RECT&, bool has_anchor = true);
  void ShowModeToast(bool ascii_mode, const RECT&, bool has_anchor = true);
  void Reposition(const RECT&);
  void Hide();
  void Destroy();
  static void SetModuleInstance(HINSTANCE) noexcept;
  static void UnregisterWindowClass() noexcept;
  static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);

 private:
#ifdef SUZU_RENDER_TEST
  friend struct RenderTest;
  std::wstring test_pipe_;
#endif
  bool poll_ = false;
  void Present(const protocol::SnapshotResponse&, RECT, bool, UINT);
  bool Request(const protocol::SnapshotResponse&, render::Request);
  bool ReadFrame();
  bool Fallback(const protocol::SnapshotResponse&, render::Request);
  void Poll();
  void Disconnect();
  bool EnsureCreated();
  bool EnsureDib(HDC, int, int);
  void ReleaseDib() noexcept;
  POINT ComputeWindowPos(const RECT&, int, int) const;
  void PlaceAt(const RECT&, int, int, bool);
  HWND hwnd_ = nullptr;
  RECT last_anchor_{};
  bool pending_show_ = false, toast_mode_ = false, has_last_anchor_ = false;
  int width_ = 0, height_ = 0;
  int margin_left_ = 0, margin_top_ = 0, margin_right_ = 0, margin_bottom_ = 0;
  HDC dib_dc_ = nullptr;
  HBITMAP dib_bmp_ = nullptr;
  HGDIOBJ dib_old_bmp_ = nullptr;
  void* bits_ = nullptr;
  int dib_w_ = 0, dib_h_ = 0;
  transport::PipeClient pipe_;
  const render::Surface* view_ = nullptr;
  uint32_t request_ = 0;
  DWORD sequence_ = 0;
  ULONGLONG retry_after_ = 0;
};
}  // namespace suzu::win::tip
