#include <suzu/win/transport/pipe_server.h>

#include "pipe_io.h"

#include <sddl.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace suzu::win::transport {

namespace {

bool CreateOwnerOnlySecurityDescriptor(PSECURITY_DESCRIPTOR* out_sd) {
  std::wstring sid;
  if (!GetCurrentUserSid(sid)) {
    return false;
  }
  // Grant generic all only to the current user SID.
  const std::wstring sddl = L"D:(A;;GA;;;" + sid + L")";
  return ConvertStringSecurityDescriptorToSecurityDescriptorW(
             sddl.c_str(), SDDL_REVISION_1, out_sd, nullptr) != FALSE;
}

}  // namespace

PipeConnection::PipeConnection(void* raw_handle,
                               uint32_t client_pid,
                               uint32_t client_session_id)
    : handle_(raw_handle),
      client_pid_(client_pid),
      client_session_id_(client_session_id) {}

PipeConnection::~PipeConnection() { Close(); }

TransportStatus PipeConnection::RecvFrame(protocol::Frame& out_frame,
                                          uint32_t timeout_ms) {
  return detail::RecvFrameOverlapped(static_cast<HANDLE>(handle_), decoder_,
                                     out_frame, timeout_ms);
}

TransportStatus PipeConnection::SendFrame(uint16_t message_type,
                                          uint32_t request_id,
                                          const std::vector<uint8_t>& payload,
                                          uint32_t timeout_ms) {
  std::vector<uint8_t> wire;
  if (protocol::EncodeFrame(message_type, request_id, payload, wire) !=
      protocol::ErrorCode::kOk) {
    return TransportStatus::kProtocolError;
  }
  return detail::WriteAllOverlapped(static_cast<HANDLE>(handle_), wire.data(),
                                    wire.size(), timeout_ms);
}

void PipeConnection::Close() {
  if (handle_ != nullptr) {
    DisconnectNamedPipe(static_cast<HANDLE>(handle_));
    CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
  }
}

PipeServer::PipeServer() {
  stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

PipeServer::~PipeServer() {
  RequestStop();
  if (stop_event_ != nullptr) {
    CloseHandle(static_cast<HANDLE>(stop_event_));
    stop_event_ = nullptr;
  }
}

void PipeServer::RequestStop() {
  if (stop_event_ != nullptr) {
    SetEvent(static_cast<HANDLE>(stop_event_));
  }
}

TransportStatus PipeServer::Run(const std::wstring& pipe_name,
                                ConnectionHandler handler,
                                std::function<void()> on_ready) {
  if (pipe_name.empty() || !handler || stop_event_ == nullptr) {
    return TransportStatus::kInvalidArgument;
  }

  ResetEvent(static_cast<HANDLE>(stop_event_));

  PSECURITY_DESCRIPTOR sd = nullptr;
  SECURITY_ATTRIBUTES sa{};
  SECURITY_ATTRIBUTES* sa_ptr = nullptr;
  if (CreateOwnerOnlySecurityDescriptor(&sd)) {
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;
    sa_ptr = &sa;
  }

  const uint32_t server_session_id = GetCurrentSessionId();
  HANDLE connect_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (connect_ev == nullptr) {
    if (sd != nullptr) LocalFree(sd);
    return TransportStatus::kIoError;
  }

  std::vector<std::thread> workers;
  bool notified_ready = false;

  for (;;) {
    HANDLE pipe = CreateNamedPipeW(
        pipe_name.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT |
            PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES,
        65536,
        65536,
        0,
        sa_ptr);
    if (pipe == INVALID_HANDLE_VALUE) {
      break;
    }

    if (!notified_ready) {
      notified_ready = true;
      if (on_ready) {
        on_ready();
      }
    }

    ResetEvent(connect_ev);
    OVERLAPPED ov{};
    ov.hEvent = connect_ev;
    BOOL connected = ConnectNamedPipe(pipe, &ov);
    if (!connected) {
      const DWORD err = GetLastError();
      if (err == ERROR_IO_PENDING) {
        HANDLE waits[2] = {static_cast<HANDLE>(stop_event_), connect_ev};
        const DWORD wait_res = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (wait_res == WAIT_OBJECT_0) {
          CancelIoEx(pipe, &ov);
          CloseHandle(pipe);
          break;
        }
        DWORD dummy = 0;
        if (!GetOverlappedResult(pipe, &ov, &dummy, FALSE)) {
          CloseHandle(pipe);
          continue;
        }
      } else if (err != ERROR_PIPE_CONNECTED) {
        CloseHandle(pipe);
        continue;
      }
    }

    ULONG client_pid = 0;
    DWORD client_session = 0;
    if (!GetNamedPipeClientProcessId(pipe, &client_pid) ||
        !ProcessIdToSessionId(client_pid, &client_session) ||
        client_session != server_session_id) {
      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
      continue;
    }

    workers.emplace_back(
        [pipe, client_pid, client_session, handler]() {
          PipeConnection conn(pipe, static_cast<uint32_t>(client_pid),
                              static_cast<uint32_t>(client_session));
          handler(conn);
        });
  }

  for (auto& t : workers) {
    if (t.joinable()) {
      t.join();
    }
  }

  CloseHandle(connect_ev);
  if (sd != nullptr) {
    LocalFree(sd);
  }
  return TransportStatus::kOk;
}

}  // namespace suzu::win::transport
