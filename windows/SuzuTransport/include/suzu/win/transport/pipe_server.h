#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <suzu/win/protocol/frame.h>
#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::transport {

class PipeConnection {
 public:
  explicit PipeConnection(void* raw_handle, uint32_t client_pid, uint32_t client_session_id);
  ~PipeConnection();

  PipeConnection(const PipeConnection&) = delete;
  PipeConnection& operator=(const PipeConnection&) = delete;

  uint32_t client_pid() const noexcept { return client_pid_; }
  uint32_t client_session_id() const noexcept { return client_session_id_; }

  TransportStatus RecvFrame(protocol::Frame& out_frame, uint32_t timeout_ms);
  TransportStatus SendFrame(uint16_t message_type,
                            uint32_t request_id,
                            const std::vector<uint8_t>& payload,
                            uint32_t timeout_ms);
  void Close();

 private:
  void* handle_ = nullptr;
  uint32_t client_pid_ = 0;
  uint32_t client_session_id_ = 0;
  protocol::FrameDecoder decoder_;
};

using ConnectionHandler = std::function<void(PipeConnection&)>;

class PipeServer {
 public:
  PipeServer();
  ~PipeServer();

  PipeServer(const PipeServer&) = delete;
  PipeServer& operator=(const PipeServer&) = delete;

  // Starts listening on pipe_name and invokes handler on a worker thread per
  // accepted connection. Signals ready_callback once the first pipe instance is
  // created and listening.
  TransportStatus Run(const std::wstring& pipe_name,
                      ConnectionHandler handler,
                      std::function<void()> on_ready = nullptr);

  void RequestStop();

 private:
  void* stop_event_ = nullptr;
};

}  // namespace suzu::win::transport
