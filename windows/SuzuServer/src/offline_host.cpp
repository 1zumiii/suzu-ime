#include "offline_host.h"

#include <chrono>

namespace suzu::win::server {

namespace {

namespace json = suzu::input::json;

// 每次最多等多久，设置程序没等到会接着再来等。退出时要等控制连接都结束，所以不能太长
constexpr auto kLongestWait = std::chrono::milliseconds(800);

const json::Value* Field(const OfflineHost::JsonKVList& kv, const char* key) {
  for (const auto& e : kv) {
    if (e.first == key) return &e.second;
  }
  return nullptr;
}

std::string Str(const OfflineHost::JsonKVList& kv, const char* key, const char* def = "") {
  const auto* v = Field(kv, key);
  return (v && v->kind == json::Value::String) ? v->str : std::string(def);
}

uint64_t Run(const OfflineHost::JsonKVList& kv) {
  const auto* v = Field(kv, "run");
  return (v && v->kind == json::Value::Number && v->num > 0) ? static_cast<uint64_t>(v->num) : 0;
}

OfflineHost::JsonKVList Parse(const std::string& text) {
  OfflineHost::JsonKVList kv;
  std::string err;
  if (!json::parse_flat_object(text, &kv, &err)) kv.clear();
  return kv;
}

}  // namespace

bool OfflineHost::OnEvent(const std::string& event, const std::string& detail) {
  if (event.rfind("offline_", 0) != 0) return false;
  std::lock_guard<std::mutex> lk(mu_);
  if (event == "offline_step") {
    if (Run(Parse(detail)) != run_) return true;   // 旧任务的结果
    step_ = detail;
    has_step_ = true;
    changed_.notify_all();
  } else if (event == "offline_progress") {
    progress_ = detail;
  }
  return true;
}

void OfflineHost::Interrupt() {
  std::lock_guard<std::mutex> lk(mu_);
  interrupted_ = true;
  changed_.notify_all();
}

void OfflineHost::Handle(const std::string& action, const JsonKVList& kv, const CoreBridge::ManagementApi& api,
                         SuzuSync* sync, uint32_t& out_status, std::string& out_json) {
  out_status = SUZU_OK;
  out_json = "{}";
  if (action == "offline.step") return Wait(Run(kv), out_status, out_json);
  if (!api.offline_begin || !api.offline_advance || !api.offline_end || !api.offline_status_json || !api.offline_create ||
      !api.offline_join || !api.offline_leave || !api.offline_code || !api.offline_set || !api.offline_invite || !api.string_free) {
    out_status = SUZU_E_NOT_IMPLEMENTED;   // 旧核心
    return;
  }
  // 核心给一段文字的接口。key 不为空时包成 {"key":"..."}
  auto text = [&](auto&& call, const char* key = nullptr) {
    char* raw = nullptr;
    out_status = call(&raw);
    if (!raw) return;
    if (out_status == SUZU_OK) out_json = key ? std::string("{\"") + key + "\":" + json::quote(raw) + "}" : std::string(raw);
    api.string_free(raw);
  };

  if (action == "offline.state") {
    text([&](char** o) { return api.offline_status_json(sync, o); });
  } else if (action == "offline.create") {
    out_status = api.offline_create(sync);
  } else if (action == "offline.join") {
    out_status = api.offline_join(sync, Str(kv, "text").c_str());
  } else if (action == "offline.leave") {
    out_status = api.offline_leave(sync);
  } else if (action == "offline.code") {
    text([&](char** o) { return api.offline_code(sync, o); }, "code");
  } else if (action == "offline.set") {
    out_status = api.offline_set(sync, Str(kv, "body", "{}").c_str());
  } else if (action == "offline.invite") {
    const JsonKVList o = Parse(Str(kv, "body"));
    const std::string service = Str(o, "service"), address = Str(o, "address"), account = Str(o, "account");
    text([&](char** t) { return api.offline_invite(sync, service.c_str(), address.c_str(), account.c_str(), t); }, "text");
  } else if (action == "offline.begin") {
    text([&](char** o) { return api.offline_begin(sync, Str(kv, "body", "{}").c_str(), o); });
    if (out_status != SUZU_OK) return;
    std::lock_guard<std::mutex> lk(mu_);
    run_ = Run(Parse(out_json));
    has_step_ = false;
    progress_.clear();
    interrupted_ = false;
  } else if (action == "offline.advance") {
    {
      // 先清掉上一步的结果再发起：很快做完时，事件可能在调用返回前就到了
      std::lock_guard<std::mutex> lk(mu_);
      has_step_ = false;
    }
    out_status = api.offline_advance(sync, Run(kv), Str(kv, "body", "{}").c_str());
  } else if (action == "offline.end") {
    out_status = api.offline_end(sync, Run(kv), Str(kv, "text").c_str());
  } else {
    out_status = SUZU_E_NOT_FOUND;
  }
}

// 等一步做完。还没做完时返回 {"pending":true}，附上进度。任务已经不在时返回 NOT_FOUND
void OfflineHost::Wait(uint64_t run, uint32_t& out_status, std::string& out_json) {
  std::unique_lock<std::mutex> lk(mu_);
  changed_.wait_for(lk, kLongestWait, [&] { return run != run_ || interrupted_ || has_step_; });
  if (run != run_ || interrupted_) {
    out_status = SUZU_E_NOT_FOUND;
  } else if (has_step_) {
    has_step_ = false;
    out_json = step_;
  } else {
    out_json = progress_.size() > 2 ? "{\"pending\":true," + progress_.substr(1) : "{\"pending\":true}";
  }
}

}  // namespace suzu::win::server
