#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace suzu::win::server {

struct TrayMenuState {
  bool has_session = false;
  bool ascii_mode = false;
  bool traditionalization = false;
  bool ascii_punct = false;
  bool has_ai_status = false;
  int ai_state = 0;      // SuzuAiState
  int trip_reason = 0;   // SuzuTripReason
};

struct TrayCallbacks {
  // 托盘右键弹菜单前同步查询当前输入状态与 AI 状态（可为空；内部应有超时保护，不卡托盘线程）
  std::function<TrayMenuState()> query_menu_state;
  std::function<void()> on_toggle_ascii_mode;
  std::function<void()> on_toggle_traditionalization;
  std::function<void()> on_toggle_ascii_punct;
  std::function<void()> on_toggle_ai;
  std::function<void()> on_restore_ai;
  std::function<void()> on_open_settings;
  std::function<void()> on_sync;
  std::function<void()> on_open_user_dir;
  // 系统关机或注销（WM_ENDSESSION）时在托盘线程上调用。返回后系统随时可能结束进程，
  // 回调里要先做最要紧的事（标记计划退出），再等服务收尾。
  std::function<void()> on_session_end;
  // 用户点了 ShowNotification 弹出的通知
  std::function<void()> on_notification_click;
};

// Lightweight Win32 notification-area (system tray) icon running on its own
// message thread so users can open SuzuSettings, sync, or exit cleanly.
class TrayIcon {
 public:
  TrayIcon() = default;
  ~TrayIcon();

  TrayIcon(const TrayIcon&) = delete;
  TrayIcon& operator=(const TrayIcon&) = delete;

  void Start(TrayCallbacks callbacks);
  void Stop();

  // 在托盘图标上弹一条系统通知（勿扰时段由系统推迟）。可从任意线程调用；托盘还没建好时丢弃
  void ShowNotification(const std::wstring& title, const std::wstring& text, bool warning = false);
  void NotifyLoadFailure();
  // 图标跟着中英状态换：中文是“铃”，英文是“音”。可从任意线程调用，托盘还没建好时先记下
  void SetAsciiMode(bool ascii);

 private:
  void ThreadProc();

  TrayCallbacks callbacks_;
  // 托盘线程建好窗口后写入；Stop 可能在那之前调用，所以两边都用原子量，
  // 并由 stop_requested_ 补上“窗口还没建好就要求退出”的情况。
  std::atomic<void*> hwnd_{nullptr};
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> pending_failure_{false};
  std::atomic<bool> ascii_{false};
  std::thread thread_;
  bool started_ = false;
};

}  // namespace suzu::win::server
