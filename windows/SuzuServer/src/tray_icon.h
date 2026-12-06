#pragma once

#include <functional>
#include <string>
#include <thread>

namespace suzu::win::server {

struct TrayCallbacks {
  std::function<void()> on_open_settings;
  std::function<void()> on_deploy;
  std::function<void()> on_sync;
  std::function<void()> on_open_user_dir;
  std::function<void()> on_exit;
};

// Lightweight Win32 notification-area (system tray) icon running on its own
// message thread so users can open SuzuSettings, deploy, sync, or exit cleanly.
class TrayIcon {
 public:
  TrayIcon() = default;
  ~TrayIcon();

  TrayIcon(const TrayIcon&) = delete;
  TrayIcon& operator=(const TrayIcon&) = delete;

  void Start(TrayCallbacks callbacks);
  void Stop();

 private:
  void ThreadProc();

  TrayCallbacks callbacks_;
  void* hwnd_ = nullptr;
  std::thread thread_;
  bool started_ = false;
};

}  // namespace suzu::win::server
