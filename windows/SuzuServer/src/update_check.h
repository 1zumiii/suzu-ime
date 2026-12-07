#pragma once

#include <functional>
#include <string>
#include <thread>

namespace suzu::win::server {

// 低频更新检查的定时器。联网与判断都在设置应用里（SuzuSettings.exe --background-update-check，
// 规则：每 3 天最多查一次，同一新版本每 7 天最多提醒一次，见 Services/UpdateService.cs）。
// 这里只负责按时调起它：启动 1 分钟后一次，之后每 12 小时一次。它的退出码为 10 时，
// 从状态文件读出要提醒的版本号交给 on_notify（托盘通知）。
class UpdateCheckTimer {
 public:
  UpdateCheckTimer() = default;
  ~UpdateCheckTimer();

  UpdateCheckTimer(const UpdateCheckTimer&) = delete;
  UpdateCheckTimer& operator=(const UpdateCheckTimer&) = delete;

  void Start(std::wstring settings_exe, std::wstring state_file,
             std::function<void(const std::wstring& version)> on_notify);
  void Stop();

 private:
  void ThreadProc();
  void RunOnce();

  std::wstring settings_exe_;
  std::wstring state_file_;
  std::function<void(const std::wstring&)> on_notify_;
  void* stop_event_ = nullptr;
  std::thread thread_;
};

// 从 update_state.json 里取 lastNotifiedVersion 的值；取不到返回空串。只认这一个顶层字符串字段
std::wstring ReadNotifiedVersion(const std::string& json);

}  // namespace suzu::win::server
