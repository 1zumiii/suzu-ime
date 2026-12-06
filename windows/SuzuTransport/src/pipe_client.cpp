#include <suzu/win/transport/pipe_client.h>

#include "pipe_io.h"

namespace suzu::win::transport {

PipeClient::PipeClient() = default;

PipeClient::~PipeClient() { Close(); }

TransportStatus PipeClient::Connect(const std::wstring& pipe_name,
                                    uint32_t timeout_ms) {
  Close();
  if (pipe_name.empty()) {
    return TransportStatus::kInvalidArgument;
  }

  const ULONGLONG deadline =
      (timeout_ms == INFINITE) ? ~0ull : (GetTickCount64() + timeout_ms);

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
      if (now >= deadline) {
        return TransportStatus::kConnectFailed;
      }
      Sleep(20);
      continue;
    }
    return TransportStatus::kConnectFailed;
  }
}

void PipeClient::Close() {
  if (handle_ != nullptr) {
    CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
  }
  decoder_.Reset();
}

bool PipeClient::IsConnected() const noexcept { return handle_ != nullptr; }

TransportStatus PipeClient::SendRaw(const uint8_t* data,
                                    size_t size,
                                    uint32_t timeout_ms) {
  if (!IsConnected()) {
    return TransportStatus::kDisconnected;
  }
  return detail::WriteAllOverlapped(static_cast<HANDLE>(handle_), data, size,
                                    timeout_ms);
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
  return detail::RecvFrameOverlapped(static_cast<HANDLE>(handle_), decoder_,
                                     out_frame, timeout_ms);
}

}  // namespace suzu::win::transport
