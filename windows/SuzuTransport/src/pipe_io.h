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

inline DWORD WaitForIoOrStop(HANDLE io_event,
                             HANDLE stop_event,
                             DWORD timeout_ms) {
  if (stop_event == nullptr) {
    return WaitForSingleObject(io_event, timeout_ms);
  }
  HANDLE handles[2] = {stop_event, io_event};
  return WaitForMultipleObjects(2, handles, FALSE, timeout_ms);
}

inline TransportStatus WriteAllOverlapped(HANDLE pipe,
                                          const uint8_t* data,
                                          size_t size,
                                          uint32_t timeout_ms,
                                          HANDLE stop_event = nullptr) {
  if (pipe == nullptr || pipe == INVALID_HANDLE_VALUE) {
    return TransportStatus::kDisconnected;
  }
  if (stop_event != nullptr && WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) {
    return TransportStatus::kStopped;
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
        const DWORD wait = WaitForIoOrStop(ev, stop_event, timeout_ms);
        const bool stopped = (stop_event != nullptr && wait == WAIT_OBJECT_0);
        const bool io_done =
            (stop_event == nullptr) ? (wait == WAIT_OBJECT_0)
                                    : (wait == WAIT_OBJECT_0 + 1);
        if (stopped || wait == WAIT_TIMEOUT) {
          CancelIoEx(pipe, &ov);
          GetOverlappedResult(pipe, &ov, &written, TRUE);
          CloseHandle(ev);
          return stopped ? TransportStatus::kStopped : TransportStatus::kTimeout;
        }
        if (!io_done || !GetOverlappedResult(pipe, &ov, &written, FALSE)) {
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
                                           uint32_t timeout_ms,
                                           HANDLE stop_event = nullptr,
                                           bool pump_messages = false) {
  if (pipe == nullptr || pipe == INVALID_HANDLE_VALUE) {
    return TransportStatus::kDisconnected;
  }
  if (stop_event != nullptr && WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) {
    return TransportStatus::kStopped;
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
    DWORD remaining = INFINITE;
    if (timeout_ms != INFINITE) {
      const ULONGLONG elapsed = GetTickCount64() - start_tick;
      if (elapsed >= timeout_ms) {
        CloseHandle(ev);
        return TransportStatus::kTimeout;
      }
      remaining = static_cast<DWORD>(timeout_ms - elapsed);
    }

    ResetEvent(ev);
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD bytes_read = 0;
    BOOL ok = ReadFile(pipe, buf, sizeof(buf), &bytes_read, &ov);
    if (!ok) {
      const DWORD err = GetLastError();
      if (err == ERROR_IO_PENDING) {
        DWORD wait;
        if (pump_messages && stop_event && timeout_ms == INFINITE) {
          // Only the renderer owns a message-only window. Never pump a TIP
          // or input thread while it waits for a synchronous key response.
          HANDLE handles[] = {stop_event, ev};
          for (;;) {
            wait = MsgWaitForMultipleObjectsEx(2, handles, INFINITE, QS_ALLINPUT,
                                               MWMO_INPUTAVAILABLE);
            if (wait != WAIT_OBJECT_0 + 2) break;
            MSG msg{};
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
          }
          if (wait == WAIT_FAILED) wait = WAIT_TIMEOUT;  // cancel and drain
        } else {
          wait = WaitForIoOrStop(ev, stop_event, remaining);
        }
        const bool stopped = (stop_event != nullptr && wait == WAIT_OBJECT_0);
        const bool io_done =
            (stop_event == nullptr) ? (wait == WAIT_OBJECT_0)
                                    : (wait == WAIT_OBJECT_0 + 1);
        if (stopped || wait == WAIT_TIMEOUT) {
          CancelIoEx(pipe, &ov);
          // Always drain the cancelled overlapped result before buf goes out of scope.
          // Callers MUST treat timeout/stop as fatal to stream framing and close the pipe.
          GetOverlappedResult(pipe, &ov, &bytes_read, TRUE);
          CloseHandle(ev);
          return stopped ? TransportStatus::kStopped : TransportStatus::kTimeout;
        }
        if (!io_done || !GetOverlappedResult(pipe, &ov, &bytes_read, FALSE)) {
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
