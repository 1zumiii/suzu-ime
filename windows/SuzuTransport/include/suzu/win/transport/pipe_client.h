#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <suzu/win/protocol/frame.h>
#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::transport {

class PipeClient {
 public:
  PipeClient();
  ~PipeClient();

  PipeClient(const PipeClient&) = delete;
  PipeClient& operator=(const PipeClient&) = delete;

  TransportStatus Connect(const std::wstring& pipe_name, uint32_t timeout_ms);
  void Close();
  bool IsConnected() const noexcept;
  // 对端（服务）是否还在：不收发数据，只问系统管道有没有断。未连接返回 false。
  bool IsPeerAlive() const noexcept;

  TransportStatus SendRaw(const uint8_t* data, size_t size, uint32_t timeout_ms);
  TransportStatus SendFrame(uint16_t message_type,
                            uint32_t request_id,
                            const std::vector<uint8_t>& payload,
                            uint32_t timeout_ms);
  TransportStatus RecvFrame(protocol::Frame& out_frame, uint32_t timeout_ms);

 private:
  void* handle_ = nullptr;
  protocol::FrameDecoder decoder_;
};

}  // namespace suzu::win::transport
