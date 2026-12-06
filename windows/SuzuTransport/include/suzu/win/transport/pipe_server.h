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
  PipeConnection(void* raw_handle,
                 void* stop_event,
                 uint32_t client_pid,
                 uint32_t client_session_id,
                 std::wstring client_image_path = {});
  ~PipeConnection();

  PipeConnection(const PipeConnection&) = delete;
  PipeConnection& operator=(const PipeConnection&) = delete;

  uint32_t client_pid() const noexcept { return client_pid_; }
  uint32_t client_session_id() const noexcept { return client_session_id_; }
  const std::wstring& client_image_path() const noexcept {
    return client_image_path_;
  }
  bool IsStopRequested() const noexcept;

  // Receives the next frame; returns kStopped immediately when server stop is
  // signaled. Pass timeout_ms = 0xFFFFFFFFu (INFINITE) for idle wait.
  TransportStatus RecvFrame(protocol::Frame& out_frame, uint32_t timeout_ms);
  TransportStatus SendFrame(uint16_t message_type,
                            uint32_t request_id,
                            const std::vector<uint8_t>& payload,
                            uint32_t timeout_ms);
  void Close();

 private:
  void* handle_ = nullptr;
  void* stop_event_ = nullptr;
  uint32_t client_pid_ = 0;
  uint32_t client_session_id_ = 0;
  std::wstring client_image_path_;
  protocol::FrameDecoder decoder_;
};

using ConnectionHandler = std::function<void(PipeConnection&)>;

class PipeServer {
 public:
  static constexpr size_t kDefaultMaxConnections = 256;

  explicit PipeServer(size_t max_connections = kDefaultMaxConnections);
  ~PipeServer();

  PipeServer(const PipeServer&) = delete;
  PipeServer& operator=(const PipeServer&) = delete;

  // Restricts accepted connections to clients whose executable image path
  // matches one of the specified paths (canonical, case-insensitive).
  // Empty list allows any same-user, same-session client.
  void SetAllowedClientImages(std::vector<std::wstring> allowed_paths);

  // Starts listening on pipe_name with FILE_FLAG_FIRST_PIPE_INSTANCE on the
  // initial instance and an owner-only DACL (fails closed if ACL creation fails).
  // Signals on_ready once the first pipe instance is created.
  TransportStatus Run(const std::wstring& pipe_name,
                      ConnectionHandler handler,
                      std::function<void()> on_ready = nullptr);

  void RequestStop();

 private:
  size_t max_connections_;
  void* stop_event_ = nullptr;
  std::vector<std::wstring> allowed_client_images_;
};

}  // namespace suzu::win::transport
