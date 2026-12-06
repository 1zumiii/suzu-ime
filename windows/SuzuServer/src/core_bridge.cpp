#include "core_bridge.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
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

  // Optional / management symbols
  decltype(&suzu_string_free) string_free = nullptr;
  decltype(&suzu_core_deploy) deploy = nullptr;
  decltype(&suzu_core_sync_user_data) sync_user_data = nullptr;
  decltype(&suzu_core_ai_get_status) ai_get_status = nullptr;
  decltype(&suzu_core_ai_set_enabled) ai_set_enabled = nullptr;
  decltype(&suzu_core_ai_reset_breaker) ai_reset_breaker = nullptr;
  decltype(&suzu_core_diagnostics_json) diagnostics_json = nullptr;
  decltype(&suzu_settings_describe_json) settings_describe_json = nullptr;
  decltype(&suzu_settings_read_json) settings_read_json = nullptr;
  decltype(&suzu_settings_write_json) settings_write_json = nullptr;
  decltype(&suzu_models_catalog_json) models_catalog_json = nullptr;
  decltype(&suzu_models_install_staged) models_install_staged = nullptr;
  decltype(&suzu_models_activate) models_activate = nullptr;
  decltype(&suzu_migration_preview_json) migration_preview_json = nullptr;
  decltype(&suzu_migration_execute_json) migration_execute_json = nullptr;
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
                            const std::wstring& log_dir) {
  Shutdown();

  const std::wstring search_dir = dll_dir.empty() ? GetExeDirectory() : dll_dir;
  if (search_dir.empty()) {
    return false;
  }

  // Set LUA_CPATH_5_4 before loading rime_llm.dll / rime.dll so UCRT's _environ
  // captures it and librime-lua resolves require("rime_llm") to this directory.
  const std::wstring lua_cpath = search_dir + L"\\?.dll;;";
  SetEnvironmentVariableW(L"LUA_CPATH_5_4", lua_cpath.c_str());
  SetEnvironmentVariableW(L"LUA_CPATH", lua_cpath.c_str());

  const std::wstring dll_path = search_dir + L"\\rime_llm.dll";
  HMODULE mod = LoadLibraryExW(
      dll_path.c_str(), nullptr,
      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (mod == nullptr) {
    std::fprintf(stderr,
                 "[suzu_server] stage=core_load status=missing_dll\n");
    std::fflush(stderr);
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
    std::fprintf(stderr,
                 "[suzu_server] stage=core_load status=missing_symbols\n");
    std::fflush(stderr);
    return false;
  }

  // Load optional management & settings ABI symbols (best-effort).
  LoadSym(mod, "suzu_string_free", api->string_free);
  LoadSym(mod, "suzu_core_deploy", api->deploy);
  LoadSym(mod, "suzu_core_sync_user_data", api->sync_user_data);
  LoadSym(mod, "suzu_core_ai_get_status", api->ai_get_status);
  LoadSym(mod, "suzu_core_ai_set_enabled", api->ai_set_enabled);
  LoadSym(mod, "suzu_core_ai_reset_breaker", api->ai_reset_breaker);
  LoadSym(mod, "suzu_core_diagnostics_json", api->diagnostics_json);
  LoadSym(mod, "suzu_settings_describe_json", api->settings_describe_json);
  LoadSym(mod, "suzu_settings_read_json", api->settings_read_json);
  LoadSym(mod, "suzu_settings_write_json", api->settings_write_json);
  LoadSym(mod, "suzu_models_catalog_json", api->models_catalog_json);
  LoadSym(mod, "suzu_models_install_staged", api->models_install_staged);
  LoadSym(mod, "suzu_models_activate", api->models_activate);
  LoadSym(mod, "suzu_migration_preview_json", api->migration_preview_json);
  LoadSym(mod, "suzu_migration_execute_json", api->migration_execute_json);

  SuzuBuildInfo info;
  SUZU_STRUCT_INIT(SuzuBuildInfo, info);
  if (api->handshake(SUZU_CORE_ABI_VERSION, &info) != SUZU_OK) {
    delete api;
    FreeLibrary(mod);
    std::fprintf(stderr,
                 "[suzu_server] stage=core_load status=abi_mismatch\n");
    std::fflush(stderr);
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
  cfg.shared_data_dir = shared_utf8.c_str();
  cfg.user_data_dir = user_utf8.c_str();
  cfg.state_dir = state_utf8.c_str();
  cfg.log_dir = log_utf8.c_str();
  cfg.app_name = "rime.suzu.windows";
  cfg.distribution_name = "Suzu";
  cfg.distribution_code_name = "SuzuWindows";
  cfg.distribution_version = info.core_version ? info.core_version : "0.1.0";

  SuzuCore* core = nullptr;
  const SuzuStatus st = api->create(&cfg, &core);
  if (st != SUZU_OK || core == nullptr) {
    delete api;
    FreeLibrary(mod);
    std::fprintf(stderr,
                 "[suzu_server] stage=core_create status=failed code=%d\n",
                 static_cast<int>(st));
    std::fflush(stderr);
    return false;
  }

  // Wait briefly for initial deploy to finish so immediate keystrokes work.
  for (int i = 0; i < 200; ++i) {
    if (api->deploy_state(core) != SUZU_DEPLOY_RUNNING) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }

  module_ = mod;
  api_ = api;
  core_ = core;

  std::fprintf(stderr,
               "[suzu_server] stage=core_ready version=%s commit=%s rime=%d "
               "ai=%d\n",
               info.core_version ? info.core_version : "-",
               info.git_commit ? info.git_commit : "-",
               info.has_rime ? 1 : 0, info.has_ai ? 1 : 0);
  std::fflush(stderr);
  return true;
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
  out.ascii_mode = src->ascii_mode;
  out.is_last_page = src->is_last_page;
  out.preedit_caret = src->preedit_caret;
  out.preedit_sel_start = src->preedit_sel_start;
  out.preedit_sel_end = src->preedit_sel_end;
  out.highlighted = src->highlighted;
  out.page_size = src->page_size;
  out.page_no = src->page_no;
  out.ai_state = src->ai_state;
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
  const SuzuSnapshot* snap = nullptr;
  const SuzuStatus st = api_->session_process_key(
      it->second, req.keycode, req.modifiers, &snap);
  if (st != SUZU_OK) {
    if (snap) api_->snapshot_release(snap);
    return MapStatus(st);
  }
  ConvertSnapshot(snap, req.session_id, req.focus_gen, req.key_seq, out_snap);
  api_->snapshot_release(snap);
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
  const SuzuSnapshot* snap = nullptr;
  const SuzuStatus st =
      api_->session_command(it->second, req.command, req.arg, &snap);
  if (st != SUZU_OK) {
    if (snap) api_->snapshot_release(snap);
    return MapStatus(st);
  }
  ConvertSnapshot(snap, req.session_id, req.focus_gen, req.key_seq, out_snap);
  api_->snapshot_release(snap);
  return protocol::ErrorCode::kOk;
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

namespace {

std::string JsonEscape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  out.push_back('"');
  return out;
}

bool ExtractJsonStringField(const std::string& json,
                            const std::string& key,
                            std::string& out_val) {
  const std::string needle = "\"" + key + "\"";
  size_t pos = json.find(needle);
  if (pos == std::string::npos) return false;
  pos = json.find(':', pos + needle.size());
  if (pos == std::string::npos) return false;
  ++pos;
  while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' ||
                               json[pos] == '\r' || json[pos] == '\n')) {
    ++pos;
  }
  if (pos >= json.size() || json[pos] != '"') return false;
  ++pos;
  std::string val;
  while (pos < json.size()) {
    char c = json[pos++];
    if (c == '\\' && pos < json.size()) {
      char n = json[pos++];
      switch (n) {
        case '"': val.push_back('"'); break;
        case '\\': val.push_back('\\'); break;
        case '/': val.push_back('/'); break;
        case 'n': val.push_back('\n'); break;
        case 'r': val.push_back('\r'); break;
        case 't': val.push_back('\t'); break;
        default: val.push_back(n); break;
      }
    } else if (c == '"') {
      out_val = std::move(val);
      return true;
    } else {
      val.push_back(c);
    }
  }
  return false;
}

bool ExtractJsonBoolField(const std::string& json,
                          const std::string& key,
                          bool& out_val) {
  const std::string needle = "\"" + key + "\"";
  size_t pos = json.find(needle);
  if (pos == std::string::npos) return false;
  pos = json.find(':', pos + needle.size());
  if (pos == std::string::npos) return false;
  ++pos;
  while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' ||
                               json[pos] == '\r' || json[pos] == '\n')) {
    ++pos;
  }
  if (json.compare(pos, 4, "true") == 0) {
    out_val = true;
    return true;
  }
  if (json.compare(pos, 5, "false") == 0) {
    out_val = false;
    return true;
  }
  return false;
}

std::string TakeCoreString(decltype(&suzu_string_free) free_fn, char* s) {
  if (!s) return {};
  std::string out(s);
  if (free_fn) free_fn(s);
  return out;
}

}  // namespace

void CoreBridge::HandleControlAction(const std::string& action,
                                     const std::string& payload_json,
                                     const ControlContext& ctx,
                                     uint32_t& out_status,
                                     std::string& out_result_json) {
  out_status = SUZU_OK;
  out_result_json = "{}";

  if (action == "status.get") {
    int deploy_st = -1;
    SuzuAiStatus ai{};
    SUZU_STRUCT_INIT(SuzuAiStatus, ai);
    bool has_ai_status = false;
    std::string diag_json = "{}";

    if (core_ != nullptr && api_ != nullptr) {
      if (api_->deploy_state) {
        deploy_st = static_cast<int>(api_->deploy_state(core_));
      }
      if (api_->ai_get_status && api_->ai_get_status(core_, &ai) == SUZU_OK) {
        has_ai_status = true;
      }
      if (api_->diagnostics_json) {
        char* d = nullptr;
        if (api_->diagnostics_json(core_, &d) == SUZU_OK && d != nullptr) {
          diag_json = TakeCoreString(api_->string_free, d);
        }
      }
    }

    std::ostringstream oss;
    oss << "{"
        << "\"instance_id\":" << JsonEscape(ctx.instance_id)
        << ",\"role\":" << JsonEscape(ctx.is_writer ? "writer" : "readonly")
        << ",\"core_ready\":" << (IsReady() ? "true" : "false")
        << ",\"deploy_state\":" << deploy_st
        << ",\"ai_state\":" << (has_ai_status ? ai.state : 0)
        << ",\"trip_reason\":" << (has_ai_status ? ai.trip_reason : 0)
        << ",\"consecutive_crashes\":" << (has_ai_status ? ai.consecutive_crashes : 0u)
        << ",\"consecutive_timeouts\":" << (has_ai_status ? ai.consecutive_timeouts : 0u)
        << ",\"shared_dir\":" << JsonEscape(ctx.shared_dir_utf8)
        << ",\"user_dir\":" << JsonEscape(ctx.user_dir_utf8)
        << ",\"models_dir\":" << JsonEscape(ctx.models_dir_utf8)
        << ",\"logs_dir\":" << JsonEscape(ctx.logs_dir_utf8)
        << ",\"diagnostics\":" << (diag_json.empty() ? "{}" : diag_json)
        << "}";
    out_result_json = oss.str();
    return;
  }

  if (action == "appearance.read") {
    std::filesystem::path p =
        std::filesystem::u8path(ctx.user_dir_utf8) / "suzu_appearance.json";
    std::ifstream in(p, std::ios::binary);
    if (in) {
      std::ostringstream ss;
      ss << in.rdbuf();
      out_result_json = ss.str();
      if (out_result_json.empty()) out_result_json = "{}";
    } else {
      out_result_json =
          "{\"layout\":\"horizontal\",\"font_size\":16,\"page_size\":5,\"theme\":\"system\",\"show_comment\":true}";
    }
    return;
  }

  if (action == "appearance.write") {
    if (!ctx.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"当前会话为只读实例，无法写入外观设置\"}";
      return;
    }
    std::filesystem::path p =
        std::filesystem::u8path(ctx.user_dir_utf8) / "suzu_appearance.json";
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::filesystem::path tmp = p;
    tmp += ".tmp";
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      if (!out) {
        out_status = SUZU_E_IO;
        out_result_json = "{\"error\":\"写入外观配置文件失败\"}";
        return;
      }
      out << payload_json;
    }
    std::filesystem::rename(tmp, p, ec);
    if (ec) {
      std::filesystem::remove(p, ec);
      ec.clear();
      std::filesystem::rename(tmp, p, ec);
    }
    if (ec) {
      out_status = SUZU_E_IO;
      out_result_json = "{\"error\":\"原子替换外观配置文件失败\"}";
      return;
    }
    out_result_json = "{\"saved\":true}";
    return;
  }

  if (api_ == nullptr) {
    out_status = SUZU_E_NOT_READY;
    out_result_json = "{\"error\":\"输入核心尚未就绪\"}";
    return;
  }

  if (action == "settings.describe") {
    if (!api_->settings_describe_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api_->settings_describe_json(&j));
    if (j) out_result_json = TakeCoreString(api_->string_free, j);
    return;
  }

  if (action == "settings.read") {
    if (!api_->settings_read_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    char* j = nullptr;
    out_status = static_cast<uint32_t>(
        api_->settings_read_json(ctx.user_dir_utf8.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api_->string_free, j);
    return;
  }

  if (action == "settings.write") {
    if (!ctx.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"当前会话为只读实例，无法修改设置\"}";
      return;
    }
    if (!api_->settings_write_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    char* errs = nullptr;
    out_status = static_cast<uint32_t>(api_->settings_write_json(
        ctx.user_dir_utf8.c_str(), payload_json.c_str(), &errs));
    if (errs) {
      out_result_json = TakeCoreString(api_->string_free, errs);
    } else if (out_status == SUZU_OK) {
      out_result_json = "{\"saved\":true}";
    }
    return;
  }

  if (action == "core.deploy") {
    if (core_ == nullptr || !api_->deploy) {
      out_status = SUZU_E_NOT_READY;
      return;
    }
    out_status = static_cast<uint32_t>(api_->deploy(core_, true));
    out_result_json = "{\"started\":true}";
    return;
  }

  if (action == "core.sync") {
    if (core_ == nullptr || !api_->sync_user_data) {
      out_status = SUZU_E_NOT_READY;
      return;
    }
    out_status = static_cast<uint32_t>(api_->sync_user_data(core_));
    out_result_json = "{\"started\":true}";
    return;
  }

  if (action == "ai.set_enabled") {
    if (core_ == nullptr || !api_->ai_set_enabled) {
      out_status = SUZU_E_NOT_READY;
      return;
    }
    bool enabled = true;
    if (!ExtractJsonBoolField(payload_json, "enabled", enabled)) {
      out_status = SUZU_E_INVALID_ARGUMENT;
      out_result_json = "{\"error\":\"missing enabled bool\"}";
      return;
    }
    out_status = static_cast<uint32_t>(api_->ai_set_enabled(core_, enabled));
    out_result_json = enabled ? "{\"enabled\":true}" : "{\"enabled\":false}";
    return;
  }

  if (action == "ai.reset_breaker") {
    if (core_ == nullptr || !api_->ai_reset_breaker) {
      out_status = SUZU_E_NOT_READY;
      return;
    }
    out_status = static_cast<uint32_t>(api_->ai_reset_breaker(core_));
    out_result_json = "{\"reset\":true}";
    return;
  }

  if (action == "models.list") {
    if (!api_->models_catalog_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api_->models_catalog_json(
        ctx.catalog_path_utf8.c_str(), ctx.models_dir_utf8.c_str(),
        ctx.user_dir_utf8.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api_->string_free, j);
    return;
  }

  if (action == "models.install_staged") {
    if (!ctx.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许安装模型\"}";
      return;
    }
    if (!api_->models_install_staged) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    std::string model_id, staged_model, staged_vocab;
    ExtractJsonStringField(payload_json, "model_id", model_id);
    ExtractJsonStringField(payload_json, "staged_model_path", staged_model);
    ExtractJsonStringField(payload_json, "staged_vocab_path", staged_vocab);
    char* err = nullptr;
    out_status = static_cast<uint32_t>(api_->models_install_staged(
        ctx.catalog_path_utf8.c_str(), model_id.c_str(), staged_model.c_str(),
        staged_vocab.c_str(), ctx.models_dir_utf8.c_str(),
        ctx.user_dir_utf8.c_str(), &err));
    if (err) {
      out_result_json = TakeCoreString(api_->string_free, err);
    } else if (out_status == SUZU_OK) {
      out_result_json = "{\"installed\":true}";
    }
    return;
  }

  if (action == "models.activate") {
    if (!ctx.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许切换模型\"}";
      return;
    }
    if (!api_->models_activate) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    std::string model_id;
    ExtractJsonStringField(payload_json, "model_id", model_id);
    char* err = nullptr;
    out_status = static_cast<uint32_t>(api_->models_activate(
        ctx.catalog_path_utf8.c_str(), model_id.c_str(),
        ctx.models_dir_utf8.c_str(), ctx.user_dir_utf8.c_str(), &err));
    if (err) {
      out_result_json = TakeCoreString(api_->string_free, err);
    } else if (out_status == SUZU_OK) {
      out_result_json = "{\"activated\":true}";
    }
    return;
  }

  if (action == "migration.preview") {
    if (!api_->migration_preview_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    std::string src_dir;
    ExtractJsonStringField(payload_json, "source_dir", src_dir);
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api_->migration_preview_json(
        src_dir.c_str(), ctx.user_dir_utf8.c_str(),
        ctx.models_dir_utf8.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api_->string_free, j);
    return;
  }

  if (action == "migration.execute") {
    if (!ctx.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许执行迁移\"}";
      return;
    }
    if (!api_->migration_execute_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    std::string src_dir;
    ExtractJsonStringField(payload_json, "source_dir", src_dir);
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api_->migration_execute_json(
        src_dir.c_str(), ctx.user_dir_utf8.c_str(),
        ctx.models_dir_utf8.c_str(), ctx.staging_dir_utf8.c_str(),
        payload_json.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api_->string_free, j);
    return;
  }

  out_status = SUZU_E_NOT_FOUND;
  out_result_json = "{\"error\":\"unknown control action\"}";
}

}  // namespace suzu::win::server
