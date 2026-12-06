#include <suzu/win/transport/pipe_server.h>

#include "pipe_io.h"

#include <sddl.h>

#include <atomic>
#include <list>
#include <memory>
#include <mutex>
#include <thread>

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

bool GetTokenUserSidLocal(HANDLE token, std::wstring& out_sid) {
  DWORD needed = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
  if (needed == 0) {
    return false;
  }
  std::vector<uint8_t> buf(needed);
  if (!GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
    return false;
  }
  auto* token_user = reinterpret_cast<TOKEN_USER*>(buf.data());
  LPWSTR sid_str = nullptr;
  if (!ConvertSidToStringSidW(token_user->User.Sid, &sid_str)) {
    return false;
  }
  out_sid.assign(sid_str);
  LocalFree(sid_str);
  return true;
}

bool GetPipeClientUserSid(HANDLE pipe, std::wstring& out_sid) {
  if (!ImpersonateNamedPipeClient(pipe)) {
    return false;
  }
  HANDLE token = nullptr;
  const bool opened =
      OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token) != FALSE;
  RevertToSelf();
  if (!opened || token == nullptr) {
    return false;
  }
  const bool ok = GetTokenUserSidLocal(token, out_sid);
  CloseHandle(token);
  return ok;
}

struct WorkerSlot {
  std::thread thread;
  std::atomic<bool> done{false};
};

}  // namespace

PipeConnection::PipeConnection(void* raw_handle,
                               void* stop_event,
                               uint32_t client_pid,
                               uint32_t client_session_id)
    : handle_(raw_handle),
      stop_event_(stop_event),
      client_pid_(client_pid),
      client_session_id_(client_session_id) {}

PipeConnection::~PipeConnection() { Close(); }

bool PipeConnection::IsStopRequested() const noexcept {
  return stop_event_ != nullptr &&
         WaitForSingleObject(static_cast<HANDLE>(stop_event_), 0) ==
             WAIT_OBJECT_0;
}

TransportStatus PipeConnection::RecvFrame(protocol::Frame& out_frame,
                                          uint32_t timeout_ms) {
  const TransportStatus st = detail::RecvFrameOverlapped(
      static_cast<HANDLE>(handle_), decoder_, out_frame, timeout_ms,
      static_cast<HANDLE>(stop_event_));
  if (st != TransportStatus::kOk) {
    Close();
  }
  return st;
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
  const TransportStatus st = detail::WriteAllOverlapped(
      static_cast<HANDLE>(handle_), wire.data(), wire.size(), timeout_ms,
      static_cast<HANDLE>(stop_event_));
  if (st != TransportStatus::kOk) {
    Close();
  }
  return st;
}

void PipeConnection::Close() {
  if (handle_ != nullptr) {
    DisconnectNamedPipe(static_cast<HANDLE>(handle_));
    CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
  }
}

PipeServer::PipeServer(size_t max_connections)
    : max_connections_(max_connections == 0 ? kDefaultMaxConnections
                                            : max_connections) {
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

  // Respect any stop requested before Run() started (avoids racing with sibling endpoints).
  if (WaitForSingleObject(static_cast<HANDLE>(stop_event_), 0) == WAIT_OBJECT_0) {
    return TransportStatus::kOk;
  }

  // Fail closed: never fall back to a default DACL if owner-only ACL creation fails.
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (!CreateOwnerOnlySecurityDescriptor(&sd) || sd == nullptr) {
    return TransportStatus::kAccessDenied;
  }

  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.lpSecurityDescriptor = sd;
  sa.bInheritHandle = FALSE;

  std::wstring server_sid;
  if (!GetCurrentUserSid(server_sid)) {
    LocalFree(sd);
    return TransportStatus::kAccessDenied;
  }
  const uint32_t server_session_id = GetCurrentSessionId();

  HANDLE connect_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (connect_ev == nullptr) {
    LocalFree(sd);
    return TransportStatus::kIoError;
  }

  std::list<std::unique_ptr<WorkerSlot>> workers;
  auto reap_finished = [&workers]() {
    for (auto it = workers.begin(); it != workers.end();) {
      if ((*it)->done.load(std::memory_order_acquire)) {
        if ((*it)->thread.joinable()) {
          (*it)->thread.join();
        }
        it = workers.erase(it);
      } else {
        ++it;
      }
    }
  };

  bool first_instance = true;
  TransportStatus run_status = TransportStatus::kOk;

  for (;;) {
    reap_finished();

    DWORD open_mode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (first_instance) {
      open_mode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
    }

    HANDLE pipe = CreateNamedPipeW(
        pipe_name.c_str(),
        open_mode,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT |
            PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES,
        65536,
        65536,
        0,
        &sa);
    if (pipe == INVALID_HANDLE_VALUE) {
      const DWORD err = GetLastError();
      run_status = (err == ERROR_ACCESS_DENIED) ? TransportStatus::kAccessDenied
                                                : TransportStatus::kIoError;
      break;
    }

    if (first_instance) {
      first_instance = false;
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
          DWORD dummy = 0;
          GetOverlappedResult(pipe, &ov, &dummy, TRUE);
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

    reap_finished();
    if (workers.size() >= max_connections_) {
      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
      continue;
    }

    ULONG client_pid = 0;
    DWORD client_session = 0;
    std::wstring client_sid;
    if (!GetNamedPipeClientProcessId(pipe, &client_pid) ||
        !ProcessIdToSessionId(client_pid, &client_session) ||
        client_session != server_session_id ||
        !GetPipeClientUserSid(pipe, client_sid) ||
        client_sid != server_sid) {
      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
      continue;
    }

    auto slot = std::make_unique<WorkerSlot>();
    WorkerSlot* raw_slot = slot.get();
    HANDLE stop_ev = static_cast<HANDLE>(stop_event_);
    slot->thread = std::thread(
        [pipe, stop_ev, client_pid, client_session, handler, raw_slot]() {
          PipeConnection conn(pipe, stop_ev, static_cast<uint32_t>(client_pid),
                              static_cast<uint32_t>(client_session));
          handler(conn);
          raw_slot->done.store(true, std::memory_order_release);
        });
    workers.push_back(std::move(slot));
  }

  // Ensure all active worker connections observe stop_event_ and exit promptly.
  RequestStop();
  for (auto& w : workers) {
    if (w->thread.joinable()) {
      w->thread.join();
    }
  }

  CloseHandle(connect_ev);
  LocalFree(sd);
  return run_status;
}

}  // namespace suzu::win::transport
