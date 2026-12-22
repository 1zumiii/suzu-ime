#include <algorithm>
#include <suzu/win/transport/pipe_client.h>

#include "pipe_io.h"

#include <aclapi.h>
#include <sddl.h>

namespace suzu::win::transport {

namespace {

// 管道对象的所有者 SID。服务端创建管道时把所有者写成自己的用户 SID；别的用户
// 抢注同名管道时，所有者只能是他自己。
bool GetPipeOwnerSid(HANDLE pipe, std::wstring& out_sid) {
  PSID owner = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION,
                      &owner, nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS ||
      owner == nullptr) {
    if (sd != nullptr) LocalFree(sd);
    return false;
  }
  LPWSTR str = nullptr;
  const bool ok = ConvertSidToStringSidW(owner, &str) != FALSE;
  if (ok) {
    out_sid.assign(str);
    LocalFree(str);
  }
  LocalFree(sd);
  return ok;
}

bool VerifyServerIdentity(HANDLE pipe) {
  ULONG server_pid = 0;
  if (!GetNamedPipeServerProcessId(pipe, &server_pid) || server_pid == 0) {
    return false;
  }
  DWORD server_session = 0;
  if (ProcessIdToSessionId(server_pid, &server_session) &&
      server_session != GetCurrentSessionId()) {
    return false;
  }
  std::wstring expected_sid;
  if (!GetCurrentUserSid(expected_sid)) {
    return false;
  }
  std::wstring server_sid;
  if (GetProcessUserSid(static_cast<uint32_t>(server_pid), server_sid)) {
    return expected_sid == server_sid;
  }
  // AppContainer 与低完整性进程打不开服务进程，改查管道所有者。
  return GetPipeOwnerSid(pipe, server_sid) && expected_sid == server_sid;
}

}  // namespace

struct PipeClient::AsyncRead {
  OVERLAPPED ov{};
  HANDLE event = nullptr;
  HANDLE wait = nullptr;
  HWND hwnd = nullptr;
  UINT msg = 0;
  bool reading = false;
  uint8_t buf[4096];

  static void CALLBACK Notify(void* self, BOOLEAN) {
    const auto* a = static_cast<const AsyncRead*>(self);
    PostMessageW(a->hwnd, a->msg, 0, 0);
  }
};

PipeClient::PipeClient() = default;

PipeClient::~PipeClient() { Close(); }

TransportStatus PipeClient::Connect(const std::wstring& pipe_name,
                                    uint32_t timeout_ms,
                                    uint32_t not_found_ms) {
  Close();
  if (pipe_name.empty()) {
    return TransportStatus::kInvalidArgument;
  }

  const ULONGLONG start = GetTickCount64();
  const ULONGLONG deadline =
      (timeout_ms == INFINITE) ? ~0ull : (start + timeout_ms);
  const ULONGLONG not_found_deadline =
      (not_found_ms == 0xFFFFFFFFu) ? deadline
                                    : std::min<ULONGLONG>(deadline, start + not_found_ms);

  for (;;) {
    HANDLE h = CreateFileW(
        pipe_name.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
        nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      if (!VerifyServerIdentity(h)) {
        CloseHandle(h);
        return TransportStatus::kAccessDenied;
      }
      handle_ = h;
      decoder_.Reset();
      return TransportStatus::kOk;
    }

    const DWORD err = GetLastError();
    if (err == ERROR_ACCESS_DENIED) {
      return TransportStatus::kAccessDenied;
    }
    if (err == ERROR_PIPE_BUSY) {
      const ULONGLONG now = GetTickCount64();
      if (now >= deadline) {
        return TransportStatus::kTimeout;
      }
      const DWORD wait = static_cast<DWORD>(
          (deadline - now) > 100u ? 100u : (deadline - now));
      WaitNamedPipeW(pipe_name.c_str(), wait);
      continue;
    }
    if (err == ERROR_FILE_NOT_FOUND) {
      const ULONGLONG now = GetTickCount64();
      if (now >= not_found_deadline) {
        return TransportStatus::kConnectFailed;
      }
      Sleep(20);
      continue;
    }
    return TransportStatus::kConnectFailed;
  }
}

void PipeClient::Close() {
  if (async_ != nullptr) {
    // 先等通知回调退出，再收回未完成的读取：之后缓冲区和窗口句柄都可以安全释放。
    if (async_->wait != nullptr) UnregisterWaitEx(async_->wait, INVALID_HANDLE_VALUE);
    if (async_->reading) {
      DWORD n = 0;
      CancelIoEx(static_cast<HANDLE>(handle_), &async_->ov);
      GetOverlappedResult(static_cast<HANDLE>(handle_), &async_->ov, &n, TRUE);
    }
    if (async_->event != nullptr) CloseHandle(async_->event);
    async_.reset();
  }
  if (handle_ != nullptr) {
    CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
  }
  decoder_.Reset();
}

bool PipeClient::IsConnected() const noexcept { return handle_ != nullptr; }

bool PipeClient::IsPeerAlive() const noexcept {
  if (handle_ == nullptr) return false;
  DWORD avail = 0;
  // 对端关闭后返回 FALSE（ERROR_BROKEN_PIPE）；不读取、不改变管道里的数据。
  return PeekNamedPipe(static_cast<HANDLE>(handle_), nullptr, 0, nullptr, &avail, nullptr) != FALSE;
}

TransportStatus PipeClient::SendRaw(const uint8_t* data,
                                    size_t size,
                                    uint32_t timeout_ms) {
  if (!IsConnected()) {
    return TransportStatus::kDisconnected;
  }
  const TransportStatus st = detail::WriteAllOverlapped(
      static_cast<HANDLE>(handle_), data, size, timeout_ms);
  if (st != TransportStatus::kOk) {
    Close();
  }
  return st;
}

TransportStatus PipeClient::SendFrame(uint16_t message_type,
                                      uint32_t request_id,
                                      const std::vector<uint8_t>& payload,
                                      uint32_t timeout_ms) {
  std::vector<uint8_t> wire;
  if (protocol::EncodeFrame(message_type, request_id, payload, wire) !=
      protocol::ErrorCode::kOk) {
    return TransportStatus::kProtocolError;
  }
  return SendRaw(wire.data(), wire.size(), timeout_ms);
}

TransportStatus PipeClient::RecvFrame(protocol::Frame& out_frame,
                                      uint32_t timeout_ms) {
  if (!IsConnected()) {
    return TransportStatus::kDisconnected;
  }
  const TransportStatus st = detail::RecvFrameOverlapped(
      static_cast<HANDLE>(handle_), decoder_, out_frame, timeout_ms);
  if (st != TransportStatus::kOk) {
    // Closing on timeout or protocol/IO error guarantees no misaligned stream reuse.
    Close();
  }
  return st;
}

bool PipeClient::ArmRead() {
  AsyncRead& a = *async_;
  a.ov = OVERLAPPED{};
  a.ov.hEvent = a.event;
  // 立即读完时系统同样会置位事件，与挂起的情形走同一条路。
  a.reading = ReadFile(static_cast<HANDLE>(handle_), a.buf, sizeof(a.buf), nullptr, &a.ov) ||
              GetLastError() == ERROR_IO_PENDING;
  return a.reading;
}

TransportStatus PipeClient::StartAsyncRecv(void* hwnd, uint32_t msg) {
  if (!IsConnected()) return TransportStatus::kDisconnected;
  if (async_ != nullptr) return TransportStatus::kInvalidArgument;
  async_ = std::make_unique<AsyncRead>();
  async_->hwnd = static_cast<HWND>(hwnd);
  async_->msg = msg;
  async_->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (async_->event == nullptr ||
      !RegisterWaitForSingleObject(&async_->wait, async_->event, &AsyncRead::Notify, async_.get(),
                                   INFINITE, WT_EXECUTEINWAITTHREAD)) {
    async_->wait = nullptr;
    Close();
    return TransportStatus::kIoError;
  }
  if (!ArmRead()) {
    Close();
    return TransportStatus::kDisconnected;
  }
  return TransportStatus::kOk;
}

TransportStatus PipeClient::TryRecvFrame(protocol::Frame& out_frame) {
  if (!IsConnected() || async_ == nullptr) return TransportStatus::kDisconnected;
  for (;;) {
    if (auto ready = decoder_.PopFrame()) {
      out_frame = std::move(*ready);
      return TransportStatus::kOk;
    }
    AsyncRead& a = *async_;
    if (a.reading && !HasOverlappedIoCompleted(&a.ov)) return TransportStatus::kTimeout;
    DWORD n = 0;
    const bool ok = a.reading &&
                    GetOverlappedResult(static_cast<HANDLE>(handle_), &a.ov, &n, FALSE) && n != 0;
    a.reading = false;
    if (!ok) {
      Close();
      return TransportStatus::kDisconnected;
    }
    if (decoder_.Feed(a.buf, n) != protocol::ErrorCode::kOk) {
      Close();
      return TransportStatus::kProtocolError;
    }
    ArmRead();  // 失败说明对端已断开；先交出已收到的帧，下次调用再报告
  }
}

}  // namespace suzu::win::transport
