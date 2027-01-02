#pragma once

#include <atomic>

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/messages.h>

#include "english_state.h"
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
                  const std::wstring& log_dir,
                  SuzuEventCallback callback = nullptr, void* user_data = nullptr);

  void Shutdown();

  // 系统关机或注销时调用：告诉 AI 熔断器这次退出是计划内的，进程随后被系统结束
  // 也不算崩溃。可在任意线程调用（与 Shutdown 互斥），核心不存在时什么也不做。
  void MarkPlannedExit() noexcept;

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

  // 方案重新部署过，下一次按键前重读从方案里取的东西。可在任意线程调用。
  void NoteDeployed() noexcept { marks_stale_ = true; }

  // 核心通知候选可以补排（SUZU_EVENT_CANDIDATES_STALE 的令牌），可在任意线程调用。
  // 留到 TIP 来问时用（Command 收到 arg 为 0 的 SUZU_CMD_REFRESH）。
  void NoteCandidatesStale(int32_t token) noexcept { stale_token_ = token; }

  // 用户词库有了新内容（上屏、改词库、与别的设备同步），自动同步据此决定要不要上传。可在任意线程调用。
  void NoteEdit() noexcept { ++edits_; }
  uint64_t Edits() const noexcept { return edits_; }
  // 最近一次按键后是否还有没上屏的拼音，可在任意线程调用。
  bool Composing() const noexcept { return composing_; }

  // 宿主上屏失败的回报。核心没有这个接口时什么也不做。
  protocol::ErrorCode CommitResult(const protocol::CommitResultRequest& req);

  protocol::ErrorCode SetHostContext(const protocol::SetHostContextRequest& req);

  // 光标换词（suzu_core_cursor_swap）：只用推理引擎、不碰会话，耗时可达数百毫秒，
  // 所以不走 CoreQueue（否则会卡住按键），可在任意线程调用。并发的请求排队，
  // 新请求先让进行中的请求尽快返回；Shutdown 会等它退出再销毁核心。
  // out_lines 为多行文本，格式见 suzu_core.h；没有可列的为空串。
  protocol::ErrorCode CursorSwap(const std::string& text,
                                 int32_t cursor,
                                 std::string& out_lines);

  struct ManagementApi {
    decltype(&suzu_string_free) string_free = nullptr;
    decltype(&suzu_core_deploy_state) deploy_state = nullptr;
    decltype(&suzu_core_deploy) deploy = nullptr;
    decltype(&suzu_core_rebuild_index) rebuild_index = nullptr;
    decltype(&suzu_core_sync_user_data) sync_user_data = nullptr;
    decltype(&suzu_core_is_maintaining) is_maintaining = nullptr;
    decltype(&suzu_core_ai_get_status) ai_get_status = nullptr;
    decltype(&suzu_core_ai_set_enabled) ai_set_enabled = nullptr;
    decltype(&suzu_core_ai_reset_breaker) ai_reset_breaker = nullptr;
    decltype(&suzu_core_diagnostics_json) diagnostics_json = nullptr;
    decltype(&suzu_core_config_get_json) config_get_json = nullptr;
    decltype(&suzu_settings_describe_all_json) settings_describe_json = nullptr;
    decltype(&suzu_formula_validate_json) formula_validate_json = nullptr;
    decltype(&suzu_settings_read_json) settings_read_json = nullptr;
    decltype(&suzu_settings_write_json) settings_write_json = nullptr;
    decltype(&suzu_core_reload_settings) reload_settings = nullptr;
    decltype(&suzu_core_cursor_swap) cursor_swap = nullptr;
    decltype(&suzu_core_cursor_swap_cancel) cursor_swap_cancel = nullptr;
    decltype(&suzu_models_catalog_json) models_catalog_json = nullptr;
    decltype(&suzu_models_install_staged) models_install_staged = nullptr;
    decltype(&suzu_models_activate) models_activate = nullptr;
    decltype(&suzu_migration_preview_json) migration_preview_json = nullptr;
    decltype(&suzu_migration_execute_json) migration_execute_json = nullptr;
    // 用户导入词库（ime-151），旧核心没有时为空
    decltype(&suzu_dicts_preview_json) dicts_preview_json = nullptr;
    decltype(&suzu_dicts_commit_json) dicts_commit_json = nullptr;
    decltype(&suzu_dicts_list_json) dicts_list_json = nullptr;
    decltype(&suzu_dicts_update_json) dicts_update_json = nullptr;
    decltype(&suzu_dicts_entries_json) dicts_entries_json = nullptr;
    decltype(&suzu_dicts_set_reading_json) dicts_set_reading_json = nullptr;
    // 主词库更新，旧核心没有时为空
    decltype(&suzu_dict_pack_status_json) dict_pack_status_json = nullptr;
    decltype(&suzu_dict_pack_install_json) dict_pack_install_json = nullptr;
    // 模型库与 Syzygy 组合推理（Pleroma），旧核心没有时为空
    decltype(&suzu_pleroma_library_json) pleroma_library_json = nullptr;
    decltype(&suzu_pleroma_read_json) pleroma_read_json = nullptr;
    decltype(&suzu_pleroma_write_json) pleroma_write_json = nullptr;
    decltype(&suzu_pleroma_remove_json) pleroma_remove_json = nullptr;
    // 带随包名录与“模型”页下载目录的版本（复用已下载的同一文件），旧核心没有时为空，退回上面三个
    decltype(&suzu_pleroma_library_json_ex) pleroma_library_json_ex = nullptr;
    decltype(&suzu_pleroma_read_json_ex) pleroma_read_json_ex = nullptr;
    decltype(&suzu_pleroma_write_json_ex) pleroma_write_json_ex = nullptr;
    decltype(&suzu_pleroma_remove_json_ex) pleroma_remove_json_ex = nullptr;
    // 删除已下载的模型，旧核心没有时为空
    decltype(&suzu_models_remove) models_remove = nullptr;
    // 用户词库误删词查询与恢复（ime-199），旧核心没有时为空
    decltype(&suzu_core_deleted_words_list_json) deleted_words_list_json = nullptr;
    decltype(&suzu_core_deleted_word_restore_json) deleted_word_restore_json = nullptr;
    // 动态个人词汇（ime-265），旧核心没有时为空
    decltype(&suzu_core_phrases_list_json) phrases_list_json = nullptr;
    decltype(&suzu_core_phrases_remove) phrases_remove = nullptr;
    decltype(&suzu_core_phrases_remove_matching) phrases_remove_matching = nullptr;
    decltype(&suzu_core_phrases_clear) phrases_clear = nullptr;
    // 设备同步（ime-201），旧核心没有时为空
    decltype(&suzu_sync_create) sync_create = nullptr;
    decltype(&suzu_sync_destroy) sync_destroy = nullptr;
    decltype(&suzu_sync_identity_json) sync_identity_json = nullptr;
    decltype(&suzu_sync_peers_json) sync_peers_json = nullptr;
    decltype(&suzu_sync_confirm) sync_confirm = nullptr;
    decltype(&suzu_sync_now) sync_now = nullptr;
    decltype(&suzu_sync_set_peer) sync_set_peer = nullptr;
    decltype(&suzu_sync_forget) sync_forget = nullptr;
    decltype(&suzu_sync_link_open) sync_link_open = nullptr;
    decltype(&suzu_sync_link_start) sync_link_start = nullptr;
    decltype(&suzu_sync_link_packet) sync_link_packet = nullptr;
    decltype(&suzu_sync_link_ready) sync_link_ready = nullptr;
    decltype(&suzu_sync_link_close) sync_link_close = nullptr;
    decltype(&suzu_sync_link_free) sync_link_free = nullptr;
    decltype(&suzu_sync_pair_linked) sync_pair_linked = nullptr;
    decltype(&suzu_sync_send_offer) sync_send_offer = nullptr;
    decltype(&suzu_sync_accept_offers) sync_accept_offers = nullptr;
    // 离线同步（ime-303），旧核心没有时为空
    decltype(&suzu_sync_offline_create) offline_create = nullptr;
    decltype(&suzu_sync_offline_join) offline_join = nullptr;
    decltype(&suzu_sync_offline_leave) offline_leave = nullptr;
    decltype(&suzu_sync_offline_code) offline_code = nullptr;
    decltype(&suzu_sync_offline_status_json) offline_status_json = nullptr;
    decltype(&suzu_sync_offline_set) offline_set = nullptr;
    decltype(&suzu_sync_offline_begin) offline_begin = nullptr;
    decltype(&suzu_sync_offline_advance) offline_advance = nullptr;
    decltype(&suzu_sync_offline_end) offline_end = nullptr;
    decltype(&suzu_sync_offline_invite) offline_invite = nullptr;
    // 候选框图片处理（方寸绘境导入背景、挂件、边框），旧核心没有时为空
    decltype(&suzu_skin_process) skin_process = nullptr;
    decltype(&suzu_skin_image_free) skin_image_free = nullptr;
  };

  const ManagementApi* management_api() const noexcept {
    return api_ ? &mgmt_api_ : nullptr;
  }
  SuzuCore* raw_core() const noexcept { return core_; }

  // 托盘菜单兜底开关（均须在 CoreQueue 工作线程上调用）：
  // 读指定会话的开关值。
  bool ReadSessionOption(uint64_t session_id, const char* option, bool& out_value) const;
  // 仅修改指定会话的开关值（输入管道菜单命令使用）；若为 ascii_mode 同时更新英文状态监听。
  protocol::ErrorCode SetSessionOption(uint64_t session_id,
                                       const char* option,
                                       bool value,
                                       bool& out_ascii_mode,
                                       bool& out_composing);
  // 读最近活跃会话的开关值；没有任何活跃会话时返回 false。
  bool ReadActiveOption(const char* option, bool& out_value) const;
  // 按最近活跃会话的当前值取反，并同步应用到全部活跃会话。
  bool ToggleOptionAllSessions(const char* option);
  bool SetOptionAllSessions(const char* option, bool value);

  // 英文状态的两个开关（english_state.h）。以下除 EnglishIdleDue 外都在 CoreQueue 上调用。
  void SetEnglishPrefsPath(const std::wstring& path);
  // 中英状态变了就调用，在 CoreQueue 上。
  void SetAsciiListener(std::function<void(bool)> listener) { on_ascii_ = std::move(listener); }
  void SetClockForTest(uint64_t (*clock)()) noexcept { clock_ = clock; }
  // 停在英文满十分钟就切回中文。
  void RevertEnglishIfIdle();
  // 到点了没有，可在任意线程调用。
  bool EnglishIdleDue(uint64_t now_ms) const noexcept {
    const uint64_t due = english_due_;
    return due != 0 && now_ms >= due;
  }

 private:
  // 开关文件变了就重读。
  void LoadEnglishPrefs();
  // 处理完一次请求：记下中英状态，把两个开关写进快照。switched 为真时，状态变了算用户切换。
  void NoteEnglish(uint64_t session_id, bool switched, protocol::SnapshotResponse& snap);
  // 服务自己处理的命令（kCmdEnglishKey、kCmdFocusHint）。
  void EnglishCommand(const protocol::CommandRequest& req, SuzuSession* session, protocol::SnapshotResponse& out);
  void ApplyHostEdit(SuzuSession* session, int32_t host_edit);
  void ConvertSnapshot(const SuzuSnapshot* src,
                       uint64_t session_id,
                       uint32_t focus_gen,
                       uint32_t key_seq,
                       protocol::SnapshotResponse& out);

  static protocol::ErrorCode MapStatus(SuzuStatus st) noexcept;

  struct Api;
  Api* api_ = nullptr;
  ManagementApi mgmt_api_{};
  void* module_ = nullptr;
  SuzuCore* core_ = nullptr;
  decltype(&suzu_core_mark_planned_exit) mark_planned_exit_ = nullptr;
  // 保护 core_ 的销毁，供 MarkPlannedExit 从托盘线程安全调用。
  std::mutex exit_mu_;
  // 光标换词在 CoreQueue 之外运行：它持有此锁，Shutdown 销毁核心前先拿此锁。
  // 加锁顺序：swap_mu_ 先，exit_mu_ 后。
  std::mutex swap_mu_;
  uint64_t next_session_id_ = 1;
  uint64_t last_active_session_id_ = 0;
  std::atomic<int32_t> stale_token_{0};
  std::atomic<uint64_t> edits_{0};
  std::atomic<bool> composing_{false};
  std::unordered_map<uint64_t, SuzuSession*> sessions_;
  std::unordered_map<uint64_t, std::string> session_apps_;
  std::wstring english_path_;
  uint64_t english_stamp_ = 0;  // 开关文件的修改时间，0 为没有这个文件
  EnglishPrefs english_prefs_;
  FocusHint focus_hint_;
  EnglishIdle english_idle_;
  bool english_ascii_ = false;
  std::function<void(bool)> on_ascii_;
  // 从方案重读自定义的 AI 标记文字，交给候选窗
  void LoadCustomMarks();
  std::atomic<bool> marks_stale_{false};
  static uint64_t TickNow() noexcept;
  uint64_t (*clock_)() = &TickNow;  // 睡眠的时间也算在内
  std::atomic<uint64_t> english_due_{0};
};

}  // namespace suzu::win::server
