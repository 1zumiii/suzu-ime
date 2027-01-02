#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <mutex>
#include <unordered_map>
#include <shellapi.h>
#include <psapi.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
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
#include "server_log.h"
#include "render_service.h"
#include "core_bridge.h"
#include "core_queue.h"
#include "glyph_scan.h"
#include "server_locks.h"
#include "server_lifecycle.h"
#include "server_util.h"
#include "input_menu_service.h"
#include "tray_icon.h"
#include "tray_wiring.h"
#include "device_sync.h"
#include "offline_auto.h"
#include "update_check.h"
#include "voice_host.h"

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

template <typename Fn>
bool RunOnCoreQueue(CoreQueue& queue, const char* name, Fn&& fn) {
  auto prom = std::make_shared<std::promise<void>>();
  auto fut = prom->get_future();
  const bool ok = queue.Enqueue([prom, fn = std::forward<Fn>(fn)]() mutable {
    fn();
    prom->set_value();
  }, name);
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

// 安装程序换上新版之前，用暂存目录里的新程序预建词库索引（SuzuServer --prewarm <安装目录>）。
// 旧服务照常打字，所以降低优先级，不建管道、不碰用户词库。完成后点亮安装程序等的事件。
int PrewarmIndex(const std::wstring& install_dir, const std::wstring& data_dir) {
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  int rc = 1;
  DataDirs dirs;
  const std::wstring here = GetServerExeDir();
  if (!here.empty() && EnsureDataDirs(data_dir, dirs)) {
    HMODULE mod = LoadLibraryExW((here + L"\\rime_llm.dll").c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (mod != nullptr) {
      const auto prebuild = reinterpret_cast<decltype(&suzu_prebuild_index)>(
          reinterpret_cast<void*>(GetProcAddress(mod, "suzu_prebuild_index")));
      std::string user, from, to;
      if (prebuild != nullptr && WideToUtf8(dirs.rime, user) &&
          WideToUtf8(GetDefaultSharedDir(), from) &&
          WideToUtf8((std::filesystem::path(install_dir) / L"share").wstring(), to)) {
        rc = prebuild(user.c_str(), from.c_str(), to.c_str()) == SUZU_OK ? 0 : 1;
      }
    }
  }
  suzu::win::server::SignalInstallReady();
  return rc;
}

// 设置页的控制请求在核心队列上最多等这么久（比设置程序的 5 秒超时短）。核心线程在部署、同步、
// 扫描已删除的词时可能一占几十秒：一直等的话设置页每个请求都 5 秒超时，处理线程全卡在这里，
// 16 个管道连接槽占满后连不走队列的请求也进不来。超时就回“正忙”，还没开始的请求不再执行。
constexpr auto kControlQueueWait = std::chrono::milliseconds(4000);
// 限制同时在核心队列里等待/被放弃的控制任务数量，避免轮询把输入队列（128）挤满。
constexpr int kMaxInflightControls = 4;
std::atomic<int> g_inflight_controls{0};

struct QueuedControl {
  std::string action;
  std::string payload_json;
  uint32_t status_code = 0;
  std::string result_json;
  bool ran = false;
  std::atomic<bool> abandoned{false};
  ~QueuedControl() { g_inflight_controls.fetch_sub(1); }
};

VoiceHost* g_voice_host = nullptr;

// 没声明 kCapPageCommit 的旧 TIP 会拒绝快照里多出的字段
ErrorCode EncodeSnapshotFor(uint64_t client_caps, SnapshotResponse& snap,
                            std::vector<uint8_t>& out_payload) {
  if ((client_caps & kCapPageCommit) == 0) {
    snap.page_token = 0;
    snap.commit_id = 0;
  }
  return EncodeSnapshotResponse(snap, out_payload);
}

// 记下每个软件正在用的输入法 DLL 版本（TIP 在握手的 client_name 里报来）。软件每次获得焦点都会重连，
// 同一进程的版本没变就不重复记。
void LogTipVersion(uint32_t pid, const std::string& app, const std::string& client) {
  static std::mutex mutex;
  static std::unordered_map<uint32_t, std::string> seen;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (seen.size() > 1024) seen.clear();  // 进程号会一直换新的，不无限攒着
    std::string& last = seen[pid];
    if (last == client) return;
    last = client;
  }
  auto clean = [](std::string s) {
    s.resize((std::min)(s.size(), size_t{200}));
    for (char& c : s) if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    return s;
  };
  ServerLog("tip pid=%u app=%s %s", pid, clean(app).c_str(), clean(client).c_str());
}

void HandleConnection(PipeConnection& conn,
                      ChannelKind allowed_channel,
                      CoreQueue& core_queue,
                      CoreBridge& core_bridge,
                      const ControlDispatcher& dispatcher,
                      const ServerVersionPolicy& policy,
                      const std::string& instance_id,
                      bool stall_ping_for_test,
                      InputMenuService* menu_service = nullptr) {
  bool handshake_done = false;
  uint64_t client_caps = kCapNone;  // 握手协商出的能力
  std::string client_name;
  std::unordered_set<uint64_t> owned_sessions;

  struct VoiceGuard {
    const void* owner;
    ~VoiceGuard() { if (g_voice_host != nullptr) g_voice_host->Leave(owner); }
  } voice_guard{&conn};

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
        if (RunOnCoreQueue(queue, "session.cleanup", [&]() {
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
  constexpr uint32_t kMenuIdleTimeoutMs = 10000;
  for (;;) {
    Frame frame;
    const uint32_t recv_timeout =
        !handshake_done ? kHandshakeRecvTimeoutMs
        : allowed_channel == ChannelKind::kControl ? kControlIdleTimeoutMs
        : allowed_channel == ChannelKind::kMenu    ? kMenuIdleTimeoutMs
                                                   : INFINITE;
    const TransportStatus ts = conn.RecvFrame(frame, recv_timeout);
    if (ts != TransportStatus::kOk) {
      return;
    }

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
      client_caps = hello_resp.capabilities;
      client_name = hello_req.client_name;
      if (hello_req.client_arch == ClientArch::kX86) client_name += " arch=x86";
      if (hello_req.client_arch == ClientArch::kX64) client_name += " arch=x64";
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
      const bool queued = RunOnCoreQueue(core_queue, "ping", [&]() {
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
          (void)RunOnCoreQueue(core_queue, "sync",
                               [&]() { dispatcher.TriggerSyncUserData(); });
        }
        if (request_deploy) {
          if (!core_queue.Enqueue([&]() { dispatcher.TriggerDeployAsync(); }, "deploy")) {
            ServerLog("stage=control deploy_enqueue_failed action=%s",
                         ctrl_req.action.c_str());
          }
        }
      } else {
        if (g_inflight_controls.fetch_add(1) >= kMaxInflightControls) {
          g_inflight_controls.fetch_sub(1);
          ServerLog("stage=control inflight_limit action=%s",
                       ctrl_req.action.c_str());
          SendError(conn, req_id, ErrorCode::kServerNotReady,
                    "输入法正忙（正在部署或同步），请稍后重试");
          continue;
        }
        // 任务只持有共享状态：超时返回后它仍可能在核心线程上跑，不能引用这里的局部变量
        auto job = std::make_shared<QueuedControl>();
        job->action = ctrl_req.action;
        job->payload_json = ctrl_req.payload_json;
        auto done = std::make_shared<std::promise<void>>();
        std::future<void> fut = done->get_future();
        const ControlDispatcher* disp = &dispatcher;
        const bool queued = core_queue.Enqueue([job, done, disp]() {
          if (!job->abandoned.load()) {
            disp->DispatchOnQueue(job->action, job->payload_json,
                                  job->status_code, job->result_json);
            job->ran = true;
          }
          done->set_value();
        }, "control." + job->action);
        if (!queued) {
          SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
          continue;
        }
        if (fut.wait_for(kControlQueueWait) != std::future_status::ready) {
          job->abandoned.store(true);
          ServerLog("stage=control queue_busy action=%s", job->action.c_str());
          SendError(conn, req_id, ErrorCode::kServerNotReady,
                    "输入法正忙（正在部署或同步），请稍后重试");
          continue;
        }
        try {
          fut.get();
        } catch (...) {
          SendError(conn, req_id, ErrorCode::kInternalError,
                    "服务正在退出，请求未执行");
          continue;
        }
        if (!job->ran) {
          SendError(conn, req_id, ErrorCode::kInternalError,
                    "请求未能执行");
          continue;
        }
        ctrl_resp.status_code = job->status_code;
        ctrl_resp.result_json = std::move(job->result_json);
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

    // Desktop menu channel only allows ping and whitelisted desktop menu commands.
    if (allowed_channel == ChannelKind::kMenu) {
      if (static_cast<MessageType>(msg_type) !=
          MessageType::kExecuteInputMenuCommandRequest) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "message not allowed on menu channel");
        continue;
      }
      if ((client_caps & kCapDesktopMenu) == 0 || menu_service == nullptr) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "desktop menu unavailable");
        continue;
      }
      ExecuteInputMenuCommandRequest req;
      if (DecodeExecuteInputMenuCommandRequest(frame.payload, req) !=
          ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid menu command payload");
        continue;
      }
      if (!IsDesktopMenuCommand(req.command)) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "command not allowed on menu channel");
        continue;
      }
      ExecuteInputMenuCommandResponse resp;
      const ErrorCode ec =
          menu_service->ExecuteDesktopCommand(req.command, resp);
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "menu command failed");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeExecuteInputMenuCommandResponse(resp, out_payload) !=
          ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "menu response encode failed");
        continue;
      }
      if (conn.SendFrame(
              static_cast<uint16_t>(
                  MessageType::kExecuteInputMenuCommandResponse),
              req_id, out_payload, 2000) != TransportStatus::kOk) {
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

    if (mtype == MessageType::kGetInputMenuStateRequest) {
      if ((client_caps & kCapInputMenuState) == 0 || menu_service == nullptr) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "input menu unavailable");
        continue;
      }
      GetInputMenuStateRequest req;
      if (DecodeGetInputMenuStateRequest(frame.payload, req) !=
          ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid menu state payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      InputMenuStateResponse resp;
      const ErrorCode ec =
          menu_service->QueryInputMenuState(req.session_id, resp);
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "query menu state failed");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeInputMenuStateResponse(resp, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "menu state encode failed");
        continue;
      }
      if (conn.SendFrame(
              static_cast<uint16_t>(MessageType::kInputMenuStateResponse),
              req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kExecuteInputMenuCommandRequest) {
      if ((client_caps & kCapInputMenuState) == 0 || menu_service == nullptr) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "input menu unavailable");
        continue;
      }
      ExecuteInputMenuCommandRequest req;
      if (DecodeExecuteInputMenuCommandRequest(frame.payload, req) !=
          ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid menu command payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      if (!IsInputOptionMenuCommand(req.command)) {
        SendError(conn, req_id, ErrorCode::kUnauthorized,
                  "command not allowed on input channel");
        continue;
      }
      ExecuteInputMenuCommandResponse resp;
      const ErrorCode ec =
          menu_service->ExecuteInputCommand(req.session_id, req.command, resp);
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "menu command failed");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeExecuteInputMenuCommandResponse(resp, out_payload) !=
          ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "menu response encode failed");
        continue;
      }
      if (conn.SendFrame(
              static_cast<uint16_t>(
                  MessageType::kExecuteInputMenuCommandResponse),
              req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kCreateSessionRequest) {
      uint64_t sid = 0;
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, "session.create", [&]() {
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
      if (!RunOnCoreQueue(core_queue, "session.destroy", [&]() {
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
      if (!RunOnCoreQueue(core_queue, "session.activate", [&]() {
            ec = core_bridge.ActivateSession(req, snap);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "activate failed");
        continue;
      }
      LogTipVersion(conn.client_pid(), req.app_id, client_name);
      std::vector<uint8_t> out_payload;
      if (EncodeSnapshotFor(client_caps, snap, out_payload) != ErrorCode::kOk) {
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
      if (!RunOnCoreQueue(core_queue, "session.deactivate", [&]() {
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
      if (EncodeSnapshotFor(client_caps, snap, out_payload) != ErrorCode::kOk) {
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
      if (!RunOnCoreQueue(core_queue, "key", [&]() {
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
      if (EncodeSnapshotFor(client_caps, snap, out_payload) != ErrorCode::kOk) {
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
      if (!RunOnCoreQueue(core_queue, "command", [&]() {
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
      if (EncodeSnapshotFor(client_caps, snap, out_payload) != ErrorCode::kOk) {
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

    if (mtype == MessageType::kCommitResultRequest) {
      CommitResultRequest req;
      if (DecodeCommitResultRequest(frame.payload, req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid commit_result payload");
        continue;
      }
      if (owned_sessions.count(req.session_id) == 0) {
        SendError(conn, req_id, ErrorCode::kSessionNotFound,
                  "session not owned by this connection");
        continue;
      }
      ErrorCode ec = ErrorCode::kOk;
      if (!RunOnCoreQueue(core_queue, "commit_result", [&]() {
            ec = core_bridge.CommitResult(req);
          })) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "commit_result failed");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kAckResponse),
                         req_id, {}, 2000) != TransportStatus::kOk) {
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
      if (!RunOnCoreQueue(core_queue, "host_context", [&]() {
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

    if (mtype == MessageType::kCursorSwapRequest) {
      CursorSwapRequest req;
      if (DecodeCursorSwapRequest(frame.payload, req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload,
                  "invalid cursor_swap payload");
        continue;
      }
      // 不经 CoreQueue：它可能算几百毫秒，不能挡住按键。这条连接只给光标换词用。
      CursorSwapResponse resp;
      const ErrorCode ec = core_bridge.CursorSwap(
          req.text, static_cast<int32_t>(req.cursor), resp.lines);
      if (ec != ErrorCode::kOk) {
        SendError(conn, req_id, ec, "cursor_swap failed");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeCursorSwapResponse(resp, out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError,
                  "cursor_swap encode failed");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kCursorSwapResponse),
                         req_id, out_payload, 2000) != TransportStatus::kOk) {
        return;
      }
      continue;
    }

    if (mtype == MessageType::kVoiceRequest && g_voice_host != nullptr) {
      VoiceRequest req;
      if (DecodeVoiceRequest(frame.payload, req) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kMalformedPayload, "invalid voice payload");
        continue;
      }
      std::vector<uint8_t> out_payload;
      if (EncodeVoiceResponse(g_voice_host->Handle(&conn, req), out_payload) != ErrorCode::kOk) {
        SendError(conn, req_id, ErrorCode::kInternalError, "voice encode failed");
        continue;
      }
      if (conn.SendFrame(static_cast<uint16_t>(MessageType::kVoiceResponse), req_id, out_payload, 2000) !=
          TransportStatus::kOk) {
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

int RunServerMain(int argc, wchar_t** argv) {
  std::wstring input_pipe_name;
  std::wstring control_pipe_name;
  std::wstring mutex_name;
  std::wstring data_dir_override;
  std::wstring shared_data_dir_override;
  std::wstring core_dir_override;
  std::wstring ready_event_name;
  std::wstring stop_event_name;
  std::string instance_id_override;
  std::wstring prewarm_for;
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
    } else if (arg == L"--prewarm" && i + 1 < argc) {
      prewarm_for = argv[++i];
    } else if (arg == L"--no-tray") {
      disable_tray = true;
#if defined(SUZU_WIN_ENABLE_TEST_FLAGS)
    } else if (arg == L"--stall-ping") {
      stall_ping_for_test = true;
#endif
    } else {
      std::string utf8_arg;
      WideToUtf8(arg, utf8_arg);
      ServerLog("stage=startup status=invalid_arg arg=%s",
                   utf8_arg.c_str());
      return 2;
    }
  }

  if (!prewarm_for.empty()) {
    return PrewarmIndex(prewarm_for, data_dir_override);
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
    if (suzu::win::server::InstallHoldActive()) {
      ServerLog("stage=startup status=install_hold_exit");
      return 0;
    }
    mutex_name = BuildDefaultServerMutexName();
  }
  if (input_pipe_name.empty() || control_pipe_name.empty() ||
      mutex_name.empty()) {
    ServerLog("stage=startup status=endpoint_failed");
    return 1;
  }

  SessionMutex session_mutex;
  bool already_exists = false;
  if (!session_mutex.Acquire(mutex_name, already_exists)) {
    if (already_exists) {
      ServerLog("stage=startup status=duplicate_exit");
      return 0;
    }
    ServerLog("stage=startup status=mutex_failed");
    return 1;
  }

  DataDirs dirs;
  if (!EnsureDataDirs(data_dir_override, dirs)) {
    ServerLog("stage=startup status=datadir_failed");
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
      // 太大时换一份新的，只留上一份
      WIN32_FILE_ATTRIBUTE_DATA info{};
      if (GetFileAttributesExW(log_file.c_str(), GetFileExInfoStandard, &info) &&
          (info.nFileSizeHigh != 0 || info.nFileSizeLow > 1024 * 1024)) {
        MoveFileExW(log_file.c_str(), (log_file + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
      }
      // 运行时别的程序也要能打开它：反馈问题时要附上。_wfreopen_s 写文件时不许别人同时打开，所以不用
#pragma warning(suppress : 4996)
      (void)_wfreopen(log_file.c_str(), L"a", stderr);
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

  TrayIcon tray_icon;  // 比核心事件回调活得久
  CoreBridge core_bridge;
  core_bridge.SetAsciiListener([&tray_icon](bool ascii) { tray_icon.SetAsciiMode(ascii); });
  struct CoreEvents { TrayIcon* tray; CoreBridge* bridge; } core_events{&tray_icon, &core_bridge};
  RunOnCoreQueue(core_queue, "core.start", [&]() {
    core_bridge.Initialize(core_dir_override, shared_dir, core_user_dir,
                           core_state_dir, core_log_dir,
                           [](void* data, SuzuEventType type, SuzuSession*, const char* detail) {
                             const auto* to = static_cast<CoreEvents*>(data);
                             if (type == SUZU_EVENT_DEPLOY_FAILED)
                               to->tray->NotifyLoadFailure();
                             else if (type == SUZU_EVENT_DEPLOY_SUCCEEDED)
                               to->bridge->NoteDeployed();
                             else if (type == SUZU_EVENT_CANDIDATES_STALE && detail != nullptr)
                               to->bridge->NoteCandidatesStale(std::atoi(detail));
                           }, &core_events);
  });
  RunOnCoreQueue(core_queue, "english.prefs", [&]() { core_bridge.SetEnglishPrefsPath(dirs.state + L"\\input_prefs.json"); });
  // 候选里画不出的字由 input-core 的字形守卫按 glyph_missing.txt 拦下
  StartGlyphScanIfNeeded(core_user_dir);

  ServerVersionPolicy policy;
  policy.protocol_major = kProtocolMajorV1;
  policy.min_minor = kProtocolMinorV0;
  policy.max_minor = kProtocolMinorV2;
  policy.input_capabilities = kCapPing | kCapInputSession | kCapKeyHostEdit | kCapPageCommit | kCapCatchUp | kCapVoice | kCapInputMenuState;
  policy.menu_capabilities = kCapPing | kCapDesktopMenu;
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
  WideToUtf8((std::filesystem::path(shared_dir) / L"pleroma.json").wstring(),
             control_ctx.pleroma_catalog_path_utf8);
  ControlDispatcher dispatcher(core_bridge, control_ctx);

  // 设备同步（ime-201）：只有写实例（持有账号的用户词库）能同步。已配对过设备时随服务启动，
  // 否则等设置程序打开同步页再启动。收到主机的配置后在核心队列上重读设置并部署
  std::unique_ptr<DeviceSync> device_sync;
  if (is_writer) {
    device_sync = std::make_unique<DeviceSync>(core_bridge, control_ctx.user_dir_utf8, [&core_queue, &core_bridge, &dispatcher]() {
      (void)core_queue.Enqueue([&core_bridge, &dispatcher]() {
        const auto* api = core_bridge.management_api();
        SuzuCore* core = core_bridge.raw_core();
        if (api && core && api->reload_settings) api->reload_settings(core);
        dispatcher.TriggerDeployAsync();
      }, "sync.reload");
    });
    dispatcher.SetDeviceSync(device_sync.get());
    device_sync->StartIfPaired();
  }

  VoiceHost voice_host(GetServerExeDir(), shared_dir, dirs.root, core_user_dir, dirs.models,
                       dirs.state + L"\\input_prefs.json");
  g_voice_host = &voice_host;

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
    ServerLog("stage=startup status=server_dir_failed");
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
  // 顺便看一眼按键队列：一个任务两秒还没做完，所有程序都打不了字，记下是哪一个。
  // 停在英文太久也在这里看：到点了切回中文。
  std::thread upgrade_watcher([stop_watcher_quit, &core_queue, &core_bridge]() {
    unsigned long long reported = 0;
    long long next_ms = 0;
    for (;;) {
      if (stop_watcher_quit == nullptr ||
          WaitForSingleObject(stop_watcher_quit, 2000) != WAIT_TIMEOUT) {
        return;
      }
      g_voice_host->Tick();
      if (core_bridge.EnglishIdleDue(GetTickCount64())) {
        (void)core_queue.Enqueue([&core_bridge]() { core_bridge.RevertEnglishIfIdle(); }, "english.idle");
      }
      const CoreQueue::Running task = core_queue.Current();
      if (task.id != reported) {
        reported = task.id;
        next_ms = 0;
      }
      if (task.ms >= 2000 && task.ms >= next_ms) {
        ServerLog("stage=queue stalled task=%s ms=%lld waiting=%zu",
                     task.name.c_str(), task.ms, task.waiting);
        next_ms = task.ms * 2;
      }
      wchar_t mapped[MAX_PATH * 2]{};
      const DWORD n = K32GetMappedFileNameW(
          GetCurrentProcess(), reinterpret_cast<LPVOID>(&RequestStopAll),
          mapped, static_cast<DWORD>(std::size(mapped)));
      if (n > 0 && std::wstring_view(mapped, n).find(L"\\Config.Msi\\") !=
                       std::wstring_view::npos) {
        ServerLog("stage=exit reason=image_replaced_by_installer");
        RequestStopAll();
        return;
      }
    }
  });

  std::atomic<int> ready_count{0};
  auto on_endpoint_ready = [&]() {
    if (ready_count.fetch_add(1, std::memory_order_acq_rel) + 1 == 2) {
      ServerLog("stage=ready instance=%s role=%s userdb=%s "
                   "core=%s",
                   instance_id.c_str(), is_writer ? "writer" : "readonly",
                   is_writer ? "shared" : "isolated",
                   core_bridge.IsReady() ? "ready" : "unavailable");
      if (stop_event_name.empty()) suzu::win::server::SignalInstallReady();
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

  const bool enable_tray = !disable_tray && stop_event_name.empty();
  const bool allow_external_launch = stop_event_name.empty();
  const std::wstring settings_exe =
      (std::filesystem::path(server_dir) / L"settings" / L"SuzuSettings.exe")
          .wstring();
  std::atomic<bool> desktop_menu_ready{false};
  InputMenuService menu_service(
      MakeServerMenuBackend(core_queue, core_bridge, dispatcher, settings_exe,
                            core_user_dir),
      InputMenuConfig{is_writer, allow_external_launch, &desktop_menu_ready});

  // Show a system tray icon during normal desktop sessions.
  UpdateCheckTimer update_timer;
  OfflineAutoSync offline_auto;
  g_shutdown_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (enable_tray) {
    // 关机、重启、注销：GUI 进程收不到控制台事件，只有托盘窗口能收到
    // WM_ENDSESSION。先标记计划退出（之后被系统结束也不算 AI 崩溃），
    // 再请服务正常退出并等它把用户词库写完，最多等 4 秒。
    tray_icon.Start(BuildTrayCallbacks(
        menu_service, settings_exe,
        [&core_bridge]() {
          ServerLog("stage=exit reason=session_end");
          core_bridge.MarkPlannedExit();
          RequestStopAll();
          if (g_shutdown_done != nullptr) {
            WaitForSingleObject(g_shutdown_done, 4000);
          }
        }));
    // 低频更新提醒：只由持有用户数据的实例做，另一个登录会话的只读实例不重复提醒
    if (is_writer) {
      update_timer.Start(settings_exe, dirs.state + L"\\update_state.json",
                         [&tray_icon](const std::wstring& version) {
                           tray_icon.ShowNotification(
                               L"Suzu 有新版本 " + version,
                               L"点这里查看更新。");
                         });
      offline_auto.Start(settings_exe, core_user_dir,
                         {[&core_bridge]() { return core_bridge.Edits(); },
                          [&core_bridge]() { return core_bridge.Composing(); },
                          [&tray_icon]() {
                            tray_icon.ShowNotification(L"WebDAV 同步已暂停", L"点击打开设置，在同步页查看原因。", true);
                          }});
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

  PipeServer render_server(16);
  render_server.SetAllowSandboxedClients(true);
  std::thread render_thread([&]() {
    RunRenderService(render_server, input_pipe_name, dirs.rime, dirs.state + L"\\input_prefs.json");
  });

  // 独立非沙盒桌面菜单管道：默认 owner-only（未标记即 Medium-IL），不放行 AC / Low-IL。
  // 启动失败不阻塞主服务 ready_count，菜单状态查询会自动将桌面管理项置灰降级。
  PipeServer menu_server(16);
  const std::wstring menu_pipe_name = input_pipe_name + L".Menu";
  std::thread menu_thread([&]() {
    const TransportStatus menu_status = menu_server.Run(
        menu_pipe_name,
        [&core_queue, &core_bridge, &dispatcher, &menu_service, policy,
         instance_id, stall_ping_for_test](PipeConnection& conn) {
          HandleConnection(conn, ChannelKind::kMenu, core_queue, core_bridge,
                           dispatcher, policy, instance_id,
                           stall_ping_for_test, &menu_service);
        },
        [&desktop_menu_ready]() {
          desktop_menu_ready.store(true, std::memory_order_release);
        });
    desktop_menu_ready.store(false, std::memory_order_release);
    if (menu_status != TransportStatus::kOk) {
      ServerLog("stage=menu_pipe status=degraded code=%.*s",
                static_cast<int>(TransportStatusName(menu_status).size()),
                TransportStatusName(menu_status).data());
    }
  });

  const TransportStatus input_status = input_server.Run(
      input_pipe_name,
      [&core_queue, &core_bridge, &dispatcher, &menu_service, policy, instance_id,
       stall_ping_for_test](PipeConnection& conn) {
        HandleConnection(conn, ChannelKind::kInput, core_queue, core_bridge,
                         dispatcher, policy, instance_id, stall_ping_for_test,
                         &menu_service);
      },
      on_endpoint_ready);

  menu_server.RequestStop();
  menu_thread.join();
  render_server.RequestStop();
  render_thread.join();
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

  offline_auto.Stop();
  // 同步服务用着核心：先停它（等进行中的会话结束），再销毁核心
  if (device_sync) {
    dispatcher.SetDeviceSync(nullptr);
    device_sync->Stop();
  }

  // Shutdown order: connections stopped & sessions destroyed -> destroy core -> stop queue.
  RunOnCoreQueue(core_queue, "core.shutdown", [&]() { core_bridge.Shutdown(); });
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
  ServerLog("stage=shutdown instance=%s status=%s input=%.*s "
               "control=%.*s",
               instance_id.c_str(), ok ? "ok" : "failed",
               static_cast<int>(TransportStatusName(input_status).size()),
               TransportStatusName(input_status).data(),
               static_cast<int>(TransportStatusName(control_status).size()),
               TransportStatusName(control_status).data());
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
