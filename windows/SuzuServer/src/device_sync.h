#pragma once

// 设备同步（ime-201）：服务进程持有 Rime，同步服务跑在这里；设置程序经控制通道读状态、发操作。
// 照 macOS 的 DeviceSync.swift：
//
// - 用到同步功能才启动：已配对过设备，或设置程序打开了同步页。
// - 同步页打开着、“发现附近的设备”也开着，才查找并连接附近的设备（ble_sync.h）。
// - 离线同步（offline.*）与蓝牙同步共用一个同步服务，只用离线同步时不启动蓝牙。
// - 只读实例（同一账号的另一个登录会话）不启动同步。

#include <windows.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "ble_sync.h"
#include "core_bridge.h"
#include "offline_host.h"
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
  // 销毁核心之前调用：断开连接，停掉同步服务（等进行中的会话结束）
  void Stop();

  // 控制通道的 sync.* 动作。请求 JSON：{"peer","accept","prefs","body"}
  void Handle(const std::string& action, const JsonKVList& kv, uint32_t& out_status,
              std::string& out_json);
  // 离线同步的 offline.* 动作（ime-303），不接通蓝牙
  void HandleOffline(const std::string& action, const JsonKVList& kv, uint32_t& out_status,
                     std::string& out_json);

 private:
  struct Nearby {
    std::string id, name, platform;
  };

  bool EnsureStarted();
  // 同步服务加上蓝牙
  bool EnsureBluetooth();
  bool HasPeers() const;
  // “发现附近的设备”开关，与 macOS 相同：没动过时，配对过设备算开着，否则关着
  bool NearbyOn() const;
  void SetNearby(bool on);
  void OnEvent(const std::string& event, const std::string& detail);
  void AddNotice(const std::string& peer, bool ok, const std::string& text, bool pair, bool offer = false);
  std::string StateJson();

  CoreBridge& bridge_;
  const std::string user_dir_;
  std::function<void()> on_config_applied_;
  OfflineHost offline_;

  std::mutex mu_;   // 下面的状态
  SuzuSync* sync_ = nullptr;
  std::shared_ptr<BleSync> ble_;
  std::string my_id_, my_name_;
  std::map<std::string, Nearby> nearby_;   // 接上的设备，按设备 id
  std::string prompt_;                     // pair_code 事件的原始 JSON，空为没有
  std::string offer_;                      // offer 事件的原始 JSON，含密码，只留在内存里等设置程序取走
  std::map<std::string, std::string> busy_;
  bool pairing_ = false;
  int notice_seq_ = 0;
  std::vector<std::string> notices_;       // 每项一段 JSON
};

}  // namespace suzu::win::server
