#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/messages.h>

#include "suzu_core.h"

namespace suzu::win::server {

// Owns the dynamically loaded rime_llm.dll (suzu_input_core) and SuzuCore*
// instance. All methods MUST be invoked serially on CoreQueue's worker thread.
class CoreBridge {
 public:
  CoreBridge() = default;
  ~CoreBridge();

  CoreBridge(const CoreBridge&) = delete;
  CoreBridge& operator=(const CoreBridge&) = delete;

  // Loads rime_llm.dll from dll_dir (or executable directory if empty),
  // verifies ABI v1, and creates SuzuCore*.
  // Returns false if rime_llm.dll is unavailable or init fails.
  bool Initialize(const std::wstring& dll_dir,
                  const std::wstring& shared_data_dir,
                  const std::wstring& user_data_dir,
                  const std::wstring& state_dir,
                  const std::wstring& log_dir);

  void Shutdown();

  bool IsReady() const noexcept { return core_ != nullptr; }

  protocol::ErrorCode CreateSession(uint64_t& out_session_id);
  protocol::ErrorCode DestroySession(uint64_t session_id);

  protocol::ErrorCode ActivateSession(
      const protocol::ActivateSessionRequest& req,
      protocol::SnapshotResponse& out_snap);

  protocol::ErrorCode DeactivateSession(
      const protocol::DeactivateSessionRequest& req,
      protocol::SnapshotResponse& out_snap);

  protocol::ErrorCode ProcessKey(const protocol::ProcessKeyRequest& req,
                                 protocol::SnapshotResponse& out_snap);

  protocol::ErrorCode Command(const protocol::CommandRequest& req,
                              protocol::SnapshotResponse& out_snap);

  protocol::ErrorCode SetHostContext(const protocol::SetHostContextRequest& req);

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
  };

  void HandleControlAction(const std::string& action,
                           const std::string& payload_json,
                           const ControlContext& ctx,
                           uint32_t& out_status,
                           std::string& out_result_json);

 private:
  void ConvertSnapshot(const SuzuSnapshot* src,
                       uint64_t session_id,
                       uint32_t focus_gen,
                       uint32_t key_seq,
                       protocol::SnapshotResponse& out);

  static protocol::ErrorCode MapStatus(SuzuStatus st) noexcept;

  struct Api;
  Api* api_ = nullptr;
  void* module_ = nullptr;
  SuzuCore* core_ = nullptr;
  uint64_t next_session_id_ = 1;
  std::unordered_map<uint64_t, SuzuSession*> sessions_;
};

}  // namespace suzu::win::server
