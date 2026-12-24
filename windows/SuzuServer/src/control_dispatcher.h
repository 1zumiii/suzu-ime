#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core_bridge.h"
#include "util/json_lite.h"

namespace suzu::win::server {

class DeviceSync;

struct ControlContext {
  std::string instance_id;
  bool is_writer = false;
  std::string shared_dir_utf8;
  std::string user_dir_utf8;
  std::string models_dir_utf8;
  std::string staging_dir_utf8;
  std::string state_dir_utf8;
  std::string logs_dir_utf8;
  std::string catalog_path_utf8;
  std::string pleroma_catalog_path_utf8;   // share\pleroma.json（组合推理的模型库名录）
};

// Routes management actions from the Control pipe, cleanly separated from
// CoreBridge's input session lifecycle.
class ControlDispatcher {
 public:
  ControlDispatcher(CoreBridge& bridge, const ControlContext& ctx)
      : bridge_(bridge), ctx_(ctx) {}

  static bool IsOffQueueAction(const std::string& action) noexcept;

  // Executes slow file I/O (SHA-256 hashing, migration scanning/copying) off
  // CoreQueue so active keystroke handling is never blocked.
  void DispatchOffQueue(const std::string& action,
                        const std::string& payload_json,
                        uint32_t& out_status,
                        std::string& out_result_json,
                        bool& out_request_sync,
                        bool& out_request_deploy) const;

  // Executes fast core/settings/status queries on CoreQueue.
  void DispatchOnQueue(const std::string& action,
                       const std::string& payload_json,
                       uint32_t& out_status,
                       std::string& out_result_json) const;

  void TriggerSyncUserData() const;
  void TriggerDeployAsync() const;

  // 设备同步（ime-201）。只读实例不设，sync.* 动作回“只读”
  void SetDeviceSync(DeviceSync* sync) noexcept { device_sync_ = sync; }

 private:
  using JsonKVList =
      std::vector<std::pair<std::string, suzu::input::json::Value>>;
  // dicts.* 动作（DispatchOffQueue 已解析好请求 JSON）
  void DispatchDicts(const std::string& action, const JsonKVList& kv,
                     uint32_t& out_status, std::string& out_result_json,
                     bool& out_request_deploy) const;
  // user_dict.phrases.* 动作：动态个人词汇的列表、删除、清空
  void DispatchPhrases(const std::string& action, const JsonKVList& kv,
                       uint32_t& out_status, std::string& out_result_json) const;
  // pleroma.* 动作：模型库清单、当前选择、写选择
  void DispatchPleroma(const std::string& action, const JsonKVList& kv,
                       uint32_t& out_status, std::string& out_result_json) const;
  // skin.* 动作：导入、重新处理、识别切线、删除候选框图片（skin_store.cpp）
  void DispatchSkin(const std::string& action, const std::string& payload_json,
                    uint32_t& out_status, std::string& out_result_json) const;
  // core.* / ai.* / models.* 等队列内维护动作（control_maintenance.cpp）
  bool DispatchMaintenanceOnQueue(const std::string& action,
                                  const std::string& payload_json,
                                  uint32_t& out_status,
                                  std::string& out_result_json) const;

  CoreBridge& bridge_;
  const ControlContext& ctx_;
  DeviceSync* device_sync_ = nullptr;
  mutable std::mutex write_io_mu_;
  mutable std::mutex appearance_mu_;   // appearance.write 串行，读不拿锁
};

}  // namespace suzu::win::server
