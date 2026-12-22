#include "control_dispatcher.h"

#include <string>
#include <utility>
#include <vector>

#include "util/json_lite.h"

namespace suzu::win::server {

namespace {

using JsonKV = std::vector<std::pair<std::string, suzu::input::json::Value>>;

const suzu::input::json::Value* FindField(const JsonKV& kv,
                                          const std::string& key) {
  for (const auto& item : kv) {
    if (item.first == key) return &item.second;
  }
  return nullptr;
}

std::string GetStringField(const JsonKV& kv, const std::string& key) {
  const auto* v = FindField(kv, key);
  return (v && v->kind == suzu::input::json::Value::String) ? v->str : "";
}

std::string TakeCoreString(decltype(&suzu_string_free) free_fn, char* s) {
  if (!s) return {};
  std::string out(s);
  if (free_fn) free_fn(s);
  return out;
}

}  // namespace

bool ControlDispatcher::DispatchMaintenanceOnQueue(
    const std::string& action,
    const std::string& payload_json,
    uint32_t& out_status,
    std::string& out_result_json) const {
  SuzuCore* core = bridge_.raw_core();
  const auto* api = bridge_.management_api();

  if (action == "core.rebuild_index") {
    if (!ctx_.is_writer) { out_status = SUZU_E_NOT_READY; return true; }
    if (core == nullptr || !api->rebuild_index) { out_status = SUZU_E_NOT_READY; return true; }
    out_status = static_cast<uint32_t>(api->rebuild_index(core));
    if (out_status == SUZU_OK) out_result_json = "{\"started\":true}";
    return true;
  }

  if (action == "core.deploy") {
    if (core == nullptr || !api->deploy) { out_status = SUZU_E_NOT_READY; return true; }
    out_status = static_cast<uint32_t>(api->deploy(core, true));
    out_result_json = "{\"started\":true}";
    return true;
  }

  if (action == "core.sync") {
    if (core == nullptr || !api->sync_user_data) { out_status = SUZU_E_NOT_READY; return true; }
    out_status = static_cast<uint32_t>(api->sync_user_data(core));
    out_result_json = "{\"started\":true}";
    return true;
  }

  if (action == "ai.set_enabled") {
    if (core == nullptr || !api->ai_set_enabled) { out_status = SUZU_E_NOT_READY; return true; }
    JsonKV kv;
    std::string perr;
    if (!suzu::input::json::parse_flat_object(payload_json, &kv, &perr)) {
      out_status = SUZU_E_INVALID_ARGUMENT;
      out_result_json = "{\"error\":\"invalid json\"}";
      return true;
    }
    const auto* v = FindField(kv, "enabled");
    if (!v || v->kind != suzu::input::json::Value::Bool) {
      out_status = SUZU_E_INVALID_ARGUMENT;
      out_result_json = "{\"error\":\"missing enabled bool\"}";
      return true;
    }
    out_status = static_cast<uint32_t>(api->ai_set_enabled(core, v->b));
    out_result_json = v->b ? "{\"enabled\":true}" : "{\"enabled\":false}";
    return true;
  }

  if (action == "ai.reset_breaker") {
    if (core == nullptr || !api->ai_reset_breaker) { out_status = SUZU_E_NOT_READY; return true; }
    out_status = static_cast<uint32_t>(api->ai_reset_breaker(core));
    out_result_json = "{\"reset\":true}";
    return true;
  }

  if (action == "models.activate") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许切换模型\"}";
      return true;
    }
    if (!api->models_activate) { out_status = SUZU_E_NOT_IMPLEMENTED; return true; }
    JsonKV kv;
    std::string perr;
    if (!suzu::input::json::parse_flat_object(payload_json, &kv, &perr)) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"请求 JSON 格式无效\"}";
      return true;
    }
    const std::string model_id = GetStringField(kv, "model_id");
    char* err = nullptr;
    out_status = static_cast<uint32_t>(api->models_activate(
        ctx_.catalog_path_utf8.c_str(), model_id.c_str(),
        ctx_.models_dir_utf8.c_str(), ctx_.user_dir_utf8.c_str(), &err));
    if (err) {
      out_result_json = TakeCoreString(api->string_free, err);
    } else if (out_status == SUZU_OK) {
      out_result_json = "{\"activated\":true}";
    }
    return true;
  }

  // 删除已下载的模型（模型管理）。和 models.activate 同在核心队列上，免得与切换、加载交错；
  // 正在使用的模型由核心拒绝。
  if (action == "models.remove") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许删除模型\"}";
      return true;
    }
    if (!api->models_remove) { out_status = SUZU_E_NOT_IMPLEMENTED; return true; }
    JsonKV kv;
    std::string perr;
    if (!suzu::input::json::parse_flat_object(payload_json, &kv, &perr)) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"请求 JSON 格式无效\"}";
      return true;
    }
    const std::string model_id = GetStringField(kv, "model_id");
    char* err = nullptr;
    out_status = static_cast<uint32_t>(api->models_remove(
        ctx_.catalog_path_utf8.c_str(), model_id.c_str(),
        ctx_.models_dir_utf8.c_str(), ctx_.user_dir_utf8.c_str(), &err));
    if (err) {
      out_result_json = TakeCoreString(api->string_free, err);
    } else if (out_status == SUZU_OK) {
      out_result_json = "{\"removed\":true}";
    }
    return true;
  }

  return false;
}

}  // namespace suzu::win::server
