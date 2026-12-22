#pragma once

// 蓝牙同步两个角色共用的部分。只给 ble_*.cpp 用：C++/WinRT 的头文件很大。

#include <windows.h>

#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

namespace suzu::win::server::ble {

namespace wf = winrt::Windows::Foundation;
namespace bt = winrt::Windows::Devices::Bluetooth;
namespace gatt = winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
namespace streams = winrt::Windows::Storage::Streams;

// 见 suzu_core.h 的 suzu_sync_link_*
constexpr winrt::guid kService{0x7062DE7D, 0xEDB9, 0x4225, {0xA2, 0xE3, 0xC5, 0x43, 0x71, 0xB9, 0x71, 0x4C}};
// Windows 当外设时另用一个，只有 Windows 会去连：手机与 Mac 本来就等 Windows 来连，不用再反过来连一次
constexpr winrt::guid kWindowsService{0xD747AC2E, 0x9D2A, 0x4E0F, {0x99, 0xDF, 0xFF, 0x43, 0x0E, 0xA7, 0x96, 0x30}};
constexpr winrt::guid kInput{0x3EA2051B, 0x9A9B, 0x47B3, {0xA1, 0x20, 0xDC, 0x1E, 0xD3, 0x27, 0xCC, 0xB1}};
constexpr winrt::guid kOutput{0xFC49797B, 0xD17A, 0x431C, {0xAA, 0x87, 0xF1, 0x1A, 0x28, 0xC2, 0xC0, 0x29}};

constexpr int kStepMs = 10000;       // 建立连接的每一步
constexpr int kMaxPacket = 512;

struct EventHandle {
  HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  EventHandle() = default;
  ~EventHandle() { CloseHandle(h); }
  EventHandle(const EventHandle&) = delete;
  EventHandle& operator=(const EventHandle&) = delete;
};

// 等异步操作。超时或 quit 时取消并抛异常
template <typename Op>
auto Await(const Op& op, HANDLE quit, int ms = kStepMs) {
  auto done = std::make_shared<EventHandle>();
  op.Completed([done](auto&&, auto&&) { SetEvent(done->h); });
  const HANDLE hs[] = {done->h, quit};
  if (WaitForMultipleObjects(2, hs, FALSE, static_cast<DWORD>(ms)) != WAIT_OBJECT_0) {
    op.Cancel();
    throw winrt::hresult_canceled();
  }
  return op.GetResults();
}

inline streams::Buffer MakeBuffer(const uint8_t* data, int32_t size) {
  streams::Buffer buf(static_cast<uint32_t>(size));
  std::memcpy(buf.data(), data, static_cast<size_t>(size));
  buf.Length(static_cast<uint32_t>(size));
  return buf;
}

inline void Log(const char* what, long code = 0) {
  std::fprintf(stderr, "[suzu_server] stage=ble %s code=%ld\n", what, code);
  std::fflush(stderr);
}

}  // namespace suzu::win::server::ble
