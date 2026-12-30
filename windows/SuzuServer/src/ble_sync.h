#pragma once

// 设备同步的蓝牙部分：找到附近打开着同步页的设备就连上，不做系统配对。
// 对手机和 Mac 当中心；网卡支持时还当外设（ble_peripheral.h），两台 Windows 之间才连得上。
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

#include "ble_peripheral.h"
#include "core_bridge.h"

namespace suzu::win::server {

class BleSync {
 public:
  // in_use：正在同步，这时同步页关了也等它做完。on_left：同步页关了，在自己的线程上调用
  BleSync(const CoreBridge::ManagementApi& api, SuzuSync* sync, std::function<bool()> in_use, std::function<void()> on_left);
  // 断开所有连接。要在 suzu_sync_destroy 之前
  ~BleSync();
  BleSync(const BleSync&) = delete;
  BleSync& operator=(const BleSync&) = delete;

  void KeepAlive();
  // 不再查找，断开连接。正在同步的先做完
  void Leave();
  // "on" 可用；"off" 蓝牙关着；"none" 没有可用的蓝牙；空为还没查到
  std::string State();
  // 刚打开同步页的一小段时间，附近有设备的话这时该连上了
  bool Searching();
  // 别的 Windows 能不能找到本机。还没查到时算能
  bool Visible();

 private:
  struct Link;
  struct Scan;
  void Loop();
  void Found(uint64_t address, bool random, bool windows);
  void RunLink(const std::shared_ptr<Link>& link);

  const CoreBridge::ManagementApi& api_;
  SuzuSync* const sync_;
  const std::function<bool()> in_use_;
  const std::function<void()> on_left_;

  std::mutex mu_;
  std::condition_variable cv_;
  void* const quit_event_;
  bool quit_ = false;
  long long active_until_ = 0;
  long long opened_ = 0;   // 同步页这次打开的时间
  std::string state_;
  bool can_advertise_ = true;
  std::map<uint64_t, std::shared_ptr<Link>> links_;   // 按蓝牙地址，正在连接和已连接的
  std::map<uint64_t, long long> not_before_;          // 刚断开或连不上的，过一会儿再连
  std::thread thread_;
};

}  // namespace suzu::win::server
