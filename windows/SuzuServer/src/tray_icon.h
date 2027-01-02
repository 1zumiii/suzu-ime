#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include <suzu/win/menu/menu_state.h>
#include <suzu/win/protocol/messages.h>

namespace suzu::win::server {

struct TrayCallbacks {
  // 托盘右键弹菜单前同步查询当前输入状态与 AI 状态（可为空；内部应有超时保护，不卡托盘线程）
  std::function<menu::InputMenuViewState()> query_menu_state;
  std::function<void(protocol::InputMenuCommand)> on_menu_command;
  std::function<void()> on_open_settings;
  // 系统关机或注销（WM_ENDSESSION）时在托盘线程上调用。返回后系统随时可能结束进程，
  // 回调里要先做最要紧的事（标记计划退出），再等服务收尾。
  std::function<void()> on_session_end;
  // 用户点了 ShowNotification 弹出的通知
  std::function<void()> on_notification_click;
};

// Lightweight Win32 notification-area (system tray) icon running on its own
// message thread so users can open SuzuSettings, sync, or toggle options.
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
