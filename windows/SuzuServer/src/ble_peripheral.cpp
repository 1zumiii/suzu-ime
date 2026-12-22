#include "ble_peripheral.h"

#include <algorithm>
#include <atomic>
#include <set>

#include "ble_common.h"

namespace suzu::win::server {

using namespace ble;

namespace {
constexpr size_t kMaxEarly = 16;
constexpr uint8_t kHello = 0x10;   // 一条连接的第一个包，见 packet_stream.h
}  // namespace

struct BlePeripheral::Gatt {
  gatt::GattServiceProvider provider{nullptr};
  gatt::GattLocalCharacteristic input{nullptr}, output{nullptr};
  winrt::event_token on_write{}, on_subscribers{};
};

// 一台连上来的电脑
struct BlePeripheral::Client : std::enable_shared_from_this<Client> {
  Client(const CoreBridge::ManagementApi& a, const gatt::GattLocalCharacteristic& c, const gatt::GattSubscribedClient& s)
      : api(a), output(c), subscriber(s) {}
  ~Client() {
    if (core) api.sync_link_free(core);
  }

  const CoreBridge::ManagementApi& api;
  const gatt::GattLocalCharacteristic output;
  const gatt::GattSubscribedClient subscriber;
  std::atomic<SuzuSyncLink*> core{nullptr};
  std::atomic<bool> writing{false};
  EventHandle closed;   // 核心用完了

  bool Closed() const { return WaitForSingleObject(closed.h, 0) == WAIT_OBJECT_0; }

  int32_t Send(const uint8_t* data, int32_t size) {
    if (writing.exchange(true)) return 0;
    try {
      const auto op = output.NotifyValueAsync(MakeBuffer(data, size), subscriber);
      op.Completed([self = shared_from_this()](const auto& o, wf::AsyncStatus st) {
        bool ok = false;
        try {
          ok = st == wf::AsyncStatus::Completed && o.GetResults().Status() == gatt::GattCommunicationStatus::Success;
        } catch (...) {
        }
        self->writing = false;
        if (ok) self->api.sync_link_ready(self->core);
        else self->api.sync_link_close(self->core, true);
      });
      return 1;
    } catch (...) {
      writing = false;
      return -1;
    }
  }
};

BlePeripheral::BlePeripheral(const CoreBridge::ManagementApi& api, SuzuSync* sync)
    : api_(api), sync_(sync), gatt_(std::make_unique<Gatt>()) {}

BlePeripheral::~BlePeripheral() = default;

void BlePeripheral::Start(void* quit) {
  const std::weak_ptr<BlePeripheral> weak = weak_from_this();
  const auto created = Await(gatt::GattServiceProvider::CreateAsync(kWindowsService), quit);
  if (created.Error() != bt::BluetoothError::Success) throw winrt::hresult_error(E_FAIL);
  gatt_->provider = created.ServiceProvider();
  const auto add = [&](const winrt::guid& id, gatt::GattCharacteristicProperties props) {
    gatt::GattLocalCharacteristicParameters p;
    p.CharacteristicProperties(props);
    p.WriteProtectionLevel(gatt::GattProtectionLevel::Plain);   // 不要求系统配对，内容由核心加密
    p.ReadProtectionLevel(gatt::GattProtectionLevel::Plain);
    const auto r = Await(gatt_->provider.Service().CreateCharacteristicAsync(id, p), quit);
    if (r.Error() != bt::BluetoothError::Success) throw winrt::hresult_error(E_FAIL);
    return r.Characteristic();
  };
  gatt_->input = add(kInput, gatt::GattCharacteristicProperties::WriteWithoutResponse);
  gatt_->output = add(kOutput, gatt::GattCharacteristicProperties::Notify);
  gatt_->on_write = gatt_->input.WriteRequested([weak](auto&&, const gatt::GattWriteRequestedEventArgs& e) {
    const auto deferral = e.GetDeferral();
    try {
      // 在回调里等到底，包才不会乱序
      if (const auto r = e.GetRequestAsync().get()) {
        const auto b = r.Value();
        if (const auto self = weak.lock())
          self->Packet(std::wstring(e.Session().DeviceId().Id()), b.data(), static_cast<int32_t>(b.Length()));
      }
    } catch (...) {
    }
    deferral.Complete();
  });
  gatt_->on_subscribers = gatt_->output.SubscribedClientsChanged([weak](auto&&, auto&&) {
    const auto self = weak.lock();
    if (!self) return;
    std::lock_guard<std::mutex> lk(self->mu_);
    self->Subscribers();
  });
  gatt::GattServiceProviderAdvertisingParameters p;
  p.IsConnectable(true);
  p.IsDiscoverable(true);
  gatt_->provider.StartAdvertising(p);
  started_ = GetTickCount64();
  Log("advertising");
}

void BlePeripheral::Stop() {
  std::vector<std::shared_ptr<Client>> all;
  {
    std::lock_guard<std::mutex> lk(mu_);
    stopping_ = true;
    all.swap(done_);
    for (auto& c : clients_) all.push_back(c.second);
    clients_.clear();
  }
  for (auto& c : all) api_.sync_link_close(c->core, false);
  for (auto& c : all) {
    WaitForSingleObject(c->closed.h, INFINITE);
    for (int i = 0; i < 60 && c->writing; i++) Sleep(5);   // CLOSE 可能还在系统里
  }
  try {
    if (gatt_->on_write) gatt_->input.WriteRequested(gatt_->on_write);
    if (gatt_->on_subscribers) gatt_->output.SubscribedClientsChanged(gatt_->on_subscribers);
    if (gatt_->provider) gatt_->provider.StopAdvertising();
  } catch (...) {
  }
}

bool BlePeripheral::Alive() const {
  if (GetTickCount64() - started_ < 2000) return true;   // 刚开始时系统会先报一次 Aborted，随后才是 Started
  const auto s = gatt_->provider.AdvertisementStatus();
  return s != gatt::GattServiceProviderAdvertisementStatus::Stopped && s != gatt::GattServiceProviderAdvertisementStatus::Aborted;
}

void BlePeripheral::Reap() {
  std::vector<std::shared_ptr<Client>> gone;
  std::lock_guard<std::mutex> lk(mu_);
  for (auto it = done_.begin(); it != done_.end();) {
    if ((*it)->Closed()) {
      gone.push_back(*it);
      it = done_.erase(it);
    } else {
      ++it;
    }
  }
}

// 订阅了通知就是连上了，取消订阅就是断开了
void BlePeripheral::Subscribers() {
  if (stopping_) return;
  std::set<std::wstring> now;
  try {
    for (const auto& s : gatt_->output.SubscribedClients()) {
      const std::wstring id(s.Session().DeviceId().Id());
      now.insert(id);
      const auto old = clients_.find(id);
      if (old != clients_.end()) {
        if (!old->second->Closed()) continue;
        done_.push_back(old->second);   // 上一条用完了又重新连上来，中间的断开可能没有通知
        clients_.erase(old);
      }
      auto c = std::make_shared<Client>(api_, gatt_->output, s);
      SuzuSyncLink* core = nullptr;
      const int packet = std::min<int>(s.MaxNotificationSize(), kMaxPacket);
      const SuzuStatus st = api_.sync_link_open(
          sync_, false, packet,
          [](void* user, const uint8_t* data, int32_t size) { return static_cast<Client*>(user)->Send(data, size); },
          [](void* user, int32_t reason) {
            Log("peripheral_closed", reason);
            SetEvent(static_cast<Client*>(user)->closed.h);
          },
          c.get(), &core);
      if (st != SUZU_OK) {
        Log("peripheral_open_failed", st);
        continue;
      }
      c->core = core;
      clients_[id] = c;
      api_.sync_link_start(core);
      Log("peripheral_connected", packet);
      for (const auto& p : early_[id])
        api_.sync_link_packet(core, reinterpret_cast<const uint8_t*>(p.data()), static_cast<int32_t>(p.size()));
      early_.erase(id);
    }
  } catch (const winrt::hresult_error& e) {
    Log("peripheral_subscribers_failed", e.code());
    return;
  }
  for (auto it = clients_.begin(); it != clients_.end();) {
    if (now.count(it->first)) {
      ++it;
      continue;
    }
    api_.sync_link_close(it->second->core, true);
    done_.push_back(it->second);
    it = clients_.erase(it);
  }
}

void BlePeripheral::Packet(const std::wstring& id, const uint8_t* data, int32_t size) {
  std::lock_guard<std::mutex> lk(mu_);   // 核心收包不会反过来回调这里
  if (stopping_) return;
  const auto it = clients_.find(id);
  if (it != clients_.end() && !it->second->Closed()) {
    api_.sync_link_packet(it->second->core, data, size);
    return;
  }
  // 只留新连接的包，上一条连接的尾巴不要
  auto& waiting = early_[id];
  const bool hello = size > 0 && data[0] == kHello;
  if (hello) waiting.clear();
  if ((hello || !waiting.empty()) && waiting.size() < kMaxEarly)
    waiting.emplace_back(reinterpret_cast<const char*>(data), static_cast<size_t>(size));
  if (hello) Subscribers();
}

}  // namespace suzu::win::server
