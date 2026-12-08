#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <psapi.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_endpoint.h>
#include <suzu/win/transport/pipe_server.h>

#include "control_dispatcher.h"
#include "core_bridge.h"
#include "core_queue.h"
#include "glyph_scan.h"
#include "server_locks.h"
#include "tip_install.h"
#include "tray_icon.h"
#include "update_check.h"

namespace {

using namespace suzu::win::protocol;
using namespace suzu::win::transport;
using namespace suzu::win::server;

PipeServer* g_input_server = nullptr;
PipeServer* g_control_server = nullptr;
// 服务收尾（会话销毁、核心落盘）完成后置位，关机时托盘线程等它。
HANDLE g_shutdown_done = nullptr;

void RequestStopAll() {
  if (g_input_server != nullptr) {
    g_input_server->RequestStop();
  }
  if (g_control_server != nullptr) {
    g_control_server->RequestStop();
  }
}

BOOL WINAPI ConsoleCtrlHandler(DWORD ctrl_type) {
  if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT ||
      ctrl_type == CTRL_CLOSE_EVENT) {
    RequestStopAll();
    return TRUE;
  }
  return FALSE;
}

std::string GenerateInstanceId() {
  const DWORD pid = GetCurrentProcessId();
  const ULONGLONG ticks = GetTickCount64();
  LARGE_INTEGER qpc{};
  QueryPerformanceCounter(&qpc);
  std::ostringstream oss;
  oss << "suzu-" << pid << "-" << ticks << "-" << qpc.QuadPart;
  return oss.str();
}

std::wstring GetServerExeDir() {
  wchar_t buf[MAX_PATH * 4]{};
  DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) {
    return {};
  }
  return std::filesystem::path(buf).parent_path().wstring();
}

std::wstring GetDefaultSharedDir() {
  const std::wstring dir = GetServerExeDir();
  if (dir.empty()) {
    return {};
  }
  return (std::filesystem::path(dir) / L"share").wstring();
}

void SendError(PipeConnection& conn,
               uint32_t request_id,
               ErrorCode code,
               const std::string& detail) {
  ErrorResponse err{code, detail};
  std::vector<uint8_t> payload;
  if (EncodeErrorResponse(err, payload) == ErrorCode::kOk) {
    conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse),
                   request_id, payload, 2000);
  }
}

template <typename Fn>
bool RunOnCoreQueue(CoreQueue& queue, Fn&& fn) {
  auto prom = std::make_shared<std::promise<void>>();
  auto fut = prom->get_future();
  const bool ok = queue.Enqueue([prom, fn = std::forward<Fn>(fn)]() mutable {
    fn();
    prom->set_value();
  });
  if (!ok) {
    return false;
  }
  try {
    fut.get();
  } catch (...) {
    // 任务没执行（promise 被销毁）或执行时抛异常：当作失败，不能让异常带崩服务。
    return false;
  }
  return true;
}

void HandleConnection(PipeConnection& conn,
                      ChannelKind allowed_channel,
                      CoreQueue& core_queue,
                      CoreBridge& core_bridge,
                      const ControlDispatcher& dispatcher,
                      const ServerVersionPolicy& policy,
                      const std::string& instance_id,
                      bool stall_ping_for_test) {
  bool handshake_done = false;
  std::unordered_set<uint64_t> owned_sessions;

  struct SessionCleanupGuard {
    CoreQueue& queue;
    CoreBridge& bridge;
    std::unordered_set<uint64_t>& owned;
    ~SessionCleanupGuard() {
      if (owned.empty()) return;
      std::vector<uint64_t> to_destroy(owned.begin(), owned.end());
      owned.clear();
      // 队列满时稍后重试，否则会话永远不会释放。队列已停止时核心也已销毁，放弃即可。
      for (int attempt = 0; attempt < 100; ++attempt) {
        if (RunOnCoreQueue(queue, [&]() {
              for (uint64_t sid : to_destroy) {
                bridge.DestroySession(sid);
              }
            })) {
          break;
        }
        if (!queue.IsRunning()) break;
        Sleep(20);
      }
    }
  } cleanup_guard{core_queue, core_bridge, owned_sessions};

  // 读取时限：握手前 5 秒（连上不说话的连接不能一直占着连接槽）；控制管道空闲
  // 60 秒断开（设置程序每次调用都重新连接，只有 16 个槽）；输入管道握手后不限时，
  // TIP 在输入框之间切换时会长期保持空闲连接。
  constexpr uint32_t kHandshakeRecvTimeoutMs = 5000;
  constexpr uint32_t kControlIdleTimeoutMs = 60000;
  for (;;) {
    Frame frame;
    const uint32_t recv_timeout =
        !handshake_done ? kHandshakeRecvTimeoutMs
        : allowed_channel == ChannelKind::kControl ? kControlIdleTimeoutMs
                                                   : INFINITE;
    const TransportStatus ts = conn.RecvFrame(frame, recv_timeout);
    if (ts != TransportStatus::kOk) {
      return;
    }

    const auto start = std::chrono::steady_clock::now();
    const uint16_t msg_type = frame.header.message_type;
    const uint32_t req_id = frame.header.request_id;

    if (!handshake_done) {
      if (msg_type != static_cast<uint16_t>(MessageType::kHelloRequest)) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "hello required before other messages");
        return;
      }

      HelloRequest hello_req;
      if (DecodeHelloRequest(frame.payload, hello_req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid hello payload");
        return;
      }

      if (hello_req.channel != allowed_channel) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "channel not permitted on this endpoint");
        return;
      }

      HelloResponse hello_resp;
      const ErrorCode neg_err =
          NegotiateHello(hello_req, policy, instance_id, hello_resp);
      if (neg_err != ErrorCode::kOk) {
        SendError(conn, req_id, neg_err, "protocol version negotiation failed");
        return;
      }

      std::vector<uint8_t> out_payload;
      if (EncodeHelloResponse(hello_resp, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "failed to encode hello response");
        return;
      }

      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kHelloResponse),
                         req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }

      handshake_done = true;
      const auto elapsed_us =
          std::chrono::duration_cast<std::chrono::microseconds>(
              std::chrono::steady_clock::now() - start)
              .count();
      std::fprintf(stderr,
                   "[suzu_server] stage=hello proto=%u.%u req=%u channel=%u "
                   "status=ok elapsed_us=%lld\n",
                   hello_resp.protocol_major, hello_resp.negotiated_minor,
                   req_id, static_cast<unsigned>(allowed_channel),
                   static_cast<long long>(elapsed_us));
      continue;
    }

    if (msg_type == static_cast<uint16_t>(MessageType::kHelloRequest)) {
      SendError(conn, req_id, ErrorCode::kUnauthorized,
                "duplicate hello not allowed");
      return;
    }

    if (msg_type == static_cast<uint16_t>(MessageType::kPingRequest)) {
      PingRequest ping_req;
      if (DecodePingRequest(frame.payload, ping_req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid ping payload");
        continue;
      }

      if (stall_ping_for_test) {
        Frame dummy;
        conn.RecvFrame(dummy, INFINITE);
        return;
      }

      PingResponse ping_resp;
      const bool queued = RunOnCoreQueue(core_queue, [&]() {
        ping_resp.nonce = ping_req.nonce;
        ping_resp.echo_tag = ping_req.echo_tag;
        ping_resp.server_instance_id = instance_id;
      });
      if (!queued) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }

      std::vector<uint8_t> out_payload;
      if (EncodePingResponse(ping_resp, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "failed to encode ping response");
        continue;
      }

      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kPingResponse),
                         req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (msg_type == static_cast<uint16_t>(MessageType::kControlRequest)) {
      if (allowed_channel != ChannelKind::kControl) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "control message not allowed on input channel");
        continue;
      }
      ControlRequest ctrl_req;
      if (DecodeControlRequest(frame.payload, ctrl_req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid control payload");
        continue;
      }
      ControlResponse ctrl_resp;
      if (ControlDispatcher::IsOffQueueAction(ctrl_req.action)) {
        // Run file I/O (appearance, SHA-256 hashing, migration) off CoreQueue
        // so active typing and Settings saves are never stalled by Rime deploy.
        bool request_sync = false;
        bool request_deploy = false;
        dispatcher.DispatchOffQueue(ctrl_req.action, ctrl_req.payload_json,
                                    ctrl_resp.status_code,
                                    ctrl_resp.result_json, request_sync,
                                    request_deploy);
        if (request_sync) {
          (void)RunOnCoreQueue(core_queue,
                               [&]() { dispatcher.TriggerSyncUserData(); });
        }
        if (request_deploy) {
          (void)core_queue.Enqueue([&]() { dispatcher.TriggerDeployAsync(); });
        }
      } else {
        const bool queued = RunOnCoreQueue(core_queue, [&]() {
          dispatcher.DispatchOnQueue(ctrl_req.action, ctrl_req.payload_json,
                                     ctrl_resp.status_code,
                                     ctrl_resp.result_json);
        });
        if (!queued) {
          SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
          continue;
        }
      }
      std::vector<uint8_t> out_payload;
      if (EncodeControlResponse(ctrl_resp, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "failed to encode control response");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kControlResponse),
                         req_id, out_payload, 5000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    // All input-session operations are restricted to the Input channel.
    if (allowed_channel != ChannelKind::kInput) {
      SendError(conn, req_id, ErrorCode::kUnauthorized,
                "input session message not allowed on control channel");
      continue;
    }

    const auto mtype = static_cast<MessageType>(msg_type);

    if (mtype == MessageType::kCreateSessionRequest) {
      uint64_t sid = 0;
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, [&]() {
            ec = core_bridge.CreateSession(sid);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "create session failed");
        continue;
      }
      owned_sessions.insert(sid);
      std::vector<uint8_t> out_payload;
      EncodeCreateSessionResponse(CreateSessionResponse{sid}, out_payload);
      if (conn.SendFrame(
              static_cast<uint16_t>(MessageType::kCreateSessionResponse),
              req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kDestroySessionRequest) {
      DestroySessionRequest req;
      if (DecodeDestroySessionRequest(frame.payload, req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid destroy_session payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, [&]() {
            ec = core_bridge.DestroySession(req.session_id);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      owned_sessions.erase(req.session_id);
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "destroy session failed");
        continue;
      }
      if (conn.SendFrame(
              static_cast<uint16_t>(MessageType::kDestroySessionResponse),
              req_id, {}, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kActivateSessionRequest) {
      ActivateSessionRequest req;
      if (DecodeActivateSessionRequest(frame.payload, req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid activate payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      SnapshotResponse snap;
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, [&]() {
            ec = core_bridge.ActivateSession(req, snap);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "activate failed");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeSnapshotResponse(snap, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "snapshot encode failed");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kSnapshotResponse),
                         req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kDeactivateSessionRequest) {
      DeactivateSessionRequest req;
      if (DecodeDeactivateSessionRequest(frame.payload, req) !=
          ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid deactivate payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      SnapshotResponse snap;
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, [&]() {
            ec = core_bridge.DeactivateSession(req, snap);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "deactivate failed");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeSnapshotResponse(snap, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "snapshot encode failed");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kSnapshotResponse),
                         req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kProcessKeyRequest) {
      ProcessKeyRequest req;
      if (DecodeProcessKeyRequest(frame.payload, req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid process_key payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      SnapshotResponse snap;
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, [&]() {
            ec = core_bridge.ProcessKey(req, snap);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "process_key failed");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeSnapshotResponse(snap, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "snapshot encode failed");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kSnapshotResponse),
                         req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kCommandRequest) {
      CommandRequest req;
      if (DecodeCommandRequest(frame.payload, req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid command payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      SnapshotResponse snap;
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, [&]() {
            ec = core_bridge.Command(req, snap);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "command failed");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeSnapshotResponse(snap, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "snapshot encode failed");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kSnapshotResponse),
                         req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kSetHostContextRequest) {
      SetHostContextRequest req;
      if (DecodeSetHostContextRequest(frame.payload, req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid set_host_context payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, [&]() {
            ec = core_bridge.SetHostContext(req);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "set_host_context failed");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kAckResponse),
                         req_id, {}, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    SendError(conn, req_id, ErrorCode::kUnknownMessageType,
              "unknown message type");
  }
}

}  // namespace

// 停止事件名：与服务互斥量同名加 ".Stop"，按用户和会话区分。
std::wstring StopEventNameFor(const std::wstring& mutex_name) {
  return mutex_name.empty() ? std::wstring() : mutex_name + L".Stop";
}

// 安装期间暂停自启。安装器停掉服务后，任何打字的程序里的输入法会在一秒内把服务重新拉起来，
// 新起的服务又占住安装目录里的文件，安装器只好要求关闭程序或重启。--shutdown 写下这个标记，
// 期限内以默认身份启动的服务直接退出；安装结束时 --enable-ime 删掉它。
// 安装失败或取消时不会有人删，靠期限自动失效。
constexpr ULONGLONG kInstallHoldTicks = 3ULL * 60 * 10'000'000;   // 3 分钟，FILETIME 单位 100 ns

std::wstring InstallHoldPath() {
  wchar_t buf[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return {};
  return std::wstring(buf, n) + L"\\Suzu\\install.hold";
}

ULONGLONG NowTicks() {
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

void SetInstallHold() {
  const std::wstring path = InstallHoldPath();
  if (path.empty()) return;
  CreateDirectoryW(path.substr(0, path.find_last_of(L'\\')).c_str(), nullptr);
  const std::string text = std::to_string(NowTicks() + kInstallHoldTicks);
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
  CloseHandle(h);
}

void ClearInstallHold() {
  const std::wstring path = InstallHoldPath();
  if (!path.empty()) DeleteFileW(path.c_str());
}

bool InstallHoldActive() {
  const std::wstring path = InstallHoldPath();
  if (path.empty()) return false;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  char buf[32]{};
  DWORD got = 0;
  ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
  CloseHandle(h);
  const ULONGLONG until = std::strtoull(buf, nullptr, 10);
  if (NowTicks() < until && until - NowTicks() <= kInstallHoldTicks) return true;
  DeleteFileW(path.c_str());   // 过期或内容不对
  return false;
}

// SuzuServer.exe --shutdown：请本会话正在运行的服务正常退出，最多等 8 秒。
// 安装器升级或卸载前先调用它，再用 taskkill /F 兜底。被强杀的服务来不及写
// “干净退出”标记，AI 熔断器会把它记成一次崩溃，装三次就会熔断 AI。
// 返回 0 表示没有服务在运行或服务已退出，1 表示等超时。
int RunShutdownRequest() {
  SetInstallHold();
  const std::wstring mutex_name = BuildDefaultServerMutexName();
  HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE,
                         StopEventNameFor(mutex_name).c_str());
  if (ev == nullptr) {
    return 0;
  }
  SetEvent(ev);
  CloseHandle(ev);
  for (int i = 0; i < 80; ++i) {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, mutex_name.c_str());
    if (m == nullptr) {
      return 0;
    }
    CloseHandle(m);
    Sleep(100);
  }
  return 1;
}

// SuzuServer.exe --enable-ime / --disable-ime：把 Suzu 加入或移出当前用户的
// 输入法列表（“设置 > 时间和语言 > 语言和区域”里中文下的键盘）。安装器以当前
// 用户身份调用：只注册 TIP 时输入法不会出现在切换列表里，用户找不到。
// 只添加，不设为默认输入法。返回 0 表示成功。
int RunImeListRequest(bool enable) {
  // 0804 = zh-CN；后两段是 SuzuTIP 的 CLSID 和语言配置 GUID（见 SuzuTIP/src/guids.h）。
  constexpr wchar_t kProfile[] =
      L"0804:{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D01}"
      L"{8E4A6D53-9F72-4C6B-9E8F-3C2A1B5E7D02}";
  constexpr DWORD kIlotUninstall = 0x00000001;
  using InstallLayoutOrTipFn = BOOL(WINAPI*)(LPCWSTR, DWORD);
  HMODULE input = LoadLibraryExW(L"input.dll", nullptr,
                                 LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (input == nullptr) {
    return 2;
  }
  auto fn = reinterpret_cast<InstallLayoutOrTipFn>(
      GetProcAddress(input, "InstallLayoutOrTip"));
  const BOOL ok =
      fn != nullptr && fn(kProfile, enable ? 0 : kIlotUninstall);
  FreeLibrary(input);
  return ok ? 0 : 1;
}

int RunServerMain(int argc, wchar_t** argv) {
  for (int i = 1; i < argc; ++i) {
    const std::wstring_view arg(argv[i]);
    if (arg == L"--shutdown") {
      return RunShutdownRequest();
    }
    if (arg == L"--enable-ime" || arg == L"--disable-ime") {
      // 安装结束，恢复自启。卸载时 --disable-ime 在停服务之后立刻运行，那时不能清，标记靠期限失效。
      if (arg == L"--enable-ime") ClearInstallHold();
      return RunImeListRequest(arg == L"--enable-ime");
    }
    if (arg == L"--install-tip" || arg == L"--uninstall-tip" || arg == L"--rollback-tip") {
      std::wstring dir;
      bool do_register = true;
      for (int j = i + 1; j < argc; ++j) {
        if (std::wstring_view(argv[j]) == L"--no-register") do_register = false;
        else dir = argv[j];
      }
      if (arg == L"--install-tip") return suzu::win::server::RunInstallTip(dir, do_register);
      if (arg == L"--rollback-tip") return suzu::win::server::RunRollbackTip(dir, do_register);
      return suzu::win::server::RunUninstallTip(dir, do_register);
    }
  }

  std::wstring input_pipe_name;
  std::wstring control_pipe_name;
  std::wstring mutex_name;
  std::wstring data_dir_override;
  std::wstring shared_data_dir_override;
  std::wstring core_dir_override;
  std::wstring ready_event_name;
  std::wstring stop_event_name;
  std::string instance_id_override;
  bool stall_ping_for_test = false;
  bool disable_tray = false;

  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    if (arg == L"--pipe-name" && i + 1 < argc) {
      input_pipe_name = argv[++i];
    } else if (arg == L"--control-pipe-name" && i + 1 < argc) {
      control_pipe_name = argv[++i];
    } else if (arg == L"--mutex-name" && i + 1 < argc) {
      mutex_name = argv[++i];
    } else if (arg == L"--data-dir" && i + 1 < argc) {
      data_dir_override = argv[++i];
    } else if (arg == L"--shared-data-dir" && i + 1 < argc) {
      shared_data_dir_override = argv[++i];
    } else if (arg == L"--core-dir" && i + 1 < argc) {
      core_dir_override = argv[++i];
    } else if (arg == L"--ready-event" && i + 1 < argc) {
      ready_event_name = argv[++i];
    } else if (arg == L"--stop-event" && i + 1 < argc) {
      stop_event_name = argv[++i];
    } else if (arg == L"--instance-id" && i + 1 < argc) {
      WideToUtf8(argv[++i], instance_id_override);
    } else if (arg == L"--no-tray") {
      disable_tray = true;
#if defined(SUZU_WIN_ENABLE_TEST_FLAGS)
    } else if (arg == L"--stall-ping") {
      stall_ping_for_test = true;
#endif
    } else {
      std::string utf8_arg;
      WideToUtf8(arg, utf8_arg);
      std::fprintf(stderr,
                   "[suzu_server] stage=startup status=invalid_arg arg=%s\n",
                   utf8_arg.c_str());
      std::fflush(stderr);
      return 2;
    }
  }

  if (input_pipe_name.empty()) {
    input_pipe_name = BuildDefaultInputPipeName();
  }
  if (control_pipe_name.empty()) {
    control_pipe_name = input_pipe_name + L".Control";
    if (input_pipe_name == BuildDefaultInputPipeName()) {
      control_pipe_name = BuildDefaultControlPipeName();
    }
  }
  if (mutex_name.empty()) {
    // 默认身份（由输入法或开机自启拉起）在安装期间不启动，见 InstallHoldActive
    if (InstallHoldActive()) {
      std::fprintf(stderr, "[suzu_server] stage=startup status=install_hold_exit\n");
      std::fflush(stderr);
      return 0;
    }
    mutex_name = BuildDefaultServerMutexName();
  }
  if (input_pipe_name.empty() || control_pipe_name.empty() ||
      mutex_name.empty()) {
    std::fprintf(stderr, "[suzu_server] stage=startup status=endpoint_failed\n");
    std::fflush(stderr);
    return 1;
  }

  SessionMutex session_mutex;
  bool already_exists = false;
  if (!session_mutex.Acquire(mutex_name, already_exists)) {
    if (already_exists) {
      std::fprintf(stderr,
                   "[suzu_server] stage=startup status=duplicate_exit\n");
      std::fflush(stderr);
      return 0;
    }
    std::fprintf(stderr, "[suzu_server] stage=startup status=mutex_failed\n");
    std::fflush(stderr);
    return 1;
  }

  DataDirs dirs;
  if (!EnsureDataDirs(data_dir_override, dirs)) {
    std::fprintf(stderr, "[suzu_server] stage=startup status=datadir_failed\n");
    std::fflush(stderr);
    return 1;
  }

  // In GUI subsystem desktop sessions (when stderr is not redirected to a pipe
  // or file by tests), send server logs to %LOCALAPPDATA%\Suzu\logs\suzu_server.log.
  {
    HANDLE h_err = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD err_type = (h_err != nullptr && h_err != INVALID_HANDLE_VALUE)
                               ? GetFileType(h_err)
                               : FILE_TYPE_UNKNOWN;
    if (err_type != FILE_TYPE_DISK && err_type != FILE_TYPE_PIPE) {
      const std::wstring log_file = dirs.logs + L"\\suzu_server.log";
      FILE* fp = nullptr;
      (void)_wfreopen_s(&fp, log_file.c_str(), L"a", stderr);
    }
  }

  WriterLock writer_lock;
  const bool is_writer = writer_lock.TryAcquire(dirs.state + L"\\writer.lock");
  const std::string instance_id =
      instance_id_override.empty() ? GenerateInstanceId() : instance_id_override;

  const std::wstring shared_dir = shared_data_dir_override.empty()
                                      ? GetDefaultSharedDir()
                                      : shared_data_dir_override;
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(shared_dir), ec);

  CoreQueue core_queue(128);
  core_queue.Start();

  // Only the writer opens the account's userdb (rime/) and state/. A read-only
  // instance (another login session of the same account) gets its own
  // directories under staging/, so the two never open the same writable
  // userdb; it works from the shared base dictionaries with no history.
  std::wstring core_user_dir = dirs.rime;
  std::wstring core_state_dir = dirs.state;
  std::wstring core_log_dir = dirs.logs;
  if (!is_writer) {
    const std::wstring isolated =
        dirs.staging + L"\\readonly-session-" +
        std::to_wstring(GetCurrentSessionId());
    core_user_dir = isolated + L"\\rime";
    core_state_dir = isolated + L"\\state";
    core_log_dir = isolated + L"\\logs";
    for (const auto& d : {core_user_dir, core_state_dir, core_log_dir}) {
      std::filesystem::create_directories(std::filesystem::path(d), ec);
    }
  }

  CoreBridge core_bridge;
  RunOnCoreQueue(core_queue, [&]() {
    core_bridge.Initialize(core_dir_override, shared_dir, core_user_dir,
                           core_state_dir, core_log_dir);
  });
  // 候选里画不出的字由 input-core 的字形守卫按 glyph_missing.txt 拦下
  StartGlyphScanIfNeeded(core_user_dir);

  ServerVersionPolicy policy;
  policy.protocol_major = kProtocolMajorV1;
  policy.min_minor = kProtocolMinorV0;
  policy.max_minor = kProtocolMinorV2;
  policy.input_capabilities = kCapPing | kCapInputSession;
  policy.control_capabilities =
      kCapPing | kCapControlStatus | kCapControlManage;

  ControlContext control_ctx;
  control_ctx.instance_id = instance_id;
  control_ctx.is_writer = is_writer;
  WideToUtf8(shared_dir, control_ctx.shared_dir_utf8);
  WideToUtf8(core_user_dir, control_ctx.user_dir_utf8);
  WideToUtf8(dirs.models, control_ctx.models_dir_utf8);
  WideToUtf8(dirs.staging, control_ctx.staging_dir_utf8);
  WideToUtf8(core_state_dir, control_ctx.state_dir_utf8);
  WideToUtf8(core_log_dir, control_ctx.logs_dir_utf8);
  WideToUtf8((std::filesystem::path(shared_dir) / L"models.json").wstring(),
             control_ctx.catalog_path_utf8);
  ControlDispatcher dispatcher(core_bridge, control_ctx);

  PipeServer input_server(256);
  PipeServer control_server(16);
  // 输入管道放行同一用户的 UWP/AppContainer 与低完整性进程（开始菜单搜索、设置等），
  // 否则这些地方打不了字。控制管道仍只给同目录的 SuzuSettings。
  input_server.SetAllowSandboxedClients(true);

  // Control endpoint strictly accepts ONLY SuzuSettings.exe from the same
  // installation directory (either <install>\settings\SuzuSettings.exe or
  // <install>\SuzuSettings.exe).
  const std::wstring server_dir = GetServerExeDir();
  if (server_dir.empty()) {
    std::fprintf(stderr,
                 "[suzu_server] stage=startup status=server_dir_failed\n");
    std::fflush(stderr);
    return 1;
  }
  control_server.SetAllowedClientImages({
      (std::filesystem::path(server_dir) / L"settings" / L"SuzuSettings.exe")
          .wstring(),
      (std::filesystem::path(server_dir) / L"SuzuSettings.exe").wstring(),
  });
  g_input_server = &input_server;
  g_control_server = &control_server;
  SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

  std::thread stop_watcher;
  HANDLE stop_watcher_quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  HANDLE ext_stop_ev = nullptr;
  // 测试用 --stop-event 指定的事件；正常运行时用默认停止事件，供 --shutdown 使用。
  const std::wstring effective_stop_event =
      stop_event_name.empty() ? StopEventNameFor(mutex_name) : stop_event_name;
  if (!effective_stop_event.empty()) {
    ext_stop_ev = CreateEventW(nullptr, TRUE, FALSE, effective_stop_event.c_str());
    if (ext_stop_ev != nullptr) {
      stop_watcher = std::thread([ext_stop_ev, stop_watcher_quit]() {
        HANDLE handles[2] = {ext_stop_ev, stop_watcher_quit};
        const DWORD w = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) {
          RequestStopAll();
        }
      });
    }
  }

  // Upgrade watcher. When the installer replaces SuzuServer.exe while this
  // process runs, Windows Installer renames the running image into
  // \Config.Msi\*.rbf. Keeping it alive would leave the old version serving
  // input (and holding the pipes, so the new server exits at once) until the
  // next reboot. Exit instead; the next keystroke makes the TIP start the
  // freshly installed server.
  std::thread upgrade_watcher([stop_watcher_quit]() {
    for (;;) {
      if (stop_watcher_quit == nullptr ||
          WaitForSingleObject(stop_watcher_quit, 2000) != WAIT_TIMEOUT) {
        return;
      }
      wchar_t mapped[MAX_PATH * 2]{};
      const DWORD n = K32GetMappedFileNameW(
          GetCurrentProcess(), reinterpret_cast<LPVOID>(&RequestStopAll),
          mapped, static_cast<DWORD>(std::size(mapped)));
      if (n > 0 && std::wstring_view(mapped, n).find(L"\\Config.Msi\\") !=
                       std::wstring_view::npos) {
        std::fprintf(stderr,
                     "[suzu_server] stage=exit reason=image_replaced_by_installer\n");
        std::fflush(stderr);
        RequestStopAll();
        return;
      }
    }
  });

  std::atomic<int> ready_count{0};
  auto on_endpoint_ready = [&]() {
    if (ready_count.fetch_add(1, std::memory_order_acq_rel) + 1 == 2) {
      std::fprintf(stderr,
                   "[suzu_server] stage=ready instance=%s role=%s userdb=%s "
                   "core=%s\n",
                   instance_id.c_str(), is_writer ? "writer" : "readonly",
                   is_writer ? "shared" : "isolated",
                   core_bridge.IsReady() ? "ready" : "unavailable");
      std::fflush(stderr);
      if (!ready_event_name.empty()) {
        HANDLE ev =
            OpenEventW(EVENT_MODIFY_STATE, FALSE, ready_event_name.c_str());
        if (ev != nullptr) {
          SetEvent(ev);
          CloseHandle(ev);
        }
      }
    }
  };

  // Show a system tray icon (like Weasel) during normal desktop sessions so
  // users can easily open SuzuSettings, deploy, sync, or exit. Disabled when
  // running under automated tests (--stop-event / --no-tray).
  TrayIcon tray_icon;
  UpdateCheckTimer update_timer;
  g_shutdown_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!disable_tray && stop_event_name.empty()) {
    const std::wstring settings_exe =
        (std::filesystem::path(server_dir) / L"settings" / L"SuzuSettings.exe")
            .wstring();
    const std::wstring user_dir_w = core_user_dir;
    TrayCallbacks tc;
    tc.on_open_settings = [settings_exe]() {
      ShellExecuteW(nullptr, L"open", settings_exe.c_str(), nullptr, nullptr,
                    SW_SHOWNORMAL);
    };
    tc.on_deploy = [&core_queue, &core_bridge]() {
      RunOnCoreQueue(core_queue, [&]() {
        if (const auto* api = core_bridge.management_api();
            api && api->deploy && core_bridge.raw_core()) {
          api->deploy(core_bridge.raw_core(), true);
        }
      });
    };
    tc.on_sync = [&core_queue, &dispatcher]() {
      RunOnCoreQueue(core_queue, [&]() { dispatcher.TriggerSyncUserData(); });
    };
    tc.on_notification_click = [settings_exe]() {
      ShellExecuteW(nullptr, L"open", settings_exe.c_str(), L"--page status", nullptr,
                    SW_SHOWNORMAL);
    };
    tc.on_open_user_dir = [user_dir_w]() {
      ShellExecuteW(nullptr, L"open", user_dir_w.c_str(), nullptr, nullptr,
                    SW_SHOWNORMAL);
    };
    tc.on_exit = []() { RequestStopAll(); };
    // 关机、重启、注销：GUI 进程收不到控制台事件，只有托盘窗口能收到
    // WM_ENDSESSION。先标记计划退出（之后被系统结束也不算 AI 崩溃），
    // 再请服务正常退出并等它把用户词库写完，最多等 4 秒。
    tc.on_session_end = [&core_bridge]() {
      std::fprintf(stderr, "[suzu_server] stage=exit reason=session_end\n");
      std::fflush(stderr);
      core_bridge.MarkPlannedExit();
      RequestStopAll();
      if (g_shutdown_done != nullptr) {
        WaitForSingleObject(g_shutdown_done, 4000);
      }
    };
    tray_icon.Start(std::move(tc));
    // 低频更新提醒：只由持有用户数据的实例做，另一个登录会话的只读实例不重复提醒
    if (is_writer) {
      update_timer.Start(settings_exe, dirs.state + L"\\update_state.json",
                         [&tray_icon](const std::wstring& version) {
                           tray_icon.ShowNotification(
                               L"Suzu 有新版本 " + version,
                               L"点这里打开设置的“状态与诊断”页下载安装。");
                         });
    }
  }

  TransportStatus control_status = TransportStatus::kOk;
  std::thread control_thread([&]() {
    control_status = control_server.Run(
        control_pipe_name,
        [&core_queue, &core_bridge, &dispatcher, policy, instance_id,
         stall_ping_for_test](PipeConnection& conn) {
          HandleConnection(conn, ChannelKind::kControl, core_queue, core_bridge,
                           dispatcher, policy, instance_id,
                           stall_ping_for_test);
        },
        on_endpoint_ready);
    if (control_status != TransportStatus::kOk) {
      input_server.RequestStop();
    }
  });

  const TransportStatus input_status = input_server.Run(
      input_pipe_name,
      [&core_queue, &core_bridge, &dispatcher, policy, instance_id,
       stall_ping_for_test](PipeConnection& conn) {
        HandleConnection(conn, ChannelKind::kInput, core_queue, core_bridge,
                         dispatcher, policy, instance_id, stall_ping_for_test);
      },
      on_endpoint_ready);

  control_server.RequestStop();
  if (control_thread.joinable()) {
    control_thread.join();
  }

  if (stop_watcher_quit != nullptr) {
    SetEvent(stop_watcher_quit);
  }
  if (stop_watcher.joinable()) {
    stop_watcher.join();
  }
  if (upgrade_watcher.joinable()) {
    upgrade_watcher.join();
  }
  if (ext_stop_ev != nullptr) {
    CloseHandle(ext_stop_ev);
  }
  if (stop_watcher_quit != nullptr) {
    CloseHandle(stop_watcher_quit);
  }

  g_input_server = nullptr;
  g_control_server = nullptr;

  // Shutdown order: connections stopped & sessions destroyed -> destroy core -> stop queue.
  RunOnCoreQueue(core_queue, [&]() { core_bridge.Shutdown(); });
  core_queue.Stop();
  // 托盘最后停：关机时托盘线程正在 WM_ENDSESSION 里等收尾完成。
  if (g_shutdown_done != nullptr) {
    SetEvent(g_shutdown_done);
  }
  update_timer.Stop();
  tray_icon.Stop();
  if (g_shutdown_done != nullptr) {
    CloseHandle(g_shutdown_done);
    g_shutdown_done = nullptr;
  }
  writer_lock.Release();
  session_mutex.Release();

  const bool ok = (input_status == TransportStatus::kOk &&
                   control_status == TransportStatus::kOk);
  std::fprintf(stderr,
               "[suzu_server] stage=shutdown instance=%s status=%s input=%.*s "
               "control=%.*s\n",
               instance_id.c_str(), ok ? "ok" : "failed",
               static_cast<int>(TransportStatusName(input_status).size()),
               TransportStatusName(input_status).data(),
               static_cast<int>(TransportStatusName(control_status).size()),
               TransportStatusName(control_status).data());
  std::fflush(stderr);
  return ok ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  // Enable PerMonitorV2 DPI awareness so tray icon metrics (SM_CXSMICON) match
  // the real taskbar DPI (e.g. 24px/32px on 150%/200% displays) instead of 16px.
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv == nullptr) {
    return 1;
  }
  const int rc = RunServerMain(argc, argv);
  LocalFree(argv);
  return rc;
}
