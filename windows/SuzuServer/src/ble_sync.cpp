#include "ble_sync.h"

#include <windows.h>

#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Radios.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include "ble_common.h"

namespace suzu::win::server {

using namespace ble;

namespace {

namespace adv = winrt::Windows::Devices::Bluetooth::Advertisement;
namespace radios = winrt::Windows::Devices::Radios;

constexpr int kPageMs = 6000;        // 同步页每秒来读一次状态，这么久没来就当它关了
constexpr int kRadioMs = 2000;
constexpr int kSearchMs = 15000;
constexpr int kRetryMs = 2000;       // 断开后
constexpr int kFailedMs = 5000;      // 连不上
constexpr int kRefusedMs = 60000;    // 版本不同，或两台设备之间已有另一条连接
constexpr size_t kMaxLinks = 4;
constexpr int kSlowInterval = 40;    // 单位 1.25 毫秒
constexpr int kCloseVersion = 4;

long long Now() { return static_cast<long long>(GetTickCount64()); }

std::string RadioState(HANDLE quit, bool* can_advertise) {
  try {
    const auto adapter = Await(bt::BluetoothAdapter::GetDefaultAsync(), quit);
    if (!adapter || !adapter.IsLowEnergySupported() || !adapter.IsCentralRoleSupported()) return "none";
    *can_advertise = adapter.IsPeripheralRoleSupported();
    const auto radio = Await(adapter.GetRadioAsync(), quit);
    if (!radio) return "none";
    return radio.State() == radios::RadioState::On ? "on" : "off";
  } catch (const winrt::hresult_error&) {
    return "none";
  }
}

}  // namespace

struct BleSync::Link : std::enable_shared_from_this<Link> {
  Link(const CoreBridge::ManagementApi& a, uint64_t addr, bool rnd, const winrt::guid& id)
      : api(a), address(addr), random(rnd), service_id(id) {}
  ~Link() {
    if (core) api.sync_link_free(core);
  }

  const CoreBridge::ManagementApi& api;
  const uint64_t address;
  const bool random;
  const winrt::guid service_id;
  std::thread thread;
  EventHandle quit;      // 要断开
  EventHandle closed;    // 核心用完了
  std::atomic<int> reason{-1};
  std::atomic<bool> finished{false};   // 线程做完了，由 Loop 收走
  std::atomic<SuzuSyncLink*> core{nullptr};

  bt::BluetoothLEDevice device{nullptr};
  gatt::GattSession session{nullptr};
  gatt::GattDeviceService service{nullptr};
  gatt::GattCharacteristic input{nullptr}, output{nullptr};
  wf::IInspectable fast{nullptr};
  winrt::event_token on_status{}, on_value{};
  std::atomic<bool> writing{false};

  void Down() {
    if (SuzuSyncLink* c = core) api.sync_link_close(c, true);
  }

  gatt::GattCharacteristic Find(const winrt::guid& id) {
    const auto r = Await(service.GetCharacteristicsForUuidAsync(id, bt::BluetoothCacheMode::Uncached), quit.h);
    if (r.Status() != gatt::GattCommunicationStatus::Success || r.Characteristics().Size() == 0)
      throw winrt::hresult_error(E_FAIL);
    return r.Characteristics().GetAt(0);
  }

  // 找到服务和特征并订阅。返回一个包的上限
  int Connect() {
    device = Await(bt::BluetoothLEDevice::FromBluetoothAddressAsync(
                       address, random ? bt::BluetoothAddressType::Random : bt::BluetoothAddressType::Public),
                   quit.h);
    if (!device) throw winrt::hresult_error(E_FAIL);
    session = Await(gatt::GattSession::FromDeviceIdAsync(device.BluetoothDeviceId()), quit.h);
    session.MaintainConnection(true);
    // 不用缓存：对方每次打开同步页都会重建服务，句柄可能变化。刚连上时可能还取不到，重试几次
    for (int i = 0;; i++) {
      const auto r = Await(device.GetGattServicesForUuidAsync(service_id, bt::BluetoothCacheMode::Uncached), quit.h);
      if (r.Status() == gatt::GattCommunicationStatus::Success && r.Services().Size() > 0) {
        service = r.Services().GetAt(0);
        break;
      }
      if (i == 4 || WaitForSingleObject(quit.h, 300) == WAIT_OBJECT_0) throw winrt::hresult_error(E_FAIL);
    }
    input = Find(kInput);
    output = Find(kOutput);
    for (int i = 0; i < 20 && session.MaxPduSize() <= 23; i++) {   // 23 是协商前的默认值
      if (WaitForSingleObject(quit.h, 50) == WAIT_OBJECT_0) break;
    }
    return std::min<int>(session.MaxPduSize() - 3, kMaxPacket);
  }

  void Subscribe() {
    const std::weak_ptr<Link> weak = weak_from_this();
    on_status = device.ConnectionStatusChanged([weak](const bt::BluetoothLEDevice& d, auto&&) {
      const auto self = weak.lock();
      if (self && d.ConnectionStatus() == bt::BluetoothConnectionStatus::Disconnected) self->Down();
    });
    // 先装处理函数再订阅，对方一订阅就会发
    on_value = output.ValueChanged([weak](auto&&, const gatt::GattValueChangedEventArgs& e) {
      const auto self = weak.lock();
      if (!self) return;
      const auto b = e.CharacteristicValue();
      self->api.sync_link_packet(self->core, b.data(), static_cast<int32_t>(b.Length()));
    });
    const auto r = Await(output.WriteClientCharacteristicConfigurationDescriptorAsync(
                             gatt::GattClientCharacteristicConfigurationDescriptorValue::Notify),
                         quit.h);
    if (r != gatt::GattCommunicationStatus::Success) throw winrt::hresult_error(E_FAIL);
  }

  int32_t Send(const uint8_t* data, int32_t size) {
    // 一次交一包。实测同时交多包不会更快
    if (writing.exchange(true)) return 0;
    try {
      const auto op = input.WriteValueAsync(MakeBuffer(data, size), gatt::GattWriteOption::WriteWithoutResponse);
      op.Completed([self = shared_from_this()](const auto& o, wf::AsyncStatus st) {
        bool ok = false;
        try {
          ok = st == wf::AsyncStatus::Completed && o.GetResults() == gatt::GattCommunicationStatus::Success;
        } catch (...) {
        }
        self->writing = false;
        if (ok) self->api.sync_link_ready(self->core);
        else self->Down();
      });
      return 1;
    } catch (...) {
      writing = false;
      return -1;
    }
  }

  // 有的设备（Mac）默认给 60 毫秒的连接间隔，只有 14～22 KB/s，要请求吞吐优先；
  // 安卓默认 30 毫秒，请求了反而慢约四成。所以连上后看实际间隔再定。接口要 Windows 11
  void Speed() {
    try {
      if (fast || device.GetConnectionParameters().ConnectionInterval() < kSlowInterval) return;
      fast = device.RequestPreferredConnectionParameters(
          bt::BluetoothLEPreferredConnectionParameters::ThroughputOptimized());
    } catch (...) {
    }
  }

  // Windows 没有断开的接口，要关掉并放开所有对象
  void Release() {
    const auto quietly = [](auto&& f) {
      try {
        f();
      } catch (...) {
      }
    };
    if (output && on_value) quietly([&] { output.ValueChanged(on_value); });
    if (device && on_status) quietly([&] { device.ConnectionStatusChanged(on_status); });
    for (int i = 0; i < 60 && writing; i++) Sleep(5);   // CLOSE 可能还在系统里
    // 物理连接可能还被别处占着，不取消订阅的话对方不知道这条已经结束。quit 可能已置位，所以另用一个事件
    if (output && on_value && device && device.ConnectionStatus() == bt::BluetoothConnectionStatus::Connected) quietly([&] {
      EventHandle never;
      Await(output.WriteClientCharacteristicConfigurationDescriptorAsync(
                gatt::GattClientCharacteristicConfigurationDescriptorValue::None),
            never.h, 1000);
    });
    if (service) quietly([&] { service.Close(); });
    if (session) quietly([&] {
      session.MaintainConnection(false);
      session.Close();
    });
    if (fast) quietly([&] { fast.as<wf::IClosable>().Close(); });
    if (device) quietly([&] { device.Close(); });
    input = nullptr;
    output = nullptr;
    service = nullptr;
    session = nullptr;
    fast = nullptr;
    device = nullptr;
  }
};

struct BleSync::Scan {
  adv::BluetoothLEAdvertisementWatcher watcher;
  winrt::event_token token{};
  explicit Scan(BleSync* owner) {
    // 服务 UUID 可能在扫描应答里，所以用主动扫描并自己比对
    watcher.ScanningMode(adv::BluetoothLEScanningMode::Active);
    token = watcher.Received([owner](auto&&, const adv::BluetoothLEAdvertisementReceivedEventArgs& e) {
      const bool random = e.BluetoothAddressType() == bt::BluetoothAddressType::Random;
      for (const auto& id : e.Advertisement().ServiceUuids()) {
        if (id == kService || id == kWindowsService) return owner->Found(e.BluetoothAddress(), random, id == kWindowsService);
      }
    });
    watcher.Start();
  }
  ~Scan() {
    try {
      watcher.Received(token);
      watcher.Stop();
    } catch (...) {
    }
  }
  bool Alive() const {
    const auto s = watcher.Status();
    return s == adv::BluetoothLEAdvertisementWatcherStatus::Created ||
           s == adv::BluetoothLEAdvertisementWatcherStatus::Started;
  }
};

BleSync::BleSync(const CoreBridge::ManagementApi& api, SuzuSync* sync, std::function<bool()> in_use, std::function<void()> on_left)
    : api_(api), sync_(sync), in_use_(std::move(in_use)), on_left_(std::move(on_left)), quit_event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
  thread_ = std::thread([this] { Loop(); });
}

BleSync::~BleSync() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    quit_ = true;
  }
  SetEvent(quit_event_);
  cv_.notify_all();
  thread_.join();
  CloseHandle(quit_event_);
}

void BleSync::KeepAlive() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    const long long now = Now();
    if (now >= active_until_) opened_ = now;
    active_until_ = now + kPageMs;
  }
  cv_.notify_all();
}

void BleSync::Leave() {
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (!active_until_) return;
    active_until_ = 0;
  }
  cv_.notify_all();
}

std::string BleSync::State() {
  std::lock_guard<std::mutex> lk(mu_);
  return state_;
}

bool BleSync::Searching() {
  std::lock_guard<std::mutex> lk(mu_);
  return (state_ == "on" || state_.empty()) && Now() - opened_ < kSearchMs;
}

bool BleSync::Visible() {
  std::lock_guard<std::mutex> lk(mu_);
  return can_advertise_;
}

void BleSync::Found(uint64_t address, bool random, bool windows) {
  {
    std::lock_guard<std::mutex> lk(mu_);
    if (quit_ || links_.size() >= kMaxLinks || links_.count(address)) return;
    const auto it = not_before_.find(address);
    if (it != not_before_.end() && it->second > Now()) return;
    links_[address] = std::make_shared<Link>(api_, address, random, windows ? kWindowsService : kService);   // 线程由 Loop 启动，也由它收
  }
  cv_.notify_all();
}

void BleSync::Loop() {
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  std::unique_ptr<Scan> scan;
  std::shared_ptr<BlePeripheral> server;
  long long checked = 0, server_after = 0;
  bool was_open = false;
  std::unique_lock<std::mutex> lk(mu_);
  while (true) {
    const bool open = !quit_ && Now() < active_until_;
    lk.unlock();
    if (was_open && !open) on_left_();
    was_open = open;
    const bool keep = open || (scan && in_use_());
    std::string state;
    bool can_advertise = true;
    if (open && (!checked || Now() - checked >= kRadioMs)) {
      state = RadioState(quit_event_, &can_advertise);
      checked = Now();
    }
    if (!keep) checked = 0;   // 下次打开时马上重新查
    lk.lock();
    if (!state.empty()) {
      state_ = state;
      if (state == "on") can_advertise_ = can_advertise;
    }
    const bool on = keep && !quit_ && state_ == "on";
    const bool serve = on && can_advertise_;
    std::vector<std::shared_ptr<Link>> done;
    for (auto it = links_.begin(); it != links_.end();) {
      const auto link = it->second;
      if (!link->thread.joinable()) {
        if (on) {
          link->thread = std::thread([this, link] { RunLink(link); });
        } else {
          it = links_.erase(it);
          continue;
        }
      }
      if (!on) SetEvent(link->quit.h);
      if (link->finished) {
        done.push_back(link);
        it = links_.erase(it);
        continue;
      }
      ++it;
    }
    const bool finish = quit_ && links_.empty();
    lk.unlock();
    for (auto& link : done) link->thread.join();
    done.clear();
    try {
      if (scan && (!on || !scan->Alive())) scan.reset();
      if (on && !scan) scan = std::make_unique<Scan>(this);
    } catch (const winrt::hresult_error& e) {
      scan.reset();
      Log("scan_failed", e.code());
    }
    if (server && (!serve || !server->Alive())) {
      server_after = Now() + kFailedMs;   // 系统停掉的，过一会儿再试
      server->Stop();
      server.reset();
    }
    if (server) server->Reap();
    if (!serve) server_after = 0;
    if (serve && !server && Now() >= server_after) {
      server = std::make_shared<BlePeripheral>(api_, sync_);
      try {
        server->Start(quit_event_);
      } catch (const winrt::hresult_error& e) {   // 不影响连手机和 Mac
        Log("advertise_failed", e.code());
        server->Stop();
        server.reset();
        server_after = Now() + kFailedMs;
      }
    }
    lk.lock();
    if (finish) break;
    if (quit_ || on || !links_.empty()) cv_.wait_for(lk, std::chrono::milliseconds(500));
    else if (keep) cv_.wait_for(lk, std::chrono::milliseconds(kRadioMs));
    else cv_.wait(lk);
  }
}

void BleSync::RunLink(const std::shared_ptr<Link>& link) {
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  int wait = kFailedMs;
  try {
    const int packet = link->Connect();
    SuzuSyncLink* core = nullptr;
    const SuzuStatus st = api_.sync_link_open(
        sync_, true, packet,
        [](void* user, const uint8_t* data, int32_t size) { return static_cast<Link*>(user)->Send(data, size); },
        [](void* user, int32_t reason) {
          auto* l = static_cast<Link*>(user);
          l->reason = reason;
          SetEvent(l->closed.h);
        },
        link.get(), &core);
    if (st != SUZU_OK) throw winrt::hresult_error(E_FAIL);
    link->core = core;
    bool subscribed = false;
    try {
      link->Subscribe();
      subscribed = true;
      api_.sync_link_start(core);
      Log("connected", packet);
    } catch (...) {
      api_.sync_link_close(core, true);
    }
    // 连上约两秒后系统才定下连接间隔
    const HANDLE hs[] = {link->closed.h, link->quit.h};
    DWORD w = WaitForMultipleObjects(2, hs, FALSE, 2000);
    if (w == WAIT_TIMEOUT) {
      link->Speed();
      w = WaitForMultipleObjects(2, hs, FALSE, INFINITE);
    }
    if (w == WAIT_OBJECT_0 + 1) api_.sync_link_close(core, false);
    WaitForSingleObject(link->closed.h, INFINITE);
    const int reason = link->reason;
    if (subscribed) wait = reason == SUZU_SYNC_LINK_DUPLICATE || reason == kCloseVersion ? kRefusedMs : kRetryMs;
    Log("closed", reason);
  } catch (const winrt::hresult_error& e) {
    Log("connect_failed", e.code());
  } catch (...) {
    Log("connect_failed");
  }
  link->Release();
  {
    std::lock_guard<std::mutex> lk(mu_);
    not_before_[link->address] = Now() + wait;
    link->finished = true;
  }
  cv_.notify_all();
}

}  // namespace suzu::win::server
