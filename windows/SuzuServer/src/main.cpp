#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <suzu/win/protocol/errors.h>
#include <suzu/win/protocol/frame.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_endpoint.h>
#include <suzu/win/transport/pipe_server.h>

#include "core_queue.h"
#include "server_locks.h"

namespace {

using namespace suzu::win::protocol;
using namespace suzu::win::transport;
using namespace suzu::win::server;

PipeServer* g_input_server = nullptr;
PipeServer* g_control_server = nullptr;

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

void HandleConnection(PipeConnection& conn,
                      ChannelKind allowed_channel,
                      CoreQueue& core_queue,
                      const ServerVersionPolicy& policy,
                      const std::string& instance_id,
                      bool stall_ping_for_test) {
  bool handshake_done = false;

  for (;;) {
    Frame frame;
    // Wait indefinitely while idle; RecvFrame returns kStopped immediately on shutdown.
    const TransportStatus ts = conn.RecvFrame(frame, INFINITE);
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
        // Test-only mode: withhold reply until client disconnects or server stops.
        Frame dummy;
        conn.RecvFrame(dummy, INFINITE);
        return;
      }

      auto prom = std::make_shared<std::promise<PingResponse>>();
      auto fut = prom->get_future();
      const bool queued = core_queue.Enqueue(
          [prom, ping_req, instance_id]() {
            PingResponse resp;
            resp.nonce = ping_req.nonce;
            resp.echo_tag = ping_req.echo_tag;
            resp.server_instance_id = instance_id;
            prom->set_value(std::move(resp));
          });
      if (!queued) {
        SendError(conn, req_id, ErrorCode::kQueueFull, "core queue full");
        continue;
      }

      const PingResponse ping_resp = fut.get();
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

    SendError(conn, req_id, ErrorCode::kUnknownMessageType,
              "unknown message type");
  }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  std::wstring input_pipe_name;
  std::wstring control_pipe_name;
  std::wstring mutex_name;
  std::wstring data_dir_override;
  std::wstring ready_event_name;
  std::wstring stop_event_name;
  std::string instance_id_override;
  bool stall_ping_for_test = false;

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
    } else if (arg == L"--ready-event" && i + 1 < argc) {
      ready_event_name = argv[++i];
    } else if (arg == L"--stop-event" && i + 1 < argc) {
      stop_event_name = argv[++i];
    } else if (arg == L"--instance-id" && i + 1 < argc) {
      WideToUtf8(argv[++i], instance_id_override);
#if defined(SUZU_WIN_ENABLE_TEST_FLAGS)
    } else if (arg == L"--stall-ping") {
      stall_ping_for_test = true;
#endif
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
    mutex_name = BuildDefaultServerMutexName();
  }
  if (input_pipe_name.empty() || control_pipe_name.empty() || mutex_name.empty()) {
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

  WriterLock writer_lock;
  const bool is_writer = writer_lock.TryAcquire(dirs.state + L"\\writer.lock");
  const std::string instance_id =
      instance_id_override.empty() ? GenerateInstanceId() : instance_id_override;

  CoreQueue core_queue(64);
  core_queue.Start();

  ServerVersionPolicy policy;
  policy.protocol_major = kProtocolMajorV1;
  policy.min_minor = kProtocolMinorV0;
  policy.max_minor = kProtocolMinorV0;
  policy.input_capabilities = kCapPing;
  policy.control_capabilities = kCapPing | kCapControlStatus;

  PipeServer input_server(256);
  PipeServer control_server(16);
  g_input_server = &input_server;
  g_control_server = &control_server;
  SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

  std::thread stop_watcher;
  HANDLE stop_watcher_quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  HANDLE ext_stop_ev = nullptr;
  if (!stop_event_name.empty()) {
    ext_stop_ev = CreateEventW(nullptr, TRUE, FALSE, stop_event_name.c_str());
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

  std::atomic<int> ready_count{0};
  auto on_endpoint_ready = [&]() {
    if (ready_count.fetch_add(1, std::memory_order_acq_rel) + 1 == 2) {
      std::fprintf(stderr,
                   "[suzu_server] stage=ready instance=%s role=%s\n",
                   instance_id.c_str(), is_writer ? "writer" : "readonly");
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

  TransportStatus control_status = TransportStatus::kOk;
  std::thread control_thread([&]() {
    control_status = control_server.Run(
        control_pipe_name,
        [&core_queue, policy, instance_id,
         stall_ping_for_test](PipeConnection& conn) {
          HandleConnection(conn, ChannelKind::kControl, core_queue, policy,
                           instance_id, stall_ping_for_test);
        },
        on_endpoint_ready);
    if (control_status != TransportStatus::kOk) {
      input_server.RequestStop();
    }
  });

  const TransportStatus input_status = input_server.Run(
      input_pipe_name,
      [&core_queue, policy, instance_id,
       stall_ping_for_test](PipeConnection& conn) {
        HandleConnection(conn, ChannelKind::kInput, core_queue, policy,
                         instance_id, stall_ping_for_test);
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
  if (ext_stop_ev != nullptr) {
    CloseHandle(ext_stop_ev);
  }
  if (stop_watcher_quit != nullptr) {
    CloseHandle(stop_watcher_quit);
  }

  g_input_server = nullptr;
  g_control_server = nullptr;
  core_queue.Stop();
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
