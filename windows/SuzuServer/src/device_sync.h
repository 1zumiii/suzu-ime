#pragma once

// 设备同步（ime-201）：服务进程持有 Rime，同步服务跑在这里；设置程序经控制通道读状态、发操作。
// 照 macOS 的 DeviceSync.swift：
//
// - 用到同步功能才启动：已配对过设备，或设置程序打开了同步页。没用过的用户不监听、不广播。
// - “发现附近的设备”开关默认关（打开后用户目录里有 suzu_sync/nearby_on）。开着时用 DNS-SD 广播
//   _suzu-sync._tcp（TXT 带设备 id 和平台），查找附近设备每次 30 秒就停，查到的地址留着供“立即同步”用；
//   关着时既不广播也不查找，已配对的设备用核心记下的上次连通地址同步。
// - 蓝牙不看这个开关：同步页打开着就查找并连接（ble_central.h），接上的设备同步、配对都优先走蓝牙。
// - 只读实例（同一账号的另一个登录会话）不启动同步。

#include <windows.h>
#include <windns.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "ble_central.h"
#include "core_bridge.h"
#include "util/json_lite.h"

namespace suzu::win::server {

class DeviceSync {
 public:
  using JsonKVList = std::vector<std::pair<std::string, suzu::input::json::Value>>;

  // on_config_applied：收到主机的配置并写入后调用（在核心的工作线程上），由调用方重读设置并部署
  DeviceSync(CoreBridge& bridge, std::string user_dir_utf8, std::function<void()> on_config_applied);
  ~DeviceSync();
  DeviceSync(const DeviceSync&) = delete;
  DeviceSync& operator=(const DeviceSync&) = delete;

  // 服务启动时：已配对过设备才启动
  void StartIfPaired();
  // 销毁核心之前调用：停掉广播、查找和同步服务（等进行中的会话结束）
  void Stop();

  // 控制通道的 sync.* 动作。请求 JSON：{"peer","accept","prefs"}
  void Handle(const std::string& action, const JsonKVList& kv, uint32_t& out_status,
              std::string& out_json);

 private:
  struct Nearby {
    std::string id, name, platform, host;
    int port = 0;
  };
  struct ResolveCtx {
    DeviceSync* owner = nullptr;
    std::wstring query;
    std::string label;
    DNS_SERVICE_RESOLVE_REQUEST req{};
    DNS_SERVICE_CANCEL cancel{};
    std::atomic<bool> done{false};
  };

  bool EnsureStarted();
  void OnEvent(const std::string& event, const std::string& detail);
  void AddNotice(const std::string& peer, bool ok, const std::string& text, bool pair);
  std::string StateJson();
  bool NearbyOn() const;
  void SetNearby(bool on);

  // DNS-SD
  void Register();
  void Deregister();
  void Discover();
  void StopBrowse();
  void TimerLoop();
  static VOID WINAPI OnRegistered(DWORD status, PVOID ctx, PDNS_SERVICE_INSTANCE inst);
  static VOID WINAPI OnBrowse(DWORD status, PVOID ctx, PDNS_RECORD records);
  static VOID WINAPI OnResolved(DWORD status, PVOID ctx, PDNS_SERVICE_INSTANCE inst);
  void Resolve(const std::wstring& full_name);

  CoreBridge& bridge_;
  const std::string user_dir_;
  std::function<void()> on_config_applied_;

  std::mutex mu_;   // 下面的状态
  SuzuSync* sync_ = nullptr;
  std::shared_ptr<BleCentral> ble_;
  bool start_failed_ = false;
  std::string my_id_, my_name_;
  int port_ = 0;
  std::map<std::string, Nearby> nearby_;   // 按实例名
  std::map<std::string, Nearby> linked_;   // 蓝牙接上的，按设备 id
  std::string prompt_;                     // pair_code 事件的原始 JSON，空为没有
  std::map<std::string, std::string> busy_;
  bool pairing_ = false;
  int notice_seq_ = 0;
  std::vector<std::string> notices_;       // 每项一段 JSON

  // DNS-SD 状态。系统回调在线程池上，可能与发起调用同步发生：回调里只用原子量或 dns_mu_ 的短临界区，
  // 而调系统 API（注册、注销、开始与取消查找）时不持有 dns_mu_，这些操作之间由 reg_mu_ / browse_mu_ 串行
  std::mutex reg_mu_;
  PDNS_SERVICE_INSTANCE reg_instance_ = nullptr;
  DNS_SERVICE_REGISTER_REQUEST reg_req_{};
  bool registered_ = false;
  std::atomic<bool> deregistering_{false};
  HANDLE dereg_done_ = nullptr;

  std::mutex browse_mu_;
  std::mutex dns_mu_;   // browsing_ 与 resolving_
  std::wstring browse_query_;
  DNS_SERVICE_BROWSE_REQUEST browse_req_{};
  DNS_SERVICE_CANCEL browse_cancel_{};
  bool browsing_ = false;
  HANDLE browse_cancelled_ = nullptr;
  std::map<std::wstring, std::unique_ptr<ResolveCtx>> resolving_;
  std::vector<std::unique_ptr<ResolveCtx>> finished_resolves_;   // 回调可能还会来，进程结束前不释放

  // 查找 30 秒后自动停
  std::thread timer_;
  std::condition_variable timer_cv_;
  std::mutex timer_mu_;
  bool timer_quit_ = false;
  long long browse_deadline_ms_ = 0;   // 0 为没在查找
};

}  // namespace suzu::win::server
