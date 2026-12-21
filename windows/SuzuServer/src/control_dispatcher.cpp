#include "control_dispatcher.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "appearance_store.h"
#include "device_sync.h"
#include "logic/shuangpin_schemes.h"
#include "skin_store.h"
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

double GetNumberField(const JsonKV& kv, const std::string& key, double def) {
  const auto* v = FindField(kv, key);
  return (v && v->kind == suzu::input::json::Value::Number) ? v->num : def;
}

std::string TakeCoreString(decltype(&suzu_string_free) free_fn, char* s) {
  if (!s) return {};
  std::string out(s);
  if (free_fn) free_fn(s);
  return out;
}

// 当前生效的双拼方案（suzu_shuangpin/scheme 的取值，0 是全拼）；不知道时返回 -1。
// 读 rime_ice.schema 里的编译标记 suzu_shuangpin/compiled：
// 1. config_open("rime_ice") 读的是 rime_ice.yaml，不是编译后的方案文件，必须用 "rime_ice.schema"；
// 2. suzu_shuangpin/scheme 是标量，会被 runtime_overrides 返回成设置值而不是已部署值；
//    suzu_shuangpin/compiled 是列表，会被覆盖层忽略，读到的一定是已部署值。
int ActiveShuangpin(SuzuCore* core,
                    const suzu::win::server::CoreBridge::ManagementApi* api) {
  if (core == nullptr || api == nullptr || api->config_get_json == nullptr) return -1;
  char* j = nullptr;
  if (api->config_get_json(core, "rime_ice.schema", "schema/schema_id", &j) != SUZU_OK) return -1;
  TakeCoreString(api->string_free, j);
  j = nullptr;
  const SuzuStatus st = api->config_get_json(core, "rime_ice.schema",
                                             suzu::logic::shuangpin::kCompiledKey, &j);
  if (st == SUZU_E_NOT_FOUND) return 0;   // 已部署方案里没有双拼编译标记：全拼
  if (st != SUZU_OK || j == nullptr) return -1;
  const std::string v = TakeCoreString(api->string_free, j);
  // suzu_shuangpin/compiled 是 JSON 字符串数组（如 ["flypy"]），取第一个字符串元素与 kSchemes 比对
  const size_t lb = v.find('[');
  const size_t q1 = (lb == std::string::npos) ? std::string::npos : v.find('"', lb + 1);
  if (q1 == std::string::npos) return 0;
  const size_t q2 = v.find('"', q1 + 1);
  if (q2 == std::string::npos) return 0;
  const std::string_view id(v.data() + q1 + 1, q2 - q1 - 1);
  for (size_t i = 0; i < suzu::logic::shuangpin::kSchemeCount; ++i) {
    if (id == suzu::logic::shuangpin::kSchemes[i].id) {
      return static_cast<int>(i + 1);
    }
  }
  return 0;
}

}  // namespace

bool ControlDispatcher::IsOffQueueAction(const std::string& action) noexcept {
  return action == "appearance.read" || action == "appearance.write" ||
         action.rfind("skin.", 0) == 0 ||
         action == "models.list" || action == "models.install_staged" ||
         action == "migration.preview" || action == "migration.execute" ||
         action.rfind("dicts.", 0) == 0 || action.rfind("pleroma.", 0) == 0 ||
         action.rfind("user_dict.deleted.", 0) == 0 || action.rfind("sync.", 0) == 0;
}

void ControlDispatcher::TriggerSyncUserData() const {
  const auto* api = bridge_.management_api();
  SuzuCore* core = bridge_.raw_core();
  if (core != nullptr && api != nullptr && api->sync_user_data != nullptr) {
    (void)api->sync_user_data(core);
  }
}

void ControlDispatcher::TriggerDeployAsync() const {
  const auto* api = bridge_.management_api();
  SuzuCore* core = bridge_.raw_core();
  if (core != nullptr && api != nullptr && api->deploy != nullptr) {
    (void)api->deploy(core, false);
  }
}

void ControlDispatcher::DispatchOffQueue(const std::string& action,
                                         const std::string& payload_json,
                                         uint32_t& out_status,
                                         std::string& out_result_json,
                                         bool& out_request_sync,
                                         bool& out_request_deploy) const {
  out_status = SUZU_OK;
  out_result_json = "{}";
  out_request_sync = false;
  out_request_deploy = false;

  if (action == "appearance.read") {
    // 不拿锁：写入是写临时文件再改名，读到的总是完整的一份。以前拿 write_io_mu_，
    // 导入词库、安装模型期间打开外观页要等满 5 秒才失败。
    out_result_json = ReadAppearanceJson(ctx_.user_dir_utf8);
    return;
  }

  if (action == "appearance.write") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"当前会话为只读实例，无法写入外观设置\"}";
      return;
    }
    // 外观单独一把锁，不和导入词库、安装模型这类长操作共用 write_io_mu_
    std::lock_guard<std::mutex> write_lock(appearance_mu_);
    const std::string prev_json = ReadAppearanceJson(ctx_.user_dir_utf8);
    out_status = WriteAppearanceJson(ctx_.user_dir_utf8, payload_json, out_result_json);
    if (out_status == SUZU_OK) {
      JsonKV prev_kv, next_kv;
      std::string err1, err2;
      int prev_ps = 5, next_ps = 5;
      if (suzu::input::json::parse_flat_object(prev_json, &prev_kv, &err1)) {
        if (const auto* v = FindField(prev_kv, "page_size");
            v && v->kind == suzu::input::json::Value::Number) {
          prev_ps = static_cast<int>(v->num);
        }
      }
      const std::string next_json = ReadAppearanceJson(ctx_.user_dir_utf8);
      if (suzu::input::json::parse_flat_object(next_json, &next_kv, &err2)) {
        if (const auto* v = FindField(next_kv, "page_size");
            v && v->kind == suzu::input::json::Value::Number) {
          next_ps = static_cast<int>(v->num);
        }
      }
      if (next_ps != prev_ps) {
        out_request_deploy = true;
      }
    }
    return;
  }

  if (action.rfind("skin.", 0) == 0) {
    DispatchSkin(action, payload_json, out_status, out_result_json);
    return;
  }

  const auto* api = bridge_.management_api();
  if (api == nullptr) {
    out_status = SUZU_E_NOT_READY;
    out_result_json = "{\"error\":\"输入核心尚未就绪\"}";
    return;
  }

  if (action == "models.list") {
    if (!api->models_catalog_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api->models_catalog_json(
        ctx_.catalog_path_utf8.c_str(), ctx_.models_dir_utf8.c_str(),
        ctx_.user_dir_utf8.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api->string_free, j);
    return;
  }

  JsonKV kv;
  std::string perr;
  if (!suzu::input::json::parse_flat_object(payload_json, &kv, &perr)) {
    out_status = SUZU_E_VALIDATION;
    out_result_json = "{\"error\":\"请求 JSON 格式无效\"}";
    return;
  }

  // ---- 设备同步（ime-201）。配对、同步都在核心的后台线程上进行，这里只发起、读状态
  if (action.rfind("sync.", 0) == 0) {
    if (!ctx_.is_writer || device_sync_ == nullptr) {
      out_status = SUZU_E_NOT_READY;
      out_result_json = "{\"error\":\"当前会话为只读实例，不能使用设备同步\"}";
      return;
    }
    device_sync_->Handle(action, kv, out_status, out_result_json);
    return;
  }

  if (action == "models.install_staged") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许安装模型\"}";
      return;
    }
    if (!api->models_install_staged) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    std::lock_guard<std::mutex> write_lock(write_io_mu_);
    const std::string model_id = GetStringField(kv, "model_id");
    const std::string staged_model = GetStringField(kv, "staged_model_path");
    const std::string staged_vocab = GetStringField(kv, "staged_vocab_path");
    char* err = nullptr;
    out_status = static_cast<uint32_t>(api->models_install_staged(
        ctx_.catalog_path_utf8.c_str(), model_id.c_str(), staged_model.c_str(),
        staged_vocab.c_str(), ctx_.models_dir_utf8.c_str(),
        ctx_.user_dir_utf8.c_str(), &err));
    if (err) {
      out_result_json = TakeCoreString(api->string_free, err);
    } else if (out_status == SUZU_OK) {
      out_result_json = "{\"installed\":true}";
    }
    return;
  }

  // ---- 用户导入词库（ime-151）。不需要核心实例；解析大文件要一两秒，所以不进 CoreQueue。
  // 改动类调用成功后请求部署：输入核心部署时装上新词库，验证通过才切换，失败保留上一份。
  if (action.rfind("dicts.", 0) == 0) {
    DispatchDicts(action, kv, out_status, out_result_json, out_request_deploy);
    return;
  }

  // ---- 用户词库误删词查询与恢复（ime-199）。大词库查询不进 CoreQueue，避免阻塞输入；
  // 核心内部用 rime_mu 串行化词库访问，搜索与分页在锁外完成。
  if (action == "user_dict.deleted.list") {
    SuzuCore* core = bridge_.raw_core();
    if (core == nullptr) {
      out_status = SUZU_E_NOT_READY;
      out_result_json = "{\"error\":\"输入核心尚未就绪\"}";
      return;
    }
    if (!api->deleted_words_list_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      out_result_json = "{\"error\":\"输入核心版本太旧，不支持恢复已删除词条\"}";
      return;
    }
    const std::string query = GetStringField(kv, "query");
    const int32_t offset = static_cast<int32_t>(GetNumberField(kv, "offset", 0));
    const int32_t limit = static_cast<int32_t>(GetNumberField(kv, "limit", 200));
    char* j = nullptr;
    out_status = static_cast<uint32_t>(
        api->deleted_words_list_json(core, query.c_str(), offset, limit, &j));
    if (j) {
      out_result_json = TakeCoreString(api->string_free, j);
      if (!ctx_.is_writer && out_status == SUZU_OK) {
        // 只读实例不能恢复：顶层、各词库和各词条的 readonly 一律标为 true
        static const std::string kFalse = "\"readonly\":false";
        static const std::string kTrue = "\"readonly\":true";
        for (size_t pos = out_result_json.find(kFalse); pos != std::string::npos;
             pos = out_result_json.find(kFalse, pos + kTrue.size())) {
          out_result_json.replace(pos, kFalse.size(), kTrue);
        }
      }
    } else if (out_status == SUZU_E_NOT_READY) {
      out_result_json = "{\"error\":\"正在部署或同步词库，请稍后重试\"}";
    }
    return;
  }

  if (action == "user_dict.deleted.restore") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_IO;
      out_result_json = "{\"restored\":false,\"readonly\":true,\"error\":\"当前会话为只读实例，无法恢复词条\"}";
      return;
    }
    SuzuCore* core = bridge_.raw_core();
    if (core == nullptr) {
      out_status = SUZU_E_NOT_READY;
      out_result_json = "{\"restored\":false,\"readonly\":false,\"error\":\"输入核心尚未就绪\"}";
      return;
    }
    if (!api->deleted_word_restore_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      out_result_json = "{\"restored\":false,\"readonly\":false,\"error\":\"输入核心版本太旧，不支持恢复已删除词条\"}";
      return;
    }
    const std::string dict = GetStringField(kv, "dict");
    std::string raw_code = GetStringField(kv, "raw_code");
    if (raw_code.empty()) raw_code = GetStringField(kv, "code");
    const std::string text = GetStringField(kv, "text");
    char* j = nullptr;
    out_status = static_cast<uint32_t>(
        api->deleted_word_restore_json(core, dict.c_str(), raw_code.c_str(), text.c_str(), &j));
    if (j) {
      out_result_json = TakeCoreString(api->string_free, j);
    } else if (out_status == SUZU_E_NOT_READY) {
      out_result_json = "{\"restored\":false,\"readonly\":false,\"error\":\"正在部署或同步词库，请稍后重试\"}";
    }
    return;
  }

  // ---- 模型库与 Syzygy 组合推理（Pleroma）。不需要核心实例，只读写用户目录里的
  // suzu_pleroma.yaml；输入核心每次按键检查这份文件，改了就热更新，不用部署。
  if (action.rfind("pleroma.", 0) == 0) {
    DispatchPleroma(action, kv, out_status, out_result_json);
    return;
  }

  if (action == "migration.preview") {
    if (!api->migration_preview_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    const std::string src_dir = GetStringField(kv, "source_dir");
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api->migration_preview_json(
        src_dir.c_str(), ctx_.user_dir_utf8.c_str(),
        ctx_.models_dir_utf8.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api->string_free, j);
    return;
  }

  if (action == "migration.execute") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许执行迁移\"}";
      return;
    }
    if (!api->migration_execute_json) {
      out_status = SUZU_E_NOT_IMPLEMENTED;
      return;
    }
    std::lock_guard<std::mutex> write_lock(write_io_mu_);
    const std::string src_dir = GetStringField(kv, "source_dir");
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api->migration_execute_json(
        src_dir.c_str(), ctx_.user_dir_utf8.c_str(),
        ctx_.models_dir_utf8.c_str(), ctx_.staging_dir_utf8.c_str(),
        payload_json.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api->string_free, j);
    if (out_status == SUZU_OK) out_request_sync = true;
    return;
  }

  out_status = SUZU_E_NOT_FOUND;
  out_result_json = "{\"error\":\"unknown off-queue control action\"}";
}

void ControlDispatcher::DispatchSkin(const std::string& action,
                                     const std::string& payload_json,
                                     uint32_t& out_status,
                                     std::string& out_result_json) const {
  if (action != "skin.slices" && !ctx_.is_writer) {
    out_status = SUZU_E_VALIDATION;
    out_result_json = "{\"error\":\"当前会话为只读实例，无法修改外观图片\"}";
    return;
  }
  if (action == "skin.import") {
    SkinCoreFns fns;
    if (const auto* api = bridge_.management_api()) {
      fns.process = api->skin_process;
      fns.free_image = api->skin_image_free;
    }
    out_status = ImportSkin(ctx_.user_dir_utf8, payload_json, fns, out_result_json);
    return;
  }
  if (action == "skin.normalize") {
    SkinCoreFns fns;
    if (const auto* api = bridge_.management_api()) {
      fns.process = api->skin_process;
      fns.free_image = api->skin_image_free;
    }
    out_status = NormalizeSkin(ctx_.user_dir_utf8, payload_json, fns, out_result_json);
    return;
  }
  if (action == "skin.slices") {
    out_status = ReadSkinSlices(ctx_.user_dir_utf8, payload_json, out_result_json);
    return;
  }
  if (action == "skin.remove") {
    out_status = RemoveSkins(ctx_.user_dir_utf8, payload_json, out_result_json);
    return;
  }
  out_status = SUZU_E_NOT_FOUND;
  out_result_json = "{\"error\":\"unknown skin action\"}";
}

void ControlDispatcher::DispatchDicts(const std::string& action,
                                      const JsonKVList& kv,
                                      uint32_t& out_status,
                                      std::string& out_result_json,
                                      bool& out_request_deploy) const {
  const auto* api = bridge_.management_api();
  const char* user = ctx_.user_dir_utf8.c_str();
  const char* shared = ctx_.shared_dir_utf8.c_str();
  char* j = nullptr;
  auto finish = [&](SuzuStatus st, bool mutating) {
    out_status = static_cast<uint32_t>(st);
    out_result_json = j ? TakeCoreString(api->string_free, j) : "{}";
    if (mutating && st == SUZU_OK) out_request_deploy = true;
  };
  auto not_implemented = [&]() {
    out_status = SUZU_E_NOT_IMPLEMENTED;
    out_result_json = "{\"error\":\"输入核心版本太旧，不支持导入词库\"}";
  };
  const bool mutating = action == "dicts.commit" || action == "dicts.update" ||
                        action == "dicts.set_reading" || action == "dicts.pack_install";
  if (mutating && !ctx_.is_writer) {
    out_status = SUZU_E_VALIDATION;
    out_result_json = "{\"error\":\"当前会话为只读实例，无法修改词库\"}";
    return;
  }

  if (action == "dicts.catalog") {
    // 名录（dicts.json）随安装包放在共享目录，与安卓、Mac 共用一份
    std::ifstream f(std::filesystem::u8path(ctx_.shared_dir_utf8) / "dicts.json",
                    std::ios::binary);
    if (!f) {
      out_result_json = "{\"addons\":[]}";
      return;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    out_result_json = ss.str();
    return;
  }
  if (action == "dicts.pack_status") {
    if (!api->dict_pack_status_json) return not_implemented();
    finish(api->dict_pack_status_json(user, shared, &j), false);
    return;
  }
  if (action == "dicts.list") {
    if (!api->dicts_list_json) return not_implemented();
    finish(api->dicts_list_json(user, &j), false);
    return;
  }
  if (action == "dicts.preview") {
    if (!api->dicts_preview_json) return not_implemented();
    const std::string path = GetStringField(kv, "path");
    finish(api->dicts_preview_json(user, shared, path.c_str(), &j), false);
    return;
  }
  if (action == "dicts.entries") {
    if (!api->dicts_entries_json) return not_implemented();
    const std::string scope = GetStringField(kv, "scope");
    std::string filter = GetStringField(kv, "filter");
    if (filter.empty()) filter = "all";
    const std::string query = GetStringField(kv, "query");
    const auto offset = static_cast<int32_t>(GetNumberField(kv, "offset", 0));
    const auto limit = static_cast<int32_t>(GetNumberField(kv, "limit", 100));
    finish(api->dicts_entries_json(user, scope.c_str(), filter.c_str(),
                                   query.c_str(), offset, limit, &j),
           false);
    return;
  }

  std::lock_guard<std::mutex> write_lock(write_io_mu_);
  if (action == "dicts.commit") {
    if (!api->dicts_commit_json) return not_implemented();
    const std::string token = GetStringField(kv, "token");
    const std::string options = GetStringField(kv, "options");
    finish(api->dicts_commit_json(user, shared, token.c_str(),
                                  options.empty() ? "{}" : options.c_str(), &j),
           true);
    return;
  }
  if (action == "dicts.update") {
    if (!api->dicts_update_json) return not_implemented();
    const std::string id = GetStringField(kv, "id");
    const std::string changes = GetStringField(kv, "changes");
    finish(api->dicts_update_json(user, shared, id.c_str(),
                                  changes.empty() ? "{}" : changes.c_str(), &j),
           true);
    return;
  }
  if (action == "dicts.pack_install") {
    // 设置程序下载、校验并解压好的词库包目录；内容由核心再校验一遍，换进用户目录后请求部署
    if (!api->dict_pack_install_json) return not_implemented();
    const std::string dir = GetStringField(kv, "dir");
    finish(api->dict_pack_install_json(user, shared, dir.c_str(), &j), true);
    return;
  }
  if (action == "dicts.set_reading") {
    if (!api->dicts_set_reading_json) return not_implemented();
    const std::string scope = GetStringField(kv, "scope");
    const std::string word = GetStringField(kv, "word");
    const std::string old_reading = GetStringField(kv, "old_reading");
    const std::string new_reading = GetStringField(kv, "new_reading");
    // 不重新合并、不部署：校对完一批后由设置程序调 dicts.update（changes 为 {}）合并一次
    finish(api->dicts_set_reading_json(user, shared, scope.c_str(), word.c_str(),
                                       old_reading.c_str(), new_reading.c_str(),
                                       &j),
           false);
    return;
  }
  out_status = SUZU_E_NOT_FOUND;
  out_result_json = "{\"error\":\"unknown dicts action\"}";
}

void ControlDispatcher::DispatchPleroma(const std::string& action,
                                        const JsonKVList& kv,
                                        uint32_t& out_status,
                                        std::string& out_result_json) const {
  const auto* api = bridge_.management_api();
  const char* user = ctx_.user_dir_utf8.c_str();
  // 随包名录 share\pleroma.json 与“模型”页的下载目录：模型库复用已下载的同一文件
  const char* catalog = ctx_.pleroma_catalog_path_utf8.c_str();
  const char* models = ctx_.models_dir_utf8.c_str();
  char* j = nullptr;
  auto not_implemented = [&]() {
    out_status = SUZU_E_NOT_IMPLEMENTED;
    out_result_json = "{\"error\":\"输入核心版本太旧，不支持组合推理\"}";
  };
  if (action == "pleroma.library") {
    if (api->pleroma_library_json_ex) {
      out_status = static_cast<uint32_t>(api->pleroma_library_json_ex(user, catalog, models, &j));
    } else {
      if (!api->pleroma_library_json) return not_implemented();
      out_status = static_cast<uint32_t>(api->pleroma_library_json(user, &j));
    }
    out_result_json = j ? TakeCoreString(api->string_free, j) : "{}";
    return;
  }
  if (action == "pleroma.read") {
    if (api->pleroma_read_json_ex) {
      out_status = static_cast<uint32_t>(api->pleroma_read_json_ex(user, catalog, models, &j));
    } else {
      if (!api->pleroma_read_json) return not_implemented();
      out_status = static_cast<uint32_t>(api->pleroma_read_json(user, &j));
    }
    out_result_json = j ? TakeCoreString(api->string_free, j) : "{}";
    return;
  }
  if (action == "pleroma.write") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"当前会话为只读实例，无法修改模型设置\"}";
      return;
    }
    if (!api->pleroma_write_json_ex && !api->pleroma_write_json) return not_implemented();
    // changes 是 JSON 字符串（控制通道的请求只支持一层键值）
    const std::string changes = GetStringField(kv, "changes");
    std::lock_guard<std::mutex> write_lock(write_io_mu_);
    out_status = static_cast<uint32_t>(
        api->pleroma_write_json_ex
            ? api->pleroma_write_json_ex(user, catalog, models, changes.empty() ? "{}" : changes.c_str(), &j)
            : api->pleroma_write_json(user, changes.empty() ? "{}" : changes.c_str(), &j));
    // 校验失败时 j 是 {"键": "原因"}
    out_result_json = j ? TakeCoreString(api->string_free, j) : "{}";
    return;
  }
  if (action == "pleroma.remove") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"当前会话为只读实例，无法删除模型\"}";
      return;
    }
    if (!api->pleroma_remove_json_ex && !api->pleroma_remove_json) return not_implemented();
    const std::string id = GetStringField(kv, "id");
    std::lock_guard<std::mutex> write_lock(write_io_mu_);
    out_status = static_cast<uint32_t>(
        api->pleroma_remove_json_ex ? api->pleroma_remove_json_ex(user, catalog, models, id.c_str(), &j)
                                    : api->pleroma_remove_json(user, id.c_str(), &j));
    // 失败时 j 是 {"_": "原因"}
    out_result_json = j ? TakeCoreString(api->string_free, j) : "{}";
    return;
  }
  out_status = SUZU_E_NOT_FOUND;
  out_result_json = "{\"error\":\"unknown pleroma action\"}";
}

void ControlDispatcher::DispatchOnQueue(const std::string& action,
                                        const std::string& payload_json,
                                        uint32_t& out_status,
                                        std::string& out_result_json) const {
  out_status = SUZU_OK;
  out_result_json = "{}";

  const auto* api = bridge_.management_api();
  SuzuCore* core = bridge_.raw_core();

  if (action == "status.get") {
    int deploy_st = -1;
    bool maintaining = false;
    SuzuAiStatus ai{};
    SUZU_STRUCT_INIT(SuzuAiStatus, ai);
    bool has_ai_status = false;
    std::string diag_json = "{}";
    int active_shuangpin = -1;

    if (core != nullptr && api != nullptr) {
      if (api->deploy_state) {
        deploy_st = static_cast<int>(api->deploy_state(core));
      }
      active_shuangpin = ActiveShuangpin(core, api);
      if (api->is_maintaining) {
        maintaining = api->is_maintaining(core);
      }
      if (api->ai_get_status && api->ai_get_status(core, &ai) == SUZU_OK) {
        has_ai_status = true;
      }
      if (api->diagnostics_json) {
        char* d = nullptr;
        if (api->diagnostics_json(core, &d) == SUZU_OK && d != nullptr) {
          diag_json = TakeCoreString(api->string_free, d);
        }
      }
    }

    std::ostringstream oss;
    oss << "{"
        << "\"instance_id\":" << suzu::input::json::quote(ctx_.instance_id)
        << ",\"role\":" << suzu::input::json::quote(ctx_.is_writer ? "writer" : "readonly")
        << ",\"core_ready\":" << (bridge_.IsReady() ? "true" : "false")
        << ",\"deploy_state\":" << deploy_st
        << ",\"active_shuangpin\":" << active_shuangpin
        << ",\"maintenance\":" << (maintaining ? "true" : "false")
        << ",\"ai_state\":" << (has_ai_status ? ai.state : 0)
        << ",\"trip_reason\":" << (has_ai_status ? ai.trip_reason : 0)
        << ",\"consecutive_crashes\":" << (has_ai_status ? ai.consecutive_crashes : 0u)
        << ",\"consecutive_timeouts\":" << (has_ai_status ? ai.consecutive_timeouts : 0u)
        << ",\"shared_dir\":" << suzu::input::json::quote(ctx_.shared_dir_utf8)
        << ",\"user_dir\":" << suzu::input::json::quote(ctx_.user_dir_utf8)
        << ",\"models_dir\":" << suzu::input::json::quote(ctx_.models_dir_utf8)
        << ",\"logs_dir\":" << suzu::input::json::quote(ctx_.logs_dir_utf8)
        << ",\"diagnostics\":" << (diag_json.empty() ? "{}" : diag_json)
        << "}";
    out_result_json = oss.str();
    return;
  }

  if (action == "appearance.read") {
    out_result_json = ReadAppearanceJson(ctx_.user_dir_utf8);
    return;
  }

  if (action == "appearance.write") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"当前会话为只读实例，无法写入外观设置\"}";
      return;
    }
    const std::string prev_json = ReadAppearanceJson(ctx_.user_dir_utf8);
    out_status = WriteAppearanceJson(ctx_.user_dir_utf8, payload_json, out_result_json);
    if (out_status == SUZU_OK && core != nullptr && api != nullptr &&
        api->deploy != nullptr) {
      JsonKV prev_kv, next_kv;
      std::string err1, err2;
      int prev_ps = 5, next_ps = 5;
      if (suzu::input::json::parse_flat_object(prev_json, &prev_kv, &err1)) {
        if (const auto* v = FindField(prev_kv, "page_size");
            v && v->kind == suzu::input::json::Value::Number) {
          prev_ps = static_cast<int>(v->num);
        }
      }
      const std::string next_json = ReadAppearanceJson(ctx_.user_dir_utf8);
      if (suzu::input::json::parse_flat_object(next_json, &next_kv, &err2)) {
        if (const auto* v = FindField(next_kv, "page_size");
            v && v->kind == suzu::input::json::Value::Number) {
          next_ps = static_cast<int>(v->num);
        }
      }
      if (next_ps != prev_ps) {
        (void)api->deploy(core, false);
      }
    }
    return;
  }

  if (action.rfind("skin.", 0) == 0) {
    DispatchSkin(action, payload_json, out_status, out_result_json);
    return;
  }

  if (api == nullptr) {
    out_status = SUZU_E_NOT_READY;
    out_result_json = "{\"error\":\"输入核心尚未就绪\"}";
    return;
  }

  if (action == "settings.describe") {
    if (!api->settings_describe_json) { out_status = SUZU_E_NOT_IMPLEMENTED; return; }
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api->settings_describe_json(&j));
    if (j) out_result_json = TakeCoreString(api->string_free, j);
    return;
  }

  if (action == "formula.validate") {
    if (!api->formula_validate_json) { out_status = SUZU_E_NOT_IMPLEMENTED; return; }
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api->formula_validate_json(payload_json.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api->string_free, j);
    return;
  }

  if (action == "settings.read") {
    if (!api->settings_read_json) { out_status = SUZU_E_NOT_IMPLEMENTED; return; }
    char* j = nullptr;
    out_status = static_cast<uint32_t>(api->settings_read_json(ctx_.user_dir_utf8.c_str(), &j));
    if (j) out_result_json = TakeCoreString(api->string_free, j);
    return;
  }

  if (action == "settings.write") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"当前会话为只读实例，无法修改设置\"}";
      return;
    }
    if (!api->settings_write_json) { out_status = SUZU_E_NOT_IMPLEMENTED; return; }
    char* errs = nullptr;
    out_status = static_cast<uint32_t>(api->settings_write_json(
        ctx_.user_dir_utf8.c_str(), payload_json.c_str(), &errs));
    if (errs) {
      out_result_json = TakeCoreString(api->string_free, errs);
    } else if (out_status == SUZU_OK) {
      out_result_json = "{\"saved\":true}";
    }
    if (out_status == SUZU_OK && core != nullptr && api->reload_settings) api->reload_settings(core);
    return;
  }

  if (action == "core.deploy") {
    if (core == nullptr || !api->deploy) { out_status = SUZU_E_NOT_READY; return; }
    out_status = static_cast<uint32_t>(api->deploy(core, true));
    out_result_json = "{\"started\":true}";
    return;
  }

  if (action == "core.sync") {
    if (core == nullptr || !api->sync_user_data) { out_status = SUZU_E_NOT_READY; return; }
    out_status = static_cast<uint32_t>(api->sync_user_data(core));
    out_result_json = "{\"started\":true}";
    return;
  }

  if (action == "ai.set_enabled") {
    if (core == nullptr || !api->ai_set_enabled) { out_status = SUZU_E_NOT_READY; return; }
    JsonKV kv;
    std::string perr;
    if (!suzu::input::json::parse_flat_object(payload_json, &kv, &perr)) {
      out_status = SUZU_E_INVALID_ARGUMENT;
      out_result_json = "{\"error\":\"invalid json\"}";
      return;
    }
    const auto* v = FindField(kv, "enabled");
    if (!v || v->kind != suzu::input::json::Value::Bool) {
      out_status = SUZU_E_INVALID_ARGUMENT;
      out_result_json = "{\"error\":\"missing enabled bool\"}";
      return;
    }
    out_status = static_cast<uint32_t>(api->ai_set_enabled(core, v->b));
    out_result_json = v->b ? "{\"enabled\":true}" : "{\"enabled\":false}";
    return;
  }

  if (action == "ai.reset_breaker") {
    if (core == nullptr || !api->ai_reset_breaker) { out_status = SUZU_E_NOT_READY; return; }
    out_status = static_cast<uint32_t>(api->ai_reset_breaker(core));
    out_result_json = "{\"reset\":true}";
    return;
  }

  if (action == "models.activate") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许切换模型\"}";
      return;
    }
    if (!api->models_activate) { out_status = SUZU_E_NOT_IMPLEMENTED; return; }
    JsonKV kv;
    std::string perr;
    if (!suzu::input::json::parse_flat_object(payload_json, &kv, &perr)) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"请求 JSON 格式无效\"}";
      return;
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
    return;
  }

  // 删除已下载的模型（模型管理）。和 models.activate 同在核心队列上，免得与切换、加载交错；
  // 正在使用的模型由核心拒绝。
  if (action == "models.remove") {
    if (!ctx_.is_writer) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"只读实例不允许删除模型\"}";
      return;
    }
    if (!api->models_remove) { out_status = SUZU_E_NOT_IMPLEMENTED; return; }
    JsonKV kv;
    std::string perr;
    if (!suzu::input::json::parse_flat_object(payload_json, &kv, &perr)) {
      out_status = SUZU_E_VALIDATION;
      out_result_json = "{\"error\":\"请求 JSON 格式无效\"}";
      return;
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
    return;
  }

  out_status = SUZU_E_NOT_FOUND;
  out_result_json = "{\"error\":\"unknown control action\"}";
}

}  // namespace suzu::win::server
