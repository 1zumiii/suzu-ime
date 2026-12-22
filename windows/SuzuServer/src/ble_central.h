#pragma once

// 设备同步的蓝牙部分：Windows 只当中心，找到附近打开着同步页的设备就连上，不做系统配对。
// 收发的包原样交给核心（suzu_sync_link_*，见 suzu_core.h），这里不解析内容。
//
// 只在同步页打开时工作：设置程序每次来读状态时调用 KeepAlive，几秒没来就停止扫描并断开。
// 每条连接用一个线程，断开快慢互不影响。

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "core_bridge.h"

namespace suzu::win::server {

class BleCentral {
 public:
  // in_use：正在同步，这时同步页关了也等它做完
  BleCentral(const CoreBridge::ManagementApi& api, SuzuSync* sync, std::function<bool()> in_use);
  // 断开所有连接。要在 suzu_sync_destroy 之前
  ~BleCentral();
  BleCentral(const BleCentral&) = delete;
  BleCentral& operator=(const BleCentral&) = delete;

  void KeepAlive();
  // "on" 可用；"off" 蓝牙关着；"none" 没有可用的蓝牙；空为还没查到
  std::string State();

 private:
  struct Link;
  struct Scan;
  void Loop();
  void Found(uint64_t address, bool random);
  void RunLink(const std::shared_ptr<Link>& link);

  const CoreBridge::ManagementApi& api_;
  SuzuSync* const sync_;
  const std::function<bool()> in_use_;

  std::mutex mu_;
  std::condition_variable cv_;
  void* const quit_event_;
  bool quit_ = false;
  long long active_until_ = 0;
  std::string state_;
  std::map<uint64_t, std::shared_ptr<Link>> links_;   // 按蓝牙地址，正在连接和已连接的
  std::map<uint64_t, long long> not_before_;          // 刚断开或连不上的，过一会儿再连
  std::thread thread_;
};

}  // namespace suzu::win::server
