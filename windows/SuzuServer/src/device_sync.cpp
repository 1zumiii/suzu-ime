// winsock2 要在 windows.h 之前（device_sync.h 会带进 windows.h）
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "device_sync.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include <suzu/win/transport/pipe_endpoint.h>

#include "device_sync_util.h"

namespace suzu::win::server {

namespace {

namespace json = suzu::input::json;

constexpr wchar_t kServiceQuery[] = L"_suzu-sync._tcp.local";
constexpr int kBrowseMs = 30000;

long long NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string W2U(const wchar_t* w) {
  std::string out;
  if (w) transport::WideToUtf8(w, out);
  return out;
}

std::wstring U2W(const std::string& s) {
  std::wstring out;
  transport::Utf8ToWide(s, out);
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
  std::fprintf(stderr, "[suzu_server] stage=sync %s code=%ld\n", what, code);
  std::fflush(stderr);
}

}  // namespace

DeviceSync::DeviceSync(CoreBridge& bridge, std::string user_dir_utf8, std::function<void()> on_config_applied)
    : bridge_(bridge), user_dir_(std::move(user_dir_utf8)), on_config_applied_(std::move(on_config_applied)) {
  dereg_done_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  browse_cancelled_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  browse_query_ = kServiceQuery;
  timer_ = std::thread([this] { TimerLoop(); });
}

DeviceSync::~DeviceSync() {
  Stop();
  {
    std::lock_guard<std::mutex> lk(timer_mu_);
    timer_quit_ = true;
  }
  timer_cv_.notify_all();
  if (timer_.joinable()) timer_.join();
  if (dereg_done_) CloseHandle(dereg_done_);
  if (browse_cancelled_) CloseHandle(browse_cancelled_);
}

void DeviceSync::StartIfPaired() {
  std::ifstream in(std::filesystem::u8path(user_dir_) / "suzu_sync" / "peers.tsv", std::ios::binary);
  if (!in) return;
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (sync_util::HasPairedPeers(text)) EnsureStarted();
}

bool DeviceSync::EnsureStarted() {
  const auto* api = bridge_.management_api();
  SuzuCore* core = bridge_.raw_core();
  bool nearby = false;
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (sync_) return true;
    if (!api || !core || !api->sync_create || !api->sync_start || !api->sync_destroy) return false;
    const std::string name = ComputerName();
    SuzuSync* h = nullptr;
    auto cb = [](void* user, const char* event, const char* detail) {
      if (user && event) static_cast<DeviceSync*>(user)->OnEvent(event, detail ? detail : "");
    };
    if (api->sync_create(core, name.c_str(), "windows", cb, this, &h) != SUZU_OK || !h) {
      Log("create_failed");
      return false;
    }
    int32_t p = 0;
    const SuzuStatus st = api->sync_start(h, SUZU_SYNC_PORT, &p);
    if (st != SUZU_OK || p <= 0) {   // 局域网用不了，蓝牙还能用
      Log("listen_failed", st);
      p = 0;
    }
    sync_ = h;
    port_ = p;
    if (api->sync_link_open && api->sync_link_start && api->sync_link_packet && api->sync_link_ready &&
        api->sync_link_close && api->sync_link_free && api->sync_pair_linked) {
      ble_ = std::make_shared<BleCentral>(*api, h, [this] {
        std::lock_guard<std::mutex> lk(mu_);
        return !busy_.empty();
      });
    }
    my_name_ = name;
    char* ident = nullptr;
    if (api->sync_identity_json && api->sync_identity_json(h, &ident) == SUZU_OK) {
      my_id_ = JsonStr(TakeString(api->string_free, ident), "id");
    }
    Log("listening", p);
  }
  nearby = NearbyOn();
  if (nearby) Register();
  return true;
}

void DeviceSync::Stop() {
  SuzuSync* h = nullptr;
  std::shared_ptr<BleCentral> ble;
  {
    std::lock_guard<std::mutex> lk(mu_);
    h = sync_;
    sync_ = nullptr;
    ble.swap(ble_);
    nearby_.clear();
    linked_.clear();
    prompt_.clear();
    busy_.clear();
    pairing_ = false;
  }
  ble.reset();   // 断开的回调里会拿 mu_，这里不能持有
  StopBrowse();
  Deregister();
  if (h) {
    const auto* api = bridge_.management_api();
    if (api && api->sync_destroy) api->sync_destroy(h);   // 等进行中的会话结束；回调里会拿 mu_，这里不能持有
  }
}

// ------------------------------------------------------------------ 事件（核心的工作线程）

void DeviceSync::OnEvent(const std::string& event, const std::string& detail) {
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
        linked_[peer] = n;
      } else {
        linked_.erase(peer);
      }
    } else if (event == "unpaired") {
      busy_.erase(peer);
    } else if (event == "pair_failed") {
      prompt_.clear();
      pairing_ = false;
      AddNotice(peer, false, JsonStr(detail, "error"), true);
    } else if (event == "sync_progress") {
      busy_[peer] = JsonStr(detail, "stage");
    } else if (event == "synced") {
      busy_.erase(peer);
      const bool ok = JsonBool(detail, "ok");
      const bool unpaired = JsonBool(detail, "unpaired");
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

void DeviceSync::AddNotice(const std::string& peer, bool ok, const std::string& text, bool pair) {
  notice_seq_++;
  notices_.push_back("{\"seq\":" + std::to_string(notice_seq_) + ",\"peer\":" + json::quote(peer) +
                     ",\"ok\":" + (ok ? "true" : "false") + ",\"text\":" + json::quote(text) +
                     ",\"pair\":" + (pair ? "true" : "false") + "}");
  if (notices_.size() > 8) notices_.erase(notices_.begin(), notices_.end() - 8);
}

// ------------------------------------------------------------------ 控制通道

void DeviceSync::Handle(const std::string& action, const JsonKVList& kv, uint32_t& out_status,
                        std::string& out_json) {
  out_status = SUZU_OK;
  if (!EnsureStarted()) {   // 打开同步页：开始用同步功能
    out_status = SUZU_E_NOT_READY;
    out_json = "{\"error\":\"输入核心不支持设备同步或尚未就绪\"}";
    return;
  }
  const auto* api = bridge_.management_api();
  SuzuSync* h = nullptr;
  std::shared_ptr<BleCentral> ble;
  {
    std::lock_guard<std::mutex> lk(mu_);
    h = sync_;
    ble = ble_;
  }
  if (ble) ble->KeepAlive();   // 有请求来就说明同步页开着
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

  if (action == "sync.state") {
    // 只读状态
  } else if (action == "sync.discover") {
    Discover();
  } else if (action == "sync.nearby") {
    SetNearby(BoolField(kv, "accept", true));
  } else if (action == "sync.pair") {
    Nearby n;
    bool found = false, linked = false;
    {
      std::lock_guard<std::mutex> lk(mu_);
      linked = linked_.count(peer) > 0;
      for (auto& e : nearby_) {
        if (e.second.id == peer) {
          n = e.second;
          found = true;
          break;
        }
      }
    }
    if (!found && !linked) return fail("对方不在附近");
    {
      std::lock_guard<std::mutex> lk(mu_);
      pairing_ = true;   // 先标上：失败的事件可能在调用返回前就到了
    }
    const bool as_host = BoolField(kv, "accept", false);
    const bool ok = (linked && api->sync_pair_linked(h, peer.c_str(), as_host) == SUZU_OK) ||
                    (found && api->sync_pair && api->sync_pair(h, n.host.c_str(), n.port, as_host) == SUZU_OK);
    if (!ok) {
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
    std::string host;
    int port = 0;
    {
      std::lock_guard<std::mutex> lk(mu_);
      for (auto& e : nearby_) {
        if (e.second.id == peer) {
          host = e.second.host;
          port = e.second.port;
          break;
        }
      }
      // 先标“同步中”再发起：连不上时 synced 事件可能在调用返回前就到了
      busy_[peer] = "connect";
    }
    // 刚查到的地址优先，否则用核心记下的上次连通地址（传空串）
    if (!api->sync_now || api->sync_now(h, peer.c_str(), host.c_str(), port) != SUZU_OK) {
      {
        std::lock_guard<std::mutex> lk(mu_);
        busy_.erase(peer);
      }
      return fail("没有连上对方，请在对方设备上打开同步页");
    }
  } else if (action == "sync.set_peer") {
    const std::string prefs = StrField(kv, "prefs");
    if (!api->sync_set_peer || api->sync_set_peer(h, peer.c_str(), prefs.empty() ? "{}" : prefs.c_str()) != SUZU_OK)
      return fail("设置没有保存");
  } else if (action == "sync.forget") {
    if (!api->sync_forget || api->sync_forget(h, peer.c_str()) != SUZU_OK) return fail("取消配对失败");
  } else {
    out_status = SUZU_E_NOT_FOUND;
    out_json = "{\"error\":\"未知的控制动作\"}";
    return;
  }
  out_json = StateJson();
}

std::string DeviceSync::StateJson() {
  const auto* api = bridge_.management_api();
  std::string peers = "[]";
  SuzuSync* h = nullptr;
  std::shared_ptr<BleCentral> ble;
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
  bool searching = false;
  {
    std::lock_guard<std::mutex> lk(timer_mu_);
    searching = browse_deadline_ms_ > 0;
  }
  const bool nearby_on = NearbyOn();
  std::lock_guard<std::mutex> lk(mu_);
  std::string o = "{\"id\":" + json::quote(my_id_) + ",\"name\":" + json::quote(my_name_) + ",\"peers\":" + peers;
  o += ",\"nearby\":[";
  bool first = true;
  const auto add_near = [&](const Nearby& n, bool linked) {
    if (!first) o += ",";
    first = false;
    o += "{\"id\":" + json::quote(n.id) + ",\"name\":" + json::quote(n.name) + ",\"platform\":" + json::quote(n.platform) +
         ",\"linked\":" + (linked ? "true" : "false") + "}";
  };
  for (const auto& e : linked_) add_near(e.second, true);
  for (const auto& e : nearby_) {
    if (!linked_.count(e.second.id)) add_near(e.second, false);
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
       ",\"bluetooth\":" + json::quote(bluetooth) + ",\"nearby_on\":" + (nearby_on ? "true" : "false") + ",\"notices\":[";
  for (size_t i = 0; i < notices_.size(); i++) o += (i ? "," : "") + notices_[i];
  o += "]";
  if (!prompt_.empty()) o += ",\"prompt\":" + prompt_;
  return o + "}";
}

bool DeviceSync::NearbyOn() const {
  std::error_code ec;
  return std::filesystem::exists(std::filesystem::u8path(user_dir_) / "suzu_sync" / "nearby_on", ec);
}

void DeviceSync::SetNearby(bool on) {
  const auto file = std::filesystem::u8path(user_dir_) / "suzu_sync" / "nearby_on";
  std::error_code ec;
  if (on) {
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream(file, std::ios::binary).flush();
    Register();
    Discover();
  } else {
    std::filesystem::remove(file, ec);
    StopBrowse();
    Deregister();
  }
}

// ------------------------------------------------------------------ DNS-SD 广播

void DeviceSync::Register() {
  std::string id, name;
  int port = 0;
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (!sync_ || my_id_.empty() || port_ <= 0) return;
    id = my_id_;
    name = my_name_;
    port = port_;
  }
  std::lock_guard<std::mutex> lk(reg_mu_);
  if (registered_) return;
  const std::wstring instance = U2W(sync_util::InstanceLabel(name)) + L"." + kServiceQuery;
  const std::wstring host = U2W(ComputerName()) + L".local";
  const std::wstring wid = U2W(id);
  PCWSTR keys[2] = {L"id", L"platform"};
  PCWSTR values[2] = {wid.c_str(), L"windows"};
  reg_instance_ = DnsServiceConstructInstance(instance.c_str(), host.c_str(), nullptr, nullptr,
                                              static_cast<WORD>(port), 0, 0, 2, keys, values);
  if (!reg_instance_) {
    Log("bonjour_construct_failed", static_cast<long>(GetLastError()));
    return;
  }
  reg_req_ = {};
  reg_req_.Version = DNS_QUERY_REQUEST_VERSION1;
  reg_req_.InterfaceIndex = 0;
  reg_req_.pServiceInstance = reg_instance_;
  reg_req_.pRegisterCompletionCallback = &DeviceSync::OnRegistered;
  reg_req_.pQueryContext = this;
  reg_req_.unicastEnabled = FALSE;
  const DWORD st = DnsServiceRegister(&reg_req_, nullptr);
  if (st != DNS_REQUEST_PENDING) {
    Log("bonjour_register_failed", static_cast<long>(st));
    DnsServiceFreeInstance(reg_instance_);
    reg_instance_ = nullptr;
    return;
  }
  registered_ = true;
}

void DeviceSync::Deregister() {
  std::lock_guard<std::mutex> lk(reg_mu_);
  if (!registered_) return;
  registered_ = false;
  ResetEvent(dereg_done_);
  deregistering_ = true;
  // 注销是异步的：等回调来了再释放注册时用的实例
  if (DnsServiceDeRegister(&reg_req_, nullptr) == DNS_REQUEST_PENDING) WaitForSingleObject(dereg_done_, 3000);
  deregistering_ = false;
  if (reg_instance_) DnsServiceFreeInstance(reg_instance_);
  reg_instance_ = nullptr;
}

VOID WINAPI DeviceSync::OnRegistered(DWORD status, PVOID ctx, PDNS_SERVICE_INSTANCE inst) {
  auto* self = static_cast<DeviceSync*>(ctx);
  if (inst) DnsServiceFreeInstance(inst);
  if (status != ERROR_SUCCESS) Log("bonjour_register_status", static_cast<long>(status));
  // 注册完成和注销完成都走这里；注销时有人在等
  if (self && self->deregistering_) SetEvent(self->dereg_done_);
}

// ------------------------------------------------------------------ DNS-SD 查找

void DeviceSync::Discover() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (!sync_) return;
  }
  if (!NearbyOn()) return;
  {
    std::lock_guard<std::mutex> lk(timer_mu_);
    browse_deadline_ms_ = NowMs() + kBrowseMs;   // 已在查找时从现在起重新计时
  }
  timer_cv_.notify_all();
  std::lock_guard<std::mutex> bl(browse_mu_);
  {
    std::lock_guard<std::mutex> lk(dns_mu_);
    if (browsing_) return;
    browsing_ = true;
  }
  browse_req_ = {};
  browse_req_.Version = DNS_QUERY_REQUEST_VERSION1;
  browse_req_.InterfaceIndex = 0;
  browse_req_.QueryName = browse_query_.c_str();
  browse_req_.pBrowseCallback = &DeviceSync::OnBrowse;
  browse_req_.pQueryContext = this;
  browse_cancel_ = {};
  ResetEvent(browse_cancelled_);
  const DNS_STATUS st = DnsServiceBrowse(&browse_req_, &browse_cancel_);
  if (st != DNS_REQUEST_PENDING) {
    Log("bonjour_browse_failed", static_cast<long>(st));
    {
      std::lock_guard<std::mutex> lk(dns_mu_);
      browsing_ = false;
    }
    std::lock_guard<std::mutex> tl(timer_mu_);
    browse_deadline_ms_ = 0;
  }
}

// 停止查找；查到的地址留着（对方换了地址时，立即同步会连不上，再查一次即可）
void DeviceSync::StopBrowse() {
  {
    std::lock_guard<std::mutex> lk(timer_mu_);
    browse_deadline_ms_ = 0;
  }
  std::lock_guard<std::mutex> bl(browse_mu_);
  bool was = false;
  std::vector<ResolveCtx*> pending;
  {
    std::lock_guard<std::mutex> lk(dns_mu_);
    was = browsing_;
    browsing_ = false;
    for (auto& e : resolving_) {
      if (!e.second->done) pending.push_back(e.second.get());
      finished_resolves_.push_back(std::move(e.second));
    }
    resolving_.clear();
  }
  // 取消后系统还会以 ERROR_CANCELLED 回调一次，等它来了再复用请求结构
  if (was && DnsServiceBrowseCancel(&browse_cancel_) == ERROR_SUCCESS) WaitForSingleObject(browse_cancelled_, 3000);
  for (ResolveCtx* c : pending) DnsServiceResolveCancel(&c->cancel);
}

void DeviceSync::TimerLoop() {
  std::unique_lock<std::mutex> lk(timer_mu_);
  while (!timer_quit_) {
    if (browse_deadline_ms_ == 0) {
      timer_cv_.wait(lk);
      continue;
    }
    const long long left = browse_deadline_ms_ - NowMs();
    if (left > 0) {
      timer_cv_.wait_for(lk, std::chrono::milliseconds(left));
      continue;
    }
    browse_deadline_ms_ = 0;
    lk.unlock();
    StopBrowse();
    lk.lock();
  }
}

VOID WINAPI DeviceSync::OnBrowse(DWORD status, PVOID ctx, PDNS_RECORD records) {
  auto* self = static_cast<DeviceSync*>(ctx);
  if (status == ERROR_CANCELLED) {
    if (records) DnsRecordListFree(records, DnsFreeRecordList);
    if (self) SetEvent(self->browse_cancelled_);
    return;
  }
  if (!self) {
    if (records) DnsRecordListFree(records, DnsFreeRecordList);
    return;
  }
  // 查询总是返回宽字符记录（与是否定义 UNICODE 无关）
  for (auto* r = reinterpret_cast<PDNS_RECORDW>(records); r; r = r->pNext) {
    if (r->wType != DNS_TYPE_PTR || !r->Data.PTR.pNameHost) continue;
    const std::wstring full = r->Data.PTR.pNameHost;
    const std::string label = sync_util::InstanceNameOf(W2U(full.c_str()));
    if (label.empty()) continue;
    if (r->dwTtl == 0) {   // 对方下线（goodbye）
      std::lock_guard<std::mutex> lk(self->mu_);
      self->nearby_.erase(label);
      continue;
    }
    self->Resolve(full);
  }
  if (records) DnsRecordListFree(records, DnsFreeRecordList);
}

void DeviceSync::Resolve(const std::wstring& full_name) {
  std::lock_guard<std::mutex> lk(dns_mu_);
  if (!browsing_ || resolving_.count(full_name)) return;
  auto ctx = std::make_unique<ResolveCtx>();
  ctx->owner = this;
  ctx->query = full_name;
  ctx->label = sync_util::InstanceNameOf(W2U(full_name.c_str()));
  ctx->req.Version = DNS_QUERY_REQUEST_VERSION1;
  ctx->req.InterfaceIndex = 0;
  ctx->req.QueryName = ctx->query.data();
  ctx->req.pResolveCompletionCallback = &DeviceSync::OnResolved;
  ctx->req.pQueryContext = ctx.get();
  if (DnsServiceResolve(&ctx->req, &ctx->cancel) != DNS_REQUEST_PENDING) ctx->done = true;
  resolving_[full_name] = std::move(ctx);
}

VOID WINAPI DeviceSync::OnResolved(DWORD status, PVOID ctx, PDNS_SERVICE_INSTANCE inst) {
  auto* c = static_cast<ResolveCtx*>(ctx);
  if (!c || !c->owner) {
    if (inst) DnsServiceFreeInstance(inst);
    return;
  }
  DeviceSync* self = c->owner;
  Nearby n;
  bool have = false;
  if (status == ERROR_SUCCESS && inst) {
    char buf[INET6_ADDRSTRLEN] = {};
    if (inst->ip4Address) {
      in_addr a{};
      a.s_addr = *inst->ip4Address;   // 网络字节序
      if (inet_ntop(AF_INET, &a, buf, sizeof buf)) n.host = buf;
    }
    if (n.host.empty() && inst->ip6Address) {
      in6_addr a{};
      memcpy(&a, inst->ip6Address, sizeof a);
      if (inet_ntop(AF_INET6, &a, buf, sizeof buf)) {
        n.host = buf;
        // 链路本地地址带上网卡
        if (a.s6_addr[0] == 0xfe && (a.s6_addr[1] & 0xc0) == 0x80 && inst->dwInterfaceIndex)
          n.host += "%" + std::to_string(inst->dwInterfaceIndex);
      }
    }
    if (n.host.empty() && inst->pszHostName) {
      n.host = W2U(inst->pszHostName);
      while (!n.host.empty() && n.host.back() == '.') n.host.pop_back();
    }
    n.port = inst->wPort;
    for (DWORD i = 0; i < inst->dwPropertyCount; i++) {
      const std::string k = W2U(inst->keys ? inst->keys[i] : nullptr);
      const std::string v = W2U(inst->values ? inst->values[i] : nullptr);
      if (k == "id") n.id = v;
      else if (k == "platform") n.platform = v;
    }
    n.name = c->label;
    have = !n.host.empty() && n.port > 0;
  }
  if (inst) DnsServiceFreeInstance(inst);
  c->done = true;
  if (!have || n.id.empty()) return;
  std::lock_guard<std::mutex> lk(self->mu_);
  if (n.id == self->my_id_) return;
  for (auto it = self->nearby_.begin(); it != self->nearby_.end();) {
    if (it->second.id == n.id) it = self->nearby_.erase(it);
    else ++it;
  }
  self->nearby_[c->label] = n;
}

}  // namespace suzu::win::server
