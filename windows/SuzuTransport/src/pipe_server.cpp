#include <suzu/win/transport/pipe_server.h>

#include "pipe_io.h"

#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <thread>

namespace suzu::win::transport {

namespace {

bool CreatePipeSecurityDescriptor(bool allow_sandboxed,
                                  PSECURITY_DESCRIPTOR* out_sd) {
  std::wstring sid;
  if (!GetCurrentUserSid(sid)) {
    return false;
  }
  // 所有者明确写成当前用户：客户端在沙盒里查不了服务进程的令牌时，改查管道
  // 对象的所有者来确认服务身份。
  std::wstring sddl = L"O:" + sid + L"D:(A;;GA;;;" + sid + L")";
  if (allow_sandboxed) {
    // 0x12019B = 读写数据、读写扩展属性与属性、READ_CONTROL、SYNCHRONIZE。
    // 不含 FILE_CREATE_PIPE_INSTANCE（0x4），沙盒进程不能抢注同名管道实例。
    // AC = ALL APPLICATION PACKAGES，S-1-15-2-2 = ALL RESTRICTED APPLICATION
    // PACKAGES。SACL 把强制标签降到 Low，低完整性与 AppContainer 进程才能写入。
    sddl += L"(A;;0x12019B;;;AC)(A;;0x12019B;;;S-1-15-2-2)S:(ML;;NW;;;LW)";
  }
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

std::wstring NormalizeImagePath(const std::wstring& raw) {
  if (raw.empty()) {
    return {};
  }
  std::error_code ec;
  std::filesystem::path p(raw);
  std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
  std::wstring s = ec ? p.lexically_normal().wstring() : canon.wstring();
  if (s.rfind(L"\\\\?\\", 0) == 0) {
    s.erase(0, 4);
  }
  std::transform(s.begin(), s.end(), s.begin(),
                 [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
  return s;
}

bool QueryClientImagePath(DWORD pid, std::wstring& out_path) {
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (proc == nullptr) {
    return false;
  }
  std::wstring buf(1024, L'\0');
  DWORD size = static_cast<DWORD>(buf.size());
  BOOL ok = QueryFullProcessImageNameW(proc, 0, buf.data(), &size);
  if (!ok && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
    buf.resize(32768, L'\0');
    size = static_cast<DWORD>(buf.size());
    ok = QueryFullProcessImageNameW(proc, 0, buf.data(), &size);
  }
  CloseHandle(proc);
  if (!ok || size == 0) {
    return false;
  }
  buf.resize(size);
  out_path = NormalizeImagePath(buf);
  return !out_path.empty();
}

}  // namespace

PipeConnection::PipeConnection(void* raw_handle,
                               void* stop_event,
                               uint32_t client_pid,
                               uint32_t client_session_id,
                               std::wstring client_image_path)
    : handle_(raw_handle),
      stop_event_(stop_event),
      client_pid_(client_pid),
      client_session_id_(client_session_id),
      client_image_path_(std::move(client_image_path)) {}

PipeConnection::~PipeConnection() { Close(); }

bool PipeConnection::IsStopRequested() const noexcept {
  return stop_event_ != nullptr &&
         WaitForSingleObject(static_cast<HANDLE>(stop_event_), 0) ==
             WAIT_OBJECT_0;
}

TransportStatus PipeConnection::RecvFrame(protocol::Frame& out_frame,
                                          uint32_t timeout_ms, bool pump_messages) {
  const TransportStatus st = detail::RecvFrameOverlapped(
      static_cast<HANDLE>(handle_), decoder_, out_frame, timeout_ms,
      static_cast<HANDLE>(stop_event_), pump_messages);
  if (st != TransportStatus::kOk) {
    Close();
  }
  return st;
}

TransportStatus PipeConnection::RecvLatestFrame(protocol::Frame& out_frame,
                                                uint32_t timeout_ms, bool pump_messages) {
  TransportStatus st = RecvFrame(out_frame, timeout_ms, pump_messages);
  while (st == TransportStatus::kOk) {
    if (auto next = decoder_.PopFrame()) {
      out_frame = std::move(*next);
      continue;
    }
    DWORD avail = 0;
    if (!PeekNamedPipe(static_cast<HANDLE>(handle_), nullptr, 0, nullptr, &avail, nullptr) ||
        avail == 0) {
      break;  // 断开留给随后的发送去发现
    }
    st = RecvFrame(out_frame, 250);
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

void PipeServer::SetAllowedClientImages(std::vector<std::wstring> allowed_paths) {
  allowed_client_images_.clear();
  for (const auto& p : allowed_paths) {
    std::wstring norm = NormalizeImagePath(p);
    if (!norm.empty()) {
      allowed_client_images_.push_back(std::move(norm));
    }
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

  // Fail closed: never fall back to a default DACL if ACL creation fails.
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (!CreatePipeSecurityDescriptor(allow_sandboxed_, &sd) || sd == nullptr) {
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

    std::wstring client_image;
    const bool got_image = QueryClientImagePath(client_pid, client_image);
    if (!allowed_client_images_.empty()) {
      bool allowed = false;
      if (got_image) {
        for (const auto& allow : allowed_client_images_) {
          if (client_image == allow) {
            allowed = true;
            break;
          }
        }
      }
      if (!allowed) {
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
        continue;
      }
    }

    auto slot = std::make_unique<WorkerSlot>();
    WorkerSlot* raw_slot = slot.get();
    HANDLE stop_ev = static_cast<HANDLE>(stop_event_);
    slot->thread = std::thread(
        [pipe, stop_ev, client_pid, client_session,
         client_image = std::move(client_image), handler, raw_slot]() mutable {
          PipeConnection conn(pipe, stop_ev, static_cast<uint32_t>(client_pid),
                              static_cast<uint32_t>(client_session),
                              std::move(client_image));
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
