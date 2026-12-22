#pragma once

// 让附近另一台 Windows 找到并连上（本机当外设）。由 BleSync 在同步页打开时持有，只在它的线程上使用。

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core_bridge.h"

namespace suzu::win::server {

// 系统的回调可能在停止之后才跑完，所以用 shared_ptr 持有，回调里只留弱引用
class BlePeripheral : public std::enable_shared_from_this<BlePeripheral> {
 public:
  BlePeripheral(const CoreBridge::ManagementApi& api, SuzuSync* sync);
  ~BlePeripheral();
  BlePeripheral(const BlePeripheral&) = delete;
  BlePeripheral& operator=(const BlePeripheral&) = delete;

  // 开始广播。不成时抛 winrt::hresult_error，仍要 Stop。quit 置位时放弃
  void Start(void* quit);
  // 告诉连着的电脑并等它们用完，停止广播
  void Stop();
  // 广播还在进行。系统停掉它（如蓝牙重启）后要重新建一个
  bool Alive() const;
  // 收走用完的连接
  void Reap();

 private:
  struct Gatt;
  struct Client;
  void Subscribers();   // 已持锁
  void Packet(const std::wstring& id, const uint8_t* data, int32_t size);

  const CoreBridge::ManagementApi& api_;
  SuzuSync* const sync_;
  std::unique_ptr<Gatt> gatt_;
  std::mutex mu_;
  bool stopping_ = false;
  unsigned long long started_ = 0;
  std::map<std::wstring, std::shared_ptr<Client>> clients_;            // 按系统给的设备标识
  std::map<std::wstring, std::vector<std::string>> early_;             // 订阅的通知到达之前就来的包
  std::vector<std::shared_ptr<Client>> done_;                          // 已不在用，等核心放手
};

}  // namespace suzu::win::server
