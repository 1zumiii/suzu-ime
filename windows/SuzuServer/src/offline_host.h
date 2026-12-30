#pragma once

// 离线同步在服务进程里的一侧（ime-303），照 macOS 的 OfflineHost.swift：把设置程序经控制通道发来的 offline.*
// 转给核心。这里只合并词库，不联网，联网的部分都在设置程序里。
//
// 核心做一步可能要几秒。offline.advance 立即返回，设置程序再用 offline.step 来等结果。

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core_bridge.h"
#include "util/json_lite.h"

namespace suzu::win::server {

class OfflineHost {
 public:
  using JsonKVList = std::vector<std::pair<std::string, suzu::input::json::Value>>;

  // 核心的工作线程上的事件。不是离线同步的返回 false
  bool OnEvent(const std::string& event, const std::string& detail);
  // 停止同步服务前调用：正在等的立刻返回
  void Interrupt();

  // 请求 JSON：{"run","body","text"}，body 是交给核心的 JSON。sync 在调用期间要一直有效
  void Handle(const std::string& action, const JsonKVList& kv, const CoreBridge::ManagementApi& api,
              SuzuSync* sync, uint32_t& out_status, std::string& out_json);

 private:
  void Wait(uint64_t run, uint32_t& out_status, std::string& out_json);

  std::mutex mu_;
  std::condition_variable changed_;
  uint64_t run_ = 0;
  bool has_step_ = false;
  std::string step_;       // 最近一步的结果，取走后清掉
  std::string progress_;
  bool interrupted_ = false;
};

}  // namespace suzu::win::server
