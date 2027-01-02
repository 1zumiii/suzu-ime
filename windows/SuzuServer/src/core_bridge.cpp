#include "core_bridge.h"

#include "appearance_store.h"
#include "chord_rule.h"
#include "custom_marks.h"
#include "logic/switch_key.h"
#include "server_log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include <suzu/win/transport/pipe_endpoint.h>


namespace suzu::win::server {

struct CoreBridge::Api {
  decltype(&suzu_core_handshake) handshake = nullptr;
  decltype(&suzu_core_create) create = nullptr;
  decltype(&suzu_core_destroy) destroy = nullptr;
  decltype(&suzu_core_deploy_state) deploy_state = nullptr;
  decltype(&suzu_snapshot_release) snapshot_release = nullptr;
  decltype(&suzu_session_create) session_create = nullptr;
  decltype(&suzu_session_destroy) session_destroy = nullptr;
  decltype(&suzu_session_activate) session_activate = nullptr;
  decltype(&suzu_session_deactivate) session_deactivate = nullptr;
  decltype(&suzu_session_process_key) session_process_key = nullptr;
  decltype(&suzu_session_command) session_command = nullptr;
  decltype(&suzu_session_set_host_context) session_set_host_context = nullptr;
  decltype(&suzu_session_set_option) session_set_option = nullptr;  // 可选
  decltype(&suzu_session_get_option) session_get_option = nullptr;  // 可选
  // 可选，新输入核心（ime-136）才有
  SuzuStatus (*session_page_command)(SuzuSession*, int32_t command, uint64_t page_token,
                                     int32_t index, const SuzuSnapshot** out) = nullptr;
  SuzuStatus (*session_commit_result)(SuzuSession*, uint64_t commit_id, bool ok) = nullptr;
};

namespace {

template <typename Fn>
bool LoadSym(HMODULE mod, const char* name, Fn& out) {
  out = reinterpret_cast<Fn>(GetProcAddress(mod, name));
  return out != nullptr;
}

std::wstring GetExeDirectory() {
  wchar_t buf[MAX_PATH * 4]{};
  DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) {
    return {};
  }
  return std::filesystem::path(buf).parent_path().wstring();
}

}  // namespace

CoreBridge::~CoreBridge() { Shutdown(); }

bool CoreBridge::Initialize(const std::wstring& dll_dir,
                            const std::wstring& shared_data_dir,
                            const std::wstring& user_data_dir,
                            const std::wstring& state_dir,
                            const std::wstring& log_dir,
                            SuzuEventCallback callback, void* user_data) {
  Shutdown();

  const std::wstring search_dir = dll_dir.empty() ? GetExeDirectory() : dll_dir;
  if (search_dir.empty()) {
    return false;
  }

  const std::wstring dll_path = search_dir + L"\\rime_llm.dll";
  HMODULE mod = LoadLibraryExW(
      dll_path.c_str(), nullptr,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (mod == nullptr) {
    ServerLog("stage=core_load status=missing_dll");
    return false;
  }

  auto* api = new Api();
  const bool loaded =
      LoadSym(mod, "suzu_core_handshake", api->handshake) &&
      LoadSym(mod, "suzu_core_create", api->create) &&
      LoadSym(mod, "suzu_core_destroy", api->destroy) &&
      LoadSym(mod, "suzu_core_deploy_state", api->deploy_state) &&
      LoadSym(mod, "suzu_snapshot_release", api->snapshot_release) &&
      LoadSym(mod, "suzu_session_create", api->session_create) &&
      LoadSym(mod, "suzu_session_destroy", api->session_destroy) &&
      LoadSym(mod, "suzu_session_activate", api->session_activate) &&
      LoadSym(mod, "suzu_session_deactivate", api->session_deactivate) &&
      LoadSym(mod, "suzu_session_process_key", api->session_process_key) &&
      LoadSym(mod, "suzu_session_command", api->session_command) &&
      LoadSym(mod, "suzu_session_set_host_context",
              api->session_set_host_context);
  if (!loaded) {
    delete api;
    FreeLibrary(mod);
    ServerLog("stage=core_load status=missing_symbols");
    return false;
  }

  LoadSym(mod, "suzu_session_set_option", api->session_set_option);
  LoadSym(mod, "suzu_session_get_option", api->session_get_option);
  LoadSym(mod, "suzu_session_page_command", api->session_page_command);
  LoadSym(mod, "suzu_session_commit_result", api->session_commit_result);

  // Load optional management & settings ABI symbols (best-effort).
  mgmt_api_ = ManagementApi{};
  mgmt_api_.deploy_state = api->deploy_state;
  LoadSym(mod, "suzu_string_free", mgmt_api_.string_free);
  LoadSym(mod, "suzu_core_deploy", mgmt_api_.deploy);
  LoadSym(mod, "suzu_core_rebuild_index", mgmt_api_.rebuild_index);
  LoadSym(mod, "suzu_core_sync_user_data", mgmt_api_.sync_user_data);
  LoadSym(mod, "suzu_core_is_maintaining", mgmt_api_.is_maintaining);
  LoadSym(mod, "suzu_core_ai_get_status", mgmt_api_.ai_get_status);
  LoadSym(mod, "suzu_core_ai_set_enabled", mgmt_api_.ai_set_enabled);
  LoadSym(mod, "suzu_core_ai_reset_breaker", mgmt_api_.ai_reset_breaker);
  LoadSym(mod, "suzu_core_diagnostics_json", mgmt_api_.diagnostics_json);
  LoadSym(mod, "suzu_core_config_get_json", mgmt_api_.config_get_json);
  LoadSym(mod, "suzu_core_mark_planned_exit", mark_planned_exit_);
  LoadSym(mod, "suzu_settings_describe_all_json", mgmt_api_.settings_describe_json);
  LoadSym(mod, "suzu_formula_validate_json", mgmt_api_.formula_validate_json);
  LoadSym(mod, "suzu_settings_read_json", mgmt_api_.settings_read_json);
  LoadSym(mod, "suzu_settings_write_json", mgmt_api_.settings_write_json);
  LoadSym(mod, "suzu_core_reload_settings", mgmt_api_.reload_settings);
  LoadSym(mod, "suzu_core_cursor_swap", mgmt_api_.cursor_swap);
  LoadSym(mod, "suzu_core_cursor_swap_cancel", mgmt_api_.cursor_swap_cancel);
  LoadSym(mod, "suzu_models_catalog_json", mgmt_api_.models_catalog_json);
  LoadSym(mod, "suzu_models_install_staged", mgmt_api_.models_install_staged);
  LoadSym(mod, "suzu_models_activate", mgmt_api_.models_activate);
  LoadSym(mod, "suzu_migration_preview_json", mgmt_api_.migration_preview_json);
  LoadSym(mod, "suzu_migration_execute_json", mgmt_api_.migration_execute_json);
  LoadSym(mod, "suzu_dicts_preview_json", mgmt_api_.dicts_preview_json);
  LoadSym(mod, "suzu_dicts_commit_json", mgmt_api_.dicts_commit_json);
  LoadSym(mod, "suzu_dicts_list_json", mgmt_api_.dicts_list_json);
  LoadSym(mod, "suzu_dicts_update_json", mgmt_api_.dicts_update_json);
  LoadSym(mod, "suzu_dicts_entries_json", mgmt_api_.dicts_entries_json);
  LoadSym(mod, "suzu_dicts_set_reading_json", mgmt_api_.dicts_set_reading_json);
  LoadSym(mod, "suzu_dict_pack_status_json", mgmt_api_.dict_pack_status_json);
  LoadSym(mod, "suzu_dict_pack_install_json", mgmt_api_.dict_pack_install_json);
  LoadSym(mod, "suzu_pleroma_library_json", mgmt_api_.pleroma_library_json);
  LoadSym(mod, "suzu_pleroma_read_json", mgmt_api_.pleroma_read_json);
  LoadSym(mod, "suzu_pleroma_write_json", mgmt_api_.pleroma_write_json);
  LoadSym(mod, "suzu_pleroma_remove_json", mgmt_api_.pleroma_remove_json);
  LoadSym(mod, "suzu_pleroma_library_json_ex", mgmt_api_.pleroma_library_json_ex);
  LoadSym(mod, "suzu_pleroma_read_json_ex", mgmt_api_.pleroma_read_json_ex);
  LoadSym(mod, "suzu_pleroma_write_json_ex", mgmt_api_.pleroma_write_json_ex);
  LoadSym(mod, "suzu_pleroma_remove_json_ex", mgmt_api_.pleroma_remove_json_ex);
  LoadSym(mod, "suzu_models_remove", mgmt_api_.models_remove);
  LoadSym(mod, "suzu_core_deleted_words_list_json", mgmt_api_.deleted_words_list_json);
  LoadSym(mod, "suzu_core_deleted_word_restore_json", mgmt_api_.deleted_word_restore_json);
  LoadSym(mod, "suzu_core_phrases_list_json", mgmt_api_.phrases_list_json);
  LoadSym(mod, "suzu_core_phrases_remove", mgmt_api_.phrases_remove);
  LoadSym(mod, "suzu_core_phrases_remove_matching", mgmt_api_.phrases_remove_matching);
  LoadSym(mod, "suzu_core_phrases_clear", mgmt_api_.phrases_clear);
  LoadSym(mod, "suzu_sync_create", mgmt_api_.sync_create);
  LoadSym(mod, "suzu_sync_destroy", mgmt_api_.sync_destroy);
  LoadSym(mod, "suzu_sync_identity_json", mgmt_api_.sync_identity_json);
  LoadSym(mod, "suzu_sync_peers_json", mgmt_api_.sync_peers_json);
  LoadSym(mod, "suzu_sync_confirm", mgmt_api_.sync_confirm);
  LoadSym(mod, "suzu_sync_now", mgmt_api_.sync_now);
  LoadSym(mod, "suzu_sync_set_peer", mgmt_api_.sync_set_peer);
  LoadSym(mod, "suzu_sync_forget", mgmt_api_.sync_forget);
  LoadSym(mod, "suzu_sync_link_open", mgmt_api_.sync_link_open);
  LoadSym(mod, "suzu_sync_link_start", mgmt_api_.sync_link_start);
  LoadSym(mod, "suzu_sync_link_packet", mgmt_api_.sync_link_packet);
  LoadSym(mod, "suzu_sync_link_ready", mgmt_api_.sync_link_ready);
  LoadSym(mod, "suzu_sync_link_close", mgmt_api_.sync_link_close);
  LoadSym(mod, "suzu_sync_link_free", mgmt_api_.sync_link_free);
  LoadSym(mod, "suzu_sync_pair_linked", mgmt_api_.sync_pair_linked);
  LoadSym(mod, "suzu_sync_send_offer", mgmt_api_.sync_send_offer);
  LoadSym(mod, "suzu_sync_accept_offers", mgmt_api_.sync_accept_offers);
  LoadSym(mod, "suzu_sync_offline_create", mgmt_api_.offline_create);
  LoadSym(mod, "suzu_sync_offline_join", mgmt_api_.offline_join);
  LoadSym(mod, "suzu_sync_offline_leave", mgmt_api_.offline_leave);
  LoadSym(mod, "suzu_sync_offline_code", mgmt_api_.offline_code);
  LoadSym(mod, "suzu_sync_offline_status_json", mgmt_api_.offline_status_json);
  LoadSym(mod, "suzu_sync_offline_set", mgmt_api_.offline_set);
  LoadSym(mod, "suzu_sync_offline_begin", mgmt_api_.offline_begin);
  LoadSym(mod, "suzu_sync_offline_advance", mgmt_api_.offline_advance);
  LoadSym(mod, "suzu_sync_offline_end", mgmt_api_.offline_end);
  LoadSym(mod, "suzu_sync_offline_invite", mgmt_api_.offline_invite);
  LoadSym(mod, "suzu_skin_process", mgmt_api_.skin_process);
  LoadSym(mod, "suzu_skin_image_free", mgmt_api_.skin_image_free);

  SuzuBuildInfo info;
  SUZU_STRUCT_INIT(SuzuBuildInfo, info);
  if (api->handshake(SUZU_CORE_ABI_VERSION, &info) != SUZU_OK) {
    delete api;
    FreeLibrary(mod);
    ServerLog("stage=core_load status=abi_mismatch");
    return false;
  }

  std::string shared_utf8, user_utf8, state_utf8, log_utf8;
  if (!transport::WideToUtf8(shared_data_dir, shared_utf8) ||
      !transport::WideToUtf8(user_data_dir, user_utf8) ||
      !transport::WideToUtf8(state_dir, state_utf8) ||
      !transport::WideToUtf8(log_dir, log_utf8)) {
    delete api;
    FreeLibrary(mod);
    return false;
  }

  SuzuCoreConfig cfg;
  SUZU_STRUCT_INIT(SuzuCoreConfig, cfg);
  cfg.event_callback = callback;
  cfg.event_user_data = user_data;
  cfg.shared_data_dir = shared_utf8.c_str();
  cfg.user_data_dir = user_utf8.c_str();
  cfg.state_dir = state_utf8.c_str();
  cfg.log_dir = log_utf8.c_str();
  cfg.app_name = "rime.suzu.windows";
  cfg.distribution_name = "Suzu";
  cfg.distribution_code_name = "SuzuWindows";
  cfg.distribution_version = info.core_version ? info.core_version : "0.1.0";

  // 旧版单独存的每页候选数先并进核心的设置，核心启动时就读到
  (void)server::ApplyPageSize(user_utf8, mgmt_api_.settings_write_json, mgmt_api_.string_free);

  SuzuCore* core = nullptr;
  const SuzuStatus st = api->create(&cfg, &core);
  if (st != SUZU_OK || core == nullptr) {
    delete api;
    FreeLibrary(mod);
    ServerLog("stage=core_create status=failed code=%d",
                 static_cast<int>(st));
    return false;
  }

  // 等第一份词库索引建好再开放按键管道，慢机器上要几秒。提前开放只会让每个键都等到超时。
  for (int i = 0; i < 1000; ++i) {
    if (api->deploy_state(core) != SUZU_DEPLOY_RUNNING) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  module_ = mod;
  api_ = api;
  {
    std::lock_guard<std::mutex> lock(exit_mu_);
    core_ = core;
  }

  ServerLog("stage=core_ready version=%s commit=%s "
               "ai=%d",
               info.core_version ? info.core_version : "-",
               info.git_commit ? info.git_commit : "-",
               info.has_ai ? 1 : 0);
  LoadCustomMarks();
  return true;
}

void CoreBridge::LoadCustomMarks() {
  marks_stale_ = false;
  std::vector<std::string> marks;
  for (const char* key : {"llm_rerank/badge", "llm_rerank/badge2"}) {
    char* raw = nullptr;
    if (mgmt_api_.config_get_json == nullptr || mgmt_api_.string_free == nullptr ||
        mgmt_api_.config_get_json(core_, "rime_ice.schema", key, &raw) != SUZU_OK || raw == nullptr) {
      continue;
    }
    std::vector<std::pair<std::string, suzu::input::json::Value>> fields;
    std::string error;
    if (suzu::input::json::parse_flat_object(std::string("{\"mark\":") + raw + "}", &fields, &error) &&
        fields.size() == 1 && !fields[0].second.str.empty() && !CustomMarks::BuiltIn(fields[0].second.str)) {
      marks.push_back(fields[0].second.str);
    }
    mgmt_api_.string_free(raw);
  }
  CustomMarks::Set(std::move(marks));
}

void CoreBridge::Shutdown() {
  if (api_ != nullptr) {
    for (auto& kv : sessions_) {
      if (kv.second != nullptr) {
        api_->session_destroy(kv.second);
      }
    }
    sessions_.clear();
    if (core_ != nullptr) {
      // 先让进行中的光标换词尽快返回，再等它退出，之后才能销毁核心。
      {
        std::lock_guard<std::mutex> lock(exit_mu_);
        if (mgmt_api_.cursor_swap_cancel != nullptr) mgmt_api_.cursor_swap_cancel(core_);
      }
      std::lock_guard<std::mutex> swap_lock(swap_mu_);
      std::lock_guard<std::mutex> lock(exit_mu_);
      api_->destroy(core_);
      core_ = nullptr;
    }
    delete api_;
    api_ = nullptr;
  }
  if (module_ != nullptr) {
    FreeLibrary(static_cast<HMODULE>(module_));
    module_ = nullptr;
  }
}

void CoreBridge::MarkPlannedExit() noexcept {
  std::lock_guard<std::mutex> lock(exit_mu_);
  if (core_ != nullptr && mark_planned_exit_ != nullptr) {
    mark_planned_exit_(core_);
  }
}

protocol::ErrorCode CoreBridge::CursorSwap(const std::string& text,
                                           int32_t cursor,
                                           std::string& out_lines) {
  out_lines.clear();
  if (cursor < 0) {
    return protocol::ErrorCode::kMalformedPayload;
  }
  // 让进行中的请求尽快返回，免得排队等满它的耗时。
  {
    std::lock_guard<std::mutex> lock(exit_mu_);
    if (core_ != nullptr && mgmt_api_.cursor_swap_cancel != nullptr) {
      mgmt_api_.cursor_swap_cancel(core_);
    }
  }
  std::lock_guard<std::mutex> swap_lock(swap_mu_);
  SuzuCore* core = nullptr;
  {
    std::lock_guard<std::mutex> lock(exit_mu_);
    core = core_;
  }
  if (core == nullptr || mgmt_api_.cursor_swap == nullptr ||
      mgmt_api_.string_free == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  char* lines = nullptr;
  const SuzuStatus st = mgmt_api_.cursor_swap(core, text.c_str(), cursor, &lines);
  if (lines != nullptr) {
    out_lines.assign(lines);
    mgmt_api_.string_free(lines);
  }
  if (st == SUZU_OK) {
    return protocol::ErrorCode::kOk;
  }
  // 被新的请求取代（SUZU_E_NOT_READY）或没有推理引擎：这次没有结果，不是故障。
  out_lines.clear();
  return MapStatus(st);
}

protocol::ErrorCode CoreBridge::MapStatus(SuzuStatus st) noexcept {
  switch (st) {
    case SUZU_OK:
      return protocol::ErrorCode::kOk;
    case SUZU_E_INVALID_ARGUMENT:
      return protocol::ErrorCode::kMalformedPayload;
    case SUZU_E_NOT_READY:
      return protocol::ErrorCode::kServerNotReady;
    case SUZU_E_NOT_FOUND:
      return protocol::ErrorCode::kSessionNotFound;
    default:
      return protocol::ErrorCode::kInternalError;
  }
}

void CoreBridge::ConvertSnapshot(const SuzuSnapshot* src,
                                 uint64_t session_id,
                                 uint32_t focus_gen,
                                 uint32_t key_seq,
                                 protocol::SnapshotResponse& out) {
  out = protocol::SnapshotResponse{};
  out.session_id = session_id;
  out.focus_gen = focus_gen;
  out.key_seq = key_seq;
  if (src == nullptr) {
    return;
  }
  out.serial = src->serial;
  out.changed = src->changed;
  out.handled = src->handled;
  out.composing = src->composing;
  composing_ = src->composing;
  if (src->commit_text != nullptr && src->commit_text[0] != '\0') NoteEdit();
  out.ascii_mode = src->ascii_mode;
  out.is_last_page = src->is_last_page;
  out.preedit_caret = src->preedit_caret;
  out.preedit_sel_start = src->preedit_sel_start;
  out.preedit_sel_end = src->preedit_sel_end;
  out.highlighted = src->highlighted;
  out.page_size = src->page_size;
  out.page_no = src->page_no;
  out.ai_state = src->ai_state;
  if (src->struct_size >= sizeof(SuzuSnapshot)) {  // 旧核心给的结构体没有这两项
    out.page_token = src->page_token;
    out.commit_id = src->commit_id;
  }
  if (src->commit_text != nullptr) out.commit_text = src->commit_text;
  if (src->preedit != nullptr) out.preedit = src->preedit;
  if (src->schema_id != nullptr) out.schema_id = src->schema_id;
  if (src->schema_name != nullptr) out.schema_name = src->schema_name;
  if (src->candidates != nullptr && src->candidate_count > 0) {
    out.candidates.reserve(src->candidate_count);
    for (uint32_t i = 0; i < src->candidate_count; ++i) {
      protocol::CandidateItem item;
      if (src->candidates[i].text != nullptr) item.text = src->candidates[i].text;
      if (src->candidates[i].comment != nullptr) {
        item.comment = src->candidates[i].comment;
      }
      if (src->candidates[i].label != nullptr) item.label = src->candidates[i].label;
      item.flags = src->candidates[i].flags;
      out.candidates.push_back(std::move(item));
    }
  }
}

protocol::ErrorCode CoreBridge::CreateSession(uint64_t& out_session_id) {
  if (core_ == nullptr || api_ == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  SuzuSession* s = nullptr;
  const SuzuStatus st = api_->session_create(core_, &s);
  if (st != SUZU_OK || s == nullptr) {
    return MapStatus(st);
  }
  const uint64_t id = next_session_id_++;
  sessions_.emplace(id, s);
  last_active_session_id_ = id;
  out_session_id = id;
  return protocol::ErrorCode::kOk;
}

protocol::ErrorCode CoreBridge::DestroySession(uint64_t session_id) {
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return protocol::ErrorCode::kSessionNotFound;
  }
  if (api_ != nullptr && it->second != nullptr) {
    api_->session_destroy(it->second);
  }
  sessions_.erase(it);
  session_apps_.erase(session_id);
  composing_ = false;
  if (last_active_session_id_ == session_id) {
    last_active_session_id_ = sessions_.empty() ? 0 : sessions_.begin()->first;
  }
  return protocol::ErrorCode::kOk;
}

protocol::ErrorCode CoreBridge::ActivateSession(
    const protocol::ActivateSessionRequest& req,
    protocol::SnapshotResponse& out_snap) {
  if (core_ == nullptr || api_ == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  auto it = sessions_.find(req.session_id);
  if (it == sessions_.end()) {
    return protocol::ErrorCode::kSessionNotFound;
  }
  last_active_session_id_ = req.session_id;
  session_apps_[req.session_id] = req.app_id;
  LoadEnglishPrefs();
  RevertEnglishIfIdle();
  SuzuHostInfo host;
  SUZU_STRUCT_INIT(SuzuHostInfo, host);
  host.app_id = req.app_id.c_str();
  host.secure_input = req.secure_input;
  const SuzuSnapshot* snap = nullptr;
  const SuzuStatus st = api_->session_activate(it->second, &host, &snap);
  if (st != SUZU_OK) {
    if (snap) api_->snapshot_release(snap);
    return MapStatus(st);
  }
  ConvertSnapshot(snap, req.session_id, req.focus_gen, 0, out_snap);
  api_->snapshot_release(snap);
  NoteEnglish(req.session_id, false, out_snap);
  return protocol::ErrorCode::kOk;
}

protocol::ErrorCode CoreBridge::DeactivateSession(
    const protocol::DeactivateSessionRequest& req,
    protocol::SnapshotResponse& out_snap) {
  if (core_ == nullptr || api_ == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  auto it = sessions_.find(req.session_id);
  if (it == sessions_.end()) {
    return protocol::ErrorCode::kSessionNotFound;
  }
  const SuzuSnapshot* snap = nullptr;
  const SuzuStatus st = api_->session_deactivate(it->second, &snap);
  if (st != SUZU_OK) {
    if (snap) api_->snapshot_release(snap);
    return MapStatus(st);
  }
  ConvertSnapshot(snap, req.session_id, req.focus_gen, 0, out_snap);
  api_->snapshot_release(snap);
  return protocol::ErrorCode::kOk;
}

// 请求带着宿主编辑：在处理按键或命令之前、同一次核心队列调用里作废上文。
// 核心不认 SUZU_CMD_HOST_EDIT 时退回 ai_ctx_reset（整体作废，按无上文排序），不报错、不吞键。
void CoreBridge::ApplyHostEdit(SuzuSession* session, int32_t host_edit) {
  if (host_edit == 0) {
    return;
  }
  const SuzuSnapshot* snap = nullptr;
  SuzuStatus st = api_->session_command(session, SUZU_CMD_HOST_EDIT, host_edit, &snap);
  if (snap) api_->snapshot_release(snap);
  if (st != SUZU_OK) {
    snap = nullptr;
    st = api_->session_command(session, SUZU_CMD_HOST_EDIT, SUZU_HOST_EDIT_OTHER, &snap);
    if (snap) api_->snapshot_release(snap);
  }
  if (st != SUZU_OK && api_->session_set_option != nullptr) {
    snap = nullptr;
    api_->session_set_option(session, "ai_ctx_reset", true, &snap);
    if (snap) api_->snapshot_release(snap);
  }
}

protocol::ErrorCode CoreBridge::ProcessKey(
    const protocol::ProcessKeyRequest& req,
    protocol::SnapshotResponse& out_snap) {
  if (core_ == nullptr || api_ == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  auto it = sessions_.find(req.session_id);
  if (it == sessions_.end()) {
    return protocol::ErrorCode::kSessionNotFound;
  }
  last_active_session_id_ = req.session_id;
  if (marks_stale_) LoadCustomMarks();
  RevertEnglishIfIdle();  // 先切回中文，再处理这个键
  english_idle_.KeyAt(clock_());
  ApplyHostEdit(it->second, req.host_edit);
  const SuzuSnapshot* snap = nullptr;
  stale_token_ = 0;  // 编码要变了，之前的补排作废
  if (req.late_ms > 0) {
    // 旧核心不认这条命令，照常每键都等模型
    (void)api_->session_command(it->second, SUZU_CMD_KEY_LATE, req.late_ms, &snap);
    if (snap) api_->snapshot_release(snap);
    snap = nullptr;
  }
  const SuzuStatus st = api_->session_process_key(
      it->second, req.keycode, req.modifiers, &snap);
  if (st != SUZU_OK) {
    if (snap) api_->snapshot_release(snap);
    return MapStatus(st);
  }
  ConvertSnapshot(snap, req.session_id, req.focus_gen, req.key_seq, out_snap);
  api_->snapshot_release(snap);

  // 引擎不处理、但应用会拿去改选区或文字的组合键：先结束组字（见 chord_rule.h）。
  if (!out_snap.handled && out_snap.composing && out_snap.commit_text.empty()) {
    const RefusedChord refused = RefusedChordRule(req.keycode, req.modifiers);
    if (refused != RefusedChord::kKeep) {
      const SuzuSnapshot* cleared = nullptr;
      const SuzuStatus clear_st = api_->session_command(
          it->second, SUZU_CMD_CLEAR_COMPOSITION, 0, &cleared);
      // 清不掉就原样回复，由 TIP 自己的规则兜底。
      if (clear_st == SUZU_OK && cleared != nullptr) {
        ConvertSnapshot(cleared, req.session_id, req.focus_gen, req.key_seq, out_snap);
        out_snap.handled = refused == RefusedChord::kCancelOnly;
      }
      if (cleared) api_->snapshot_release(cleared);
    }
  }
  NoteEnglish(req.session_id, true, out_snap);
  return protocol::ErrorCode::kOk;
}

protocol::ErrorCode CoreBridge::Command(const protocol::CommandRequest& req,
                                        protocol::SnapshotResponse& out_snap) {
  if (core_ == nullptr || api_ == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  auto it = sessions_.find(req.session_id);
  if (it == sessions_.end()) {
    return protocol::ErrorCode::kSessionNotFound;
  }
  last_active_session_id_ = req.session_id;
  ApplyHostEdit(it->second, req.host_edit);
  if (req.command == protocol::kCmdEnglishKey || req.command == protocol::kCmdFocusHint) {
    EnglishCommand(req, it->second, out_snap);
    return protocol::ErrorCode::kOk;
  }
  int32_t arg = req.arg;
  if (req.command == SUZU_CMD_REFRESH && arg == 0) {
    arg = stale_token_.exchange(0);
    if (arg == 0) {  // 没有要补排的，handled 为 false，TIP 不动界面
      out_snap = protocol::SnapshotResponse{};
      out_snap.session_id = req.session_id;
      out_snap.focus_gen = req.focus_gen;
      out_snap.key_seq = req.key_seq;
      return protocol::ErrorCode::kOk;
    }
  }
  const SuzuSnapshot* snap = nullptr;
  const SuzuStatus st =
      req.page_token != 0 && api_->session_page_command != nullptr
          ? api_->session_page_command(it->second, req.command, req.page_token,
                                       arg, &snap)
          : api_->session_command(it->second, req.command, arg, &snap);
  if (st != SUZU_OK) {
    if (snap) api_->snapshot_release(snap);
    return MapStatus(st);
  }
  ConvertSnapshot(snap, req.session_id, req.focus_gen, req.key_seq, out_snap);
  api_->snapshot_release(snap);
  NoteEnglish(req.session_id, true, out_snap);
  return protocol::ErrorCode::kOk;
}

protocol::ErrorCode CoreBridge::CommitResult(
    const protocol::CommitResultRequest& req) {
  if (core_ == nullptr || api_ == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  auto it = sessions_.find(req.session_id);
  if (it == sessions_.end()) {
    return protocol::ErrorCode::kSessionNotFound;
  }
  if (api_->session_commit_result == nullptr) {
    return protocol::ErrorCode::kOk;
  }
  return MapStatus(api_->session_commit_result(it->second, req.commit_id, req.ok));
}

protocol::ErrorCode CoreBridge::SetHostContext(
    const protocol::SetHostContextRequest& req) {
  if (core_ == nullptr || api_ == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  auto it = sessions_.find(req.session_id);
  if (it == sessions_.end()) {
    return protocol::ErrorCode::kSessionNotFound;
  }
  SuzuHostContext ctx;
  SUZU_STRUCT_INIT(SuzuHostContext, ctx);
  ctx.text_before_cursor =
      req.secure_input ? "" : req.text_before_cursor.c_str();
  ctx.source = req.secure_input ? SUZU_CONTEXT_NONE : req.source;
  ctx.generation = req.generation;
  return MapStatus(api_->session_set_host_context(it->second, &ctx));
}

bool CoreBridge::ReadSessionOption(uint64_t session_id,
                                   const char* option,
                                   bool& out_value) const {
  if (core_ == nullptr || api_ == nullptr || api_->session_get_option == nullptr ||
      option == nullptr) {
    return false;
  }
  auto it = sessions_.find(session_id);
  if (it == sessions_.end() || it->second == nullptr) {
    return false;
  }
  bool val = false;
  if (api_->session_get_option(it->second, option, &val) != SUZU_OK) {
    return false;
  }
  out_value = val;
  return true;
}

protocol::ErrorCode CoreBridge::SetSessionOption(uint64_t session_id,
                                                 const char* option,
                                                 bool value,
                                                 bool& out_ascii_mode,
                                                 bool& out_composing) {
  out_ascii_mode = false;
  out_composing = false;
  if (core_ == nullptr || api_ == nullptr || api_->session_set_option == nullptr ||
      option == nullptr) {
    return protocol::ErrorCode::kServerNotReady;
  }
  auto it = sessions_.find(session_id);
  if (it == sessions_.end() || it->second == nullptr) {
    return protocol::ErrorCode::kSessionNotFound;
  }
  const SuzuSnapshot* snap = nullptr;
  const SuzuStatus st =
      api_->session_set_option(it->second, option, value, &snap);
  if (st != SUZU_OK) {
    if (snap) api_->snapshot_release(snap);
    return MapStatus(st);
  }
  if (snap) {
    out_ascii_mode = snap->ascii_mode;
    out_composing = snap->composing;
    api_->snapshot_release(snap);
  } else if (api_->session_get_option != nullptr) {
    (void)api_->session_get_option(it->second, "ascii_mode", &out_ascii_mode);
  }
  if (std::strcmp(option, "ascii_mode") == 0) {
    protocol::SnapshotResponse now;
    now.ascii_mode = out_ascii_mode;
    NoteEnglish(session_id, true, now);
  }
  return protocol::ErrorCode::kOk;
}

bool CoreBridge::ReadActiveOption(const char* option, bool& out_value) const {
  if (core_ == nullptr || api_ == nullptr || api_->session_get_option == nullptr ||
      option == nullptr || sessions_.empty()) {
    return false;
  }
  SuzuSession* target = nullptr;
  auto it = sessions_.find(last_active_session_id_);
  if (it != sessions_.end()) {
    target = it->second;
  } else {
    target = sessions_.begin()->second;
  }
  if (target == nullptr) return false;
  bool val = false;
  if (api_->session_get_option(target, option, &val) != SUZU_OK) return false;
  out_value = val;
  return true;
}

bool CoreBridge::ToggleOptionAllSessions(const char* option) {
  bool cur = false;
  ReadActiveOption(option, cur);
  return SetOptionAllSessions(option, !cur);
}

bool CoreBridge::SetOptionAllSessions(const char* option, bool value) {
  if (core_ == nullptr || api_ == nullptr || api_->session_set_option == nullptr ||
      option == nullptr || sessions_.empty()) {
    return false;
  }
  for (auto& kv : sessions_) {
    if (kv.second == nullptr) continue;
    const SuzuSnapshot* snap = nullptr;
    api_->session_set_option(kv.second, option, value, &snap);
    if (snap) api_->snapshot_release(snap);
  }
  if (std::strcmp(option, "ascii_mode") == 0) {
    protocol::SnapshotResponse now;
    now.ascii_mode = value;
    NoteEnglish(last_active_session_id_, true, now);
  }
  return true;
}

uint64_t CoreBridge::TickNow() noexcept { return GetTickCount64(); }

void CoreBridge::SetEnglishPrefsPath(const std::wstring& path) {
  english_path_ = path;
  LoadEnglishPrefs();
}

void CoreBridge::LoadEnglishPrefs() {
  if (english_path_.empty()) return;
  WIN32_FILE_ATTRIBUTE_DATA info{};
  uint64_t stamp = 0;
  if (GetFileAttributesExW(english_path_.c_str(), GetFileExInfoStandard, &info)) {
    stamp = (static_cast<uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime;
  }
  if (stamp == english_stamp_) return;
  english_stamp_ = stamp;
  // 没有文件、读不到或内容有误都按关闭处理
  english_prefs_ = {};
  std::ifstream file(std::filesystem::path(english_path_), std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  english_prefs_ = ParseEnglishPrefs(text);
  english_idle_.SetEnabled(english_prefs_.idle_revert, clock_());
  english_due_ = english_idle_.DueAt();
}

void CoreBridge::RevertEnglishIfIdle() {
  const uint64_t now = clock_();
  if (!english_idle_.Expired(now)) return;
  LoadEnglishPrefs();  // 这期间可能已经关掉
  if (!english_idle_.Expired(now)) return;
  if (!SetOptionAllSessions("ascii_mode", false)) {
    protocol::SnapshotResponse chinese;
    NoteEnglish(last_active_session_id_, true, chinese);
  }
}

void CoreBridge::NoteEnglish(uint64_t session_id, bool switched, protocol::SnapshotResponse& snap) {
  const uint64_t now = clock_();
  if (switched && snap.ascii_mode != english_ascii_) focus_hint_.Switched(session_apps_[session_id], snap.ascii_mode, now);
  const bool changed = snap.ascii_mode != english_ascii_;
  english_ascii_ = snap.ascii_mode;
  if (changed && on_ascii_) on_ascii_(english_ascii_);
  english_idle_.Update(snap.ascii_mode, now);
  english_due_ = english_idle_.DueAt();
  snap.english_focus_hint = english_prefs_.focus_hint;
  snap.english_idle_revert = english_prefs_.idle_revert;
  const auto it = sessions_.find(session_id);
  if (it != sessions_.end() && api_->session_get_option != nullptr) {
    (void)api_->session_get_option(it->second, logic::kCtrlSwitchOption, &snap.ctrl_switch);
  }
}

void CoreBridge::EnglishCommand(const protocol::CommandRequest& req, SuzuSession* session,
                                protocol::SnapshotResponse& out) {
  RevertEnglishIfIdle();
  const uint64_t now = clock_();
  out = protocol::SnapshotResponse{};
  out.session_id = req.session_id;
  out.focus_gen = req.focus_gen;
  out.key_seq = req.key_seq;
  if (api_->session_get_option != nullptr) (void)api_->session_get_option(session, "ascii_mode", &out.ascii_mode);
  if (req.command == protocol::kCmdEnglishKey) {
    const uint64_t ago = req.arg > 0 ? static_cast<uint64_t>(req.arg) : 0;
    english_idle_.KeyAt(now > ago ? now - ago : now);
  } else {
    LoadEnglishPrefs();
    out.handled = english_prefs_.focus_hint && focus_hint_.Claim(session_apps_[req.session_id], out.ascii_mode, now);
  }
  NoteEnglish(req.session_id, false, out);
}

}  // namespace suzu::win::server
