#pragma once

// 自动同步（ime-303）。规则照 macOS 的 OfflineAuto.swift，收集情况照 OfflineAutoSync.swift。
// 服务进程不联网也不读密码：到时候在后台启动设置程序（--sync-offline）做一次，做完它就退出。

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>

namespace suzu::win::server {

// 自动同步的记录，存在 suzu_sync/offline_auto.json，不含密码。设置程序写，这里只读。
// 字段与设置程序的 Services/Offline/OfflineAuto.cs 一致，时间是 Unix 秒
struct OfflineAuto {
  bool on = true;
  std::optional<double> last;         // 上次完整同步
  std::string failure;                // 上次失败的代号，成功后清空
  std::optional<double> not_before;   // 这之前不自动重试
  bool needs_user = false;            // 等用户处理，不再自动同步
  std::string day;                    // uploads 是哪一天的
  int uploads = 0;                    // 当天自动上传了几次

  static constexpr double kGap = 600;       // 两次自动同步至少间隔多久
  static constexpr double kHour = 3600;     // 一直在用时的间隔，也是当天上传太多后的间隔
  static constexpr int kBusyDay = 24;       // 当天自动上传满这么多次后放慢
  static constexpr double kSettle = 15;     // 回到电脑后等网络接通

  static OfflineAuto Parse(const std::string& json);
  static std::string DayOf(double now);     // 本地日期，例如 2026-1-2

  // 某一刻的情况
  struct Moment {
    double now = 0;
    bool away = false;                // 锁屏，或很久没有操作
    bool dirty = false;               // 上次同步后有新内容
    bool composing = false;
    std::optional<double> back;       // 刚回到电脑或刚恢复网络的时刻
    bool recovered = false;           // 上次失败后网络恢复过
    double jitter = 0;                // 错开各台设备
  };
  // 离开时上传，回来时下载，一直在用则每小时一次
  bool Due(const Moment& m) const;
};

class OfflineAutoSync {
 public:
  struct Input {
    std::function<uint64_t()> edits;      // 有过几次新内容
    std::function<bool()> composing;
    std::function<void()> on_stopped;     // 停下来等用户处理
  };

  OfflineAutoSync() = default;
  ~OfflineAutoSync();
  OfflineAutoSync(const OfflineAutoSync&) = delete;
  OfflineAutoSync& operator=(const OfflineAutoSync&) = delete;

  void Start(std::wstring settings_exe, std::wstring user_dir, Input input);
  // 正在做的那次不打断，它自己会结束
  void Stop();

 private:
  void Loop();

  std::wstring settings_exe_, user_dir_;
  Input input_;
  void* stop_event_ = nullptr;
  std::thread thread_;
};

}  // namespace suzu::win::server
