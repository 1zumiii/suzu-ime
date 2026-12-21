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

  // not_found_ms：管道不存在（服务没在运行）时最多重试多久，缺省等满 timeout_ms。
  // 服务换下一个管道实例的空当里也会短暂“找不到”，所以不能一次就放弃。
  TransportStatus Connect(const std::wstring& pipe_name, uint32_t timeout_ms,
                          uint32_t not_found_ms = 0xFFFFFFFFu);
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
