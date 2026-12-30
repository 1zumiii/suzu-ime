#include "device_sync.h"
#include "server_log.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include <suzu/win/transport/pipe_endpoint.h>

#include "device_sync_util.h"

namespace suzu::win::server {

namespace {

namespace json = suzu::input::json;

std::string W2U(const wchar_t* w) {
  std::string out;
  if (w) transport::WideToUtf8(w, out);
  return out;
}

const json::Value* Field(const DeviceSync::JsonKVList& kv, const char* key) {
  for (const auto& e : kv) {
    if (e.first == key) return &e.second;
  }
  return nullptr;
}

std::string StrField(const DeviceSync::JsonKVList& kv, const char* key) {
  const auto* v = Field(kv, key);
  return (v && v->kind == json::Value::String) ? v->str : std::string();
}

bool BoolField(const DeviceSync::JsonKVList& kv, const char* key, bool def) {
  const auto* v = Field(kv, key);
  return (v && v->kind == json::Value::Bool) ? v->b : def;
}

std::string ComputerName() {
  wchar_t buf[256]{};
  DWORD n = static_cast<DWORD>(std::size(buf));
  if (GetComputerNameExW(ComputerNamePhysicalDnsHostname, buf, &n) && n > 0) return W2U(buf);
  n = static_cast<DWORD>(std::size(buf));
  if (GetComputerNameW(buf, &n) && n > 0) return W2U(buf);
  return "Windows";
}

std::string TakeString(decltype(&suzu_string_free) free_fn, char* s) {
  if (!s) return {};
  std::string out(s);
  if (free_fn) free_fn(s);
  return out;
}

// 一层 JSON 里的字符串字段（事件 detail 用）
std::string JsonStr(const std::string& obj, const char* key) {
  std::vector<std::pair<std::string, json::Value>> kv;
  std::string err;
  if (!json::parse_flat_object(obj, &kv, &err)) return {};
  for (auto& e : kv) {
    if (e.first == key && e.second.kind == json::Value::String) return e.second.str;
  }
  return {};
}

bool JsonBool(const std::string& obj, const char* key) {
  std::vector<std::pair<std::string, json::Value>> kv;
  std::string err;
  if (!json::parse_flat_object(obj, &kv, &err)) return false;
  for (auto& e : kv) {
    if (e.first == key && e.second.kind == json::Value::Bool) return e.second.b;
  }
  return false;
}

void Log(const char* what, long code = 0) {
  ServerLog("stage=sync %s code=%ld", what, code);
}

}  // namespace

DeviceSync::DeviceSync(CoreBridge& bridge, std::string user_dir_utf8, std::function<void()> on_config_applied)
    : bridge_(bridge), user_dir_(std::move(user_dir_utf8)), on_config_applied_(std::move(on_config_applied)) {}

DeviceSync::~DeviceSync() { Stop(); }

bool DeviceSync::HasPeers() const {
  std::ifstream in(std::filesystem::u8path(user_dir_) / "suzu_sync" / "peers.tsv", std::ios::binary);
  if (!in) return false;
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return sync_util::HasPairedPeers(text);
}

void DeviceSync::StartIfPaired() {
  if (HasPeers()) EnsureBluetooth();
}

bool DeviceSync::NearbyOn() const {
  const auto dir = std::filesystem::u8path(user_dir_) / "suzu_sync";
  std::error_code ec;
  return std::filesystem::exists(dir / "nearby_on", ec) || (!std::filesystem::exists(dir / "nearby_off", ec) && HasPeers());
}

void DeviceSync::SetNearby(bool on) {
  const auto dir = std::filesystem::u8path(user_dir_) / "suzu_sync";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  std::ofstream(dir / (on ? "nearby_on" : "nearby_off"), std::ios::binary).flush();
  std::filesystem::remove(dir / (on ? "nearby_off" : "nearby_on"), ec);
}

bool DeviceSync::EnsureStarted() {
  const auto* api = bridge_.management_api();
  SuzuCore* core = bridge_.raw_core();
  std::lock_guard<std::mutex> lk(mu_);
  if (sync_) return true;
  if (!api || !core || !api->sync_create || !api->sync_destroy || !api->sync_link_open || !api->sync_link_start ||
      !api->sync_link_packet || !api->sync_link_ready || !api->sync_link_close || !api->sync_link_free ||
      !api->sync_pair_linked) {
    return false;
  }
  const std::string name = ComputerName();
  SuzuSync* h = nullptr;
  auto cb = [](void* user, const char* event, const char* detail) {
    if (user && event) static_cast<DeviceSync*>(user)->OnEvent(event, detail ? detail : "");
  };
  if (api->sync_create(core, name.c_str(), "windows", cb, this, &h) != SUZU_OK || !h) {
    Log("create_failed");
    return false;
  }
  sync_ = h;
  if (api->sync_accept_offers) api->sync_accept_offers(h, true);
  my_name_ = name;
  char* ident = nullptr;
  if (api->sync_identity_json && api->sync_identity_json(h, &ident) == SUZU_OK) {
    my_id_ = JsonStr(TakeString(api->string_free, ident), "id");
  }
  Log("started");
  return true;
}

bool DeviceSync::EnsureBluetooth() {
  if (!EnsureStarted()) return false;
  std::lock_guard<std::mutex> lk(mu_);
  if (!sync_) return false;
  if (!ble_) {
    ble_ = std::make_shared<BleSync>(*bridge_.management_api(), sync_, [this] {
      std::lock_guard<std::mutex> busy(mu_);
      return !busy_.empty();
    }, [this] {
      std::lock_guard<std::mutex> left(mu_);
      offer_.clear();
    });
  }
  return true;
}

void DeviceSync::Stop() {
  SuzuSync* h = nullptr;
  std::shared_ptr<BleSync> ble;
  {
    std::lock_guard<std::mutex> lk(mu_);
    h = sync_;
    sync_ = nullptr;
    ble.swap(ble_);
    nearby_.clear();
    prompt_.clear();
    offer_.clear();
    busy_.clear();
    pairing_ = false;
  }
  offline_.Interrupt();
  ble.reset();   // 断开的回调里会拿 mu_，这里不能持有
  if (h) {
    const auto* api = bridge_.management_api();
    if (api && api->sync_destroy) api->sync_destroy(h);   // 等进行中的会话结束；回调里会拿 mu_，这里不能持有
  }
}

// ------------------------------------------------------------------ 事件（核心的工作线程）

void DeviceSync::OnEvent(const std::string& event, const std::string& detail) {
  if (offline_.OnEvent(event, detail)) return;
  const std::string peer = JsonStr(detail, "peer");
  bool apply_config = false;
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (event == "pair_code") {
      prompt_ = detail;
    } else if (event == "paired") {
      prompt_.clear();
      pairing_ = false;
    } else if (event == "link") {
      if (JsonBool(detail, "up")) {
        Nearby n;
        n.id = peer;
        n.name = JsonStr(detail, "name");
        n.platform = JsonStr(detail, "platform");
        nearby_[peer] = n;
      } else {
        nearby_.erase(peer);
      }
    } else if (event == "unpaired") {
      busy_.erase(peer);
    } else if (event == "pair_failed") {
      prompt_.clear();
      pairing_ = false;
      AddNotice(peer, false, JsonStr(detail, "error"), true);
    } else if (event == "offer") {
      offer_ = detail;
    } else if (event == "offered") {
      busy_.erase(peer);
      AddNotice(peer, JsonBool(detail, "ok"), JsonStr(detail, "error"), false, true);
    } else if (event == "sync_progress") {
      busy_[peer] = JsonStr(detail, "stage");
    } else if (event == "synced") {
      busy_.erase(peer);
      const bool ok = JsonBool(detail, "ok");
      const bool unpaired = JsonBool(detail, "unpaired");
      if (ok) bridge_.NoteEdit();
      std::string text = JsonStr(detail, ok ? "note" : "error");
      if (unpaired && text.empty()) text = "对方已解除配对";
      AddNotice(peer, ok || unpaired, text, false);
      const std::string applied = JsonStr(detail, "config_applied");
      apply_config = ok && !applied.empty() && applied != "[]";
    }
  }
  // 收到对方的配置：重新读设置并部署，让需要部署的项生效
  if (apply_config && on_config_applied_) on_config_applied_();
}

void DeviceSync::AddNotice(const std::string& peer, bool ok, const std::string& text, bool pair, bool offer) {
  notice_seq_++;
  notices_.push_back("{\"seq\":" + std::to_string(notice_seq_) + ",\"peer\":" + json::quote(peer) +
                     ",\"ok\":" + (ok ? "true" : "false") + ",\"text\":" + json::quote(text) +
                     ",\"pair\":" + (pair ? "true" : "false") + ",\"offer\":" + (offer ? "true" : "false") + "}");
  if (notices_.size() > 8) notices_.erase(notices_.begin(), notices_.end() - 8);
}

// ------------------------------------------------------------------ 控制通道

void DeviceSync::Handle(const std::string& action, const JsonKVList& kv, uint32_t& out_status,
                        std::string& out_json) {
  out_status = SUZU_OK;
  if (!EnsureBluetooth()) {   // 打开同步页：开始用同步功能
    out_status = SUZU_E_NOT_READY;
    out_json = "{\"error\":\"输入核心不支持设备同步或尚未就绪\"}";
    return;
  }
  const auto* api = bridge_.management_api();
  SuzuSync* h = nullptr;
  std::shared_ptr<BleSync> ble;
  {
    std::lock_guard<std::mutex> lk(mu_);
    h = sync_;
    ble = ble_;
  }
  if (action == "sync.nearby") SetNearby(BoolField(kv, "accept", true));
  if (ble) {
    if (NearbyOn()) ble->KeepAlive();   // 有请求来就说明同步页开着
    else ble->Leave();
  }
  if (!api || !h) {
    out_status = SUZU_E_NOT_READY;
    out_json = "{\"error\":\"输入核心不支持设备同步或尚未就绪\"}";
    return;
  }
  const std::string peer = StrField(kv, "peer");
  auto fail = [&](const char* err) {
    out_status = SUZU_E_INVALID_ARGUMENT;
    out_json = std::string("{\"error\":") + json::quote(err) + "}";
  };

  if (action == "sync.state" || action == "sync.nearby") {
    // 只读状态；开关上面已经处理
  } else if (action == "sync.pair") {
    {
      std::lock_guard<std::mutex> lk(mu_);
      if (!nearby_.count(peer)) return fail("对方不在附近，请确认两台设备都是 3.0 或更高版本，并打开了同步页面");
      pairing_ = true;   // 先标上：失败的事件可能在调用返回前就到了
    }
    if (api->sync_pair_linked(h, peer.c_str(), BoolField(kv, "accept", false)) != SUZU_OK) {
      {
        std::lock_guard<std::mutex> lk(mu_);
        pairing_ = false;
      }
      return fail("无法发起配对");
    }
  } else if (action == "sync.confirm") {
    // 已经没有等待确认的配对（超时或对方先取消）时也算处理完
    if (api->sync_confirm) (void)api->sync_confirm(h, peer.c_str(), BoolField(kv, "accept", false));
    std::lock_guard<std::mutex> lk(mu_);
    prompt_.clear();
  } else if (action == "sync.now") {
    {
      // 先标“同步中”再发起：没做成时 synced 事件可能在调用返回前就到了
      std::lock_guard<std::mutex> lk(mu_);
      busy_[peer] = "connect";
    }
    if (!api->sync_now || api->sync_now(h, peer.c_str()) != SUZU_OK) {
      {
        std::lock_guard<std::mutex> lk(mu_);
        busy_.erase(peer);
      }
      return fail("没有连上对方，请确认对方是 3.0 或更高版本，并打开了同步页面");
    }
  } else if (action == "sync.send_offer") {
    const std::string body = StrField(kv, "body");
    bool ready = false;
    {
      std::lock_guard<std::mutex> lk(mu_);
      ready = nearby_.count(peer) && !busy_.count(peer);
      if (ready) busy_[peer] = "offer";   // 先标上：结果可能在调用返回前就到了
    }
    if (!ready || !api->sync_send_offer || api->sync_send_offer(h, peer.c_str(), body.c_str()) != SUZU_OK) {
      if (ready) {
        std::lock_guard<std::mutex> lk(mu_);
        busy_.erase(peer);
      }
      return fail("对方不在附近，请确认两台设备都打开了同步页面");
    }
  } else if (action == "sync.take_offer") {
    std::lock_guard<std::mutex> lk(mu_);
    out_json = offer_.empty() ? "{}" : std::move(offer_);
    offer_.clear();
    return;
  } else if (action == "sync.set_peer") {
    const std::string prefs = StrField(kv, "prefs");
    if (!api->sync_set_peer || api->sync_set_peer(h, peer.c_str(), prefs.empty() ? "{}" : prefs.c_str()) != SUZU_OK)
      return fail("设置没有保存");
  } else if (action == "sync.forget") {
    // 解除最后一台后开关的默认值会变成关，来不及通知对方就断了，所以先记下它是开着的
    if (NearbyOn()) SetNearby(true);
    if (!api->sync_forget || api->sync_forget(h, peer.c_str()) != SUZU_OK) return fail("取消配对失败");
  } else {
    out_status = SUZU_E_NOT_FOUND;
    out_json = "{\"error\":\"未知的控制动作\"}";
    return;
  }
  out_json = StateJson();
}

void DeviceSync::HandleOffline(const std::string& action, const JsonKVList& kv, uint32_t& out_status,
                               std::string& out_json) {
  SuzuSync* h = nullptr;
  if (EnsureStarted()) {
    std::lock_guard<std::mutex> lk(mu_);
    h = sync_;
  }
  const auto* api = bridge_.management_api();
  if (!h || !api) {
    out_status = SUZU_E_NOT_READY;
    out_json = "{}";
    return;
  }
  offline_.Handle(action, kv, *api, h, out_status, out_json);   // Stop 在控制连接都结束后才调用
}

std::string DeviceSync::StateJson() {
  const auto* api = bridge_.management_api();
  std::string peers = "[]";
  SuzuSync* h = nullptr;
  std::shared_ptr<BleSync> ble;
  {
    std::lock_guard<std::mutex> lk(mu_);
    h = sync_;
    ble = ble_;
  }
  const std::string bluetooth = ble ? ble->State() : "none";
  if (h && api && api->sync_peers_json) {
    char* raw = nullptr;
    if (api->sync_peers_json(h, &raw) == SUZU_OK) peers = TakeString(api->string_free, raw);
    if (peers.empty()) peers = "[]";
  }
  const bool searching = ble && ble->Searching();
  const bool visible = !ble || ble->Visible();
  const bool nearby_on = NearbyOn();
  std::lock_guard<std::mutex> lk(mu_);
  std::string o = "{\"id\":" + json::quote(my_id_) + ",\"name\":" + json::quote(my_name_) + ",\"peers\":" + peers;
  o += ",\"nearby\":[";
  bool first = true;
  for (const auto& e : nearby_) {
    const Nearby& n = e.second;
    if (!first) o += ",";
    first = false;
    o += "{\"id\":" + json::quote(n.id) + ",\"name\":" + json::quote(n.name) + ",\"platform\":" + json::quote(n.platform) + "}";
  }
  o += "],\"progress\":{";
  first = true;
  for (const auto& b : busy_) {
    if (!first) o += ",";
    first = false;
    o += json::quote(b.first) + ":" + json::quote(b.second);
  }
  o += "},\"busy\":[";
  first = true;
  for (const auto& b : busy_) {
    if (!first) o += ",";
    first = false;
    o += json::quote(b.first);
  }
  o += std::string("],\"pairing\":") + (pairing_ ? "true" : "false") + ",\"searching\":" + (searching ? "true" : "false") +
       ",\"bluetooth\":" + json::quote(bluetooth) + ",\"visible\":" + (visible ? "true" : "false") +
       ",\"nearby_on\":" + (nearby_on ? "true" : "false") + ",\"notices\":[";
  for (size_t i = 0; i < notices_.size(); i++) o += (i ? "," : "") + notices_[i];
  o += "]";
  if (!prompt_.empty()) o += ",\"prompt\":" + prompt_;
  if (!offer_.empty()) o += ",\"offer\":true";   // 内容含密码，不放进状态，见 sync.take_offer
  return o + "}";
}

}  // namespace suzu::win::server
