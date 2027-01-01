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
  // 听写提示，一直显示到 Hide。画面由服务端按帧更新
  void ShowVoice(const RECT&);
  void Reposition(const RECT&);
  void Hide();
  void Destroy();
  // 候选框或提示正显示着，或在等位置、等服务端画好。
  bool Showing() const noexcept { return pending_show_ || toast_mode_ || awaiting_ || (hwnd_ && IsWindowVisible(hwnd_)); }
  // 窗口归谁所有，层级跟着它走。默认不归任何窗口。
  void SetOwner(HWND owner);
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
  // 把内容发给服务端就返回，不等绘制。画好后由 OnReply 换上新帧，此前保留旧帧。
  bool Submit(const protocol::SnapshotResponse&, const render::Request&);
  void OnReply();
  bool Accept(const protocol::Frame&);
  void GiveUp();
  void ShowIfPlaced();
  bool ReadFrame(uint32_t request);
  bool Fallback(const protocol::SnapshotResponse&, render::Request);
  void ShowFallback(const protocol::SnapshotResponse&, const render::Request&);
  void Poll();
  void Disconnect();
  bool EnsureCreated();
  bool EnsureDib(HDC, int, int);
  void ReleaseDib() noexcept;
  POINT ComputeWindowPos(const RECT&, int, int) const;
  void PlaceAt(const RECT&, int, int, bool);
  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  RECT last_anchor_{};
  bool pending_show_ = false, toast_mode_ = false, has_last_anchor_ = false;
  int width_ = 0, height_ = 0;
  int margin_left_ = 0, margin_top_ = 0, margin_right_ = 0, margin_bottom_ = 0;
  render::Reach reach_{};
  HDC dib_dc_ = nullptr;
  HBITMAP dib_bmp_ = nullptr;
  HGDIOBJ dib_old_bmp_ = nullptr;
  void* bits_ = nullptr;
  int dib_w_ = 0, dib_h_ = 0;
  transport::PipeClient pipe_;
  const render::Surface* view_ = nullptr;
  uint32_t request_ = 0;    // 最近发出的请求
  uint32_t shown_ = 0;      // 窗口上的帧对应的请求
  bool awaiting_ = false;   // request_ 还没有回复
  bool content_ = false;    // 位图里有可以显示的内容
  protocol::SnapshotResponse display_;  // 服务端无响应时用来画朴素候选窗
  render::Request options_{};
  DWORD sequence_ = 0;
  ULONGLONG retry_after_ = 0;
};
}  // namespace suzu::win::tip
