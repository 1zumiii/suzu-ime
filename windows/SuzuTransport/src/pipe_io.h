#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>

#include <suzu/win/protocol/frame.h>
#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::transport::detail {

inline TransportStatus WriteAllOverlapped(HANDLE pipe,
                                          const uint8_t* data,
                                          size_t size,
                                          uint32_t timeout_ms) {
  if (pipe == nullptr || pipe == INVALID_HANDLE_VALUE) {
    return TransportStatus::kDisconnected;
  }
  HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (ev == nullptr) {
    return TransportStatus::kIoError;
  }

  size_t total = 0;
  while (total < size) {
    ResetEvent(ev);
    OVERLAPPED ov{};
    ov.hEvent = ev;
    const DWORD chunk = static_cast<DWORD>(
        (size - total) > 65536u ? 65536u : (size - total));
    DWORD written = 0;
    BOOL ok = WriteFile(pipe, data + total, chunk, &written, &ov);
    if (!ok) {
      const DWORD err = GetLastError();
      if (err == ERROR_IO_PENDING) {
        const DWORD wait = WaitForSingleObject(ev, timeout_ms);
        if (wait == WAIT_TIMEOUT) {
          CancelIoEx(pipe, &ov);
          GetOverlappedResult(pipe, &ov, &written, TRUE);
          CloseHandle(ev);
          return TransportStatus::kTimeout;
        }
        if (wait != WAIT_OBJECT_0 || !GetOverlappedResult(pipe, &ov, &written, FALSE)) {
          const DWORD ov_err = GetLastError();
          CloseHandle(ev);
          if (ov_err == ERROR_BROKEN_PIPE || ov_err == ERROR_NO_DATA ||
              ov_err == ERROR_PIPE_NOT_CONNECTED) {
            return TransportStatus::kDisconnected;
          }
          return TransportStatus::kIoError;
        }
      } else {
        CloseHandle(ev);
        if (err == ERROR_BROKEN_PIPE || err == ERROR_NO_DATA ||
            err == ERROR_PIPE_NOT_CONNECTED) {
          return TransportStatus::kDisconnected;
        }
        return TransportStatus::kIoError;
      }
    }
    if (written == 0) {
      CloseHandle(ev);
      return TransportStatus::kDisconnected;
    }
    total += written;
  }

  CloseHandle(ev);
  return TransportStatus::kOk;
}

inline TransportStatus RecvFrameOverlapped(HANDLE pipe,
                                           protocol::FrameDecoder& decoder,
                                           protocol::Frame& out_frame,
                                           uint32_t timeout_ms) {
  if (pipe == nullptr || pipe == INVALID_HANDLE_VALUE) {
    return TransportStatus::kDisconnected;
  }
  if (auto ready = decoder.PopFrame()) {
    out_frame = std::move(*ready);
    return TransportStatus::kOk;
  }

  HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (ev == nullptr) {
    return TransportStatus::kIoError;
  }

  const ULONGLONG start_tick = GetTickCount64();
  uint8_t buf[4096];

  for (;;) {
    const ULONGLONG elapsed = GetTickCount64() - start_tick;
    if (timeout_ms != INFINITE && elapsed >= timeout_ms) {
      CloseHandle(ev);
      return TransportStatus::kTimeout;
    }
    const DWORD remaining =
        (timeout_ms == INFINITE)
            ? INFINITE
            : static_cast<DWORD>(timeout_ms - elapsed);

    ResetEvent(ev);
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD bytes_read = 0;
    BOOL ok = ReadFile(pipe, buf, sizeof(buf), &bytes_read, &ov);
    if (!ok) {
      const DWORD err = GetLastError();
      if (err == ERROR_IO_PENDING) {
        const DWORD wait = WaitForSingleObject(ev, remaining);
        if (wait == WAIT_TIMEOUT) {
          CancelIoEx(pipe, &ov);
          GetOverlappedResult(pipe, &ov, &bytes_read, TRUE);
          CloseHandle(ev);
          return TransportStatus::kTimeout;
        }
        if (wait != WAIT_OBJECT_0 ||
            !GetOverlappedResult(pipe, &ov, &bytes_read, FALSE)) {
          const DWORD ov_err = GetLastError();
          CloseHandle(ev);
          if (ov_err == ERROR_BROKEN_PIPE || ov_err == ERROR_PIPE_NOT_CONNECTED ||
              ov_err == ERROR_HANDLE_EOF) {
            return TransportStatus::kDisconnected;
          }
          return TransportStatus::kIoError;
        }
      } else {
        CloseHandle(ev);
        if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED ||
            err == ERROR_HANDLE_EOF) {
          return TransportStatus::kDisconnected;
        }
        return TransportStatus::kIoError;
      }
    }

    if (bytes_read == 0) {
      CloseHandle(ev);
      return TransportStatus::kDisconnected;
    }

    const protocol::ErrorCode feed_err = decoder.Feed(buf, bytes_read);
    if (feed_err != protocol::ErrorCode::kOk) {
      CloseHandle(ev);
      return TransportStatus::kProtocolError;
    }

    if (auto ready = decoder.PopFrame()) {
      out_frame = std::move(*ready);
      CloseHandle(ev);
      return TransportStatus::kOk;
    }
  }
}

}  // namespace suzu::win::transport::detail
