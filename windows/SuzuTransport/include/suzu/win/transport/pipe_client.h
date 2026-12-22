#pragma once

#include <cstdint>
#include <memory>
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

  // 异步收帧，供不能等待的界面线程使用：有数据到达或对端断开时向 hwnd 投递 msg，
  // 收到后调用 TryRecvFrame 直到返回 kTimeout（还没有完整的帧）。
  // 调用后本连接不能再用 RecvFrame。Close 返回后不会再投递新消息。
  TransportStatus StartAsyncRecv(void* hwnd, uint32_t msg);
  TransportStatus TryRecvFrame(protocol::Frame& out_frame);

 private:
  struct AsyncRead;
  bool ArmRead();

  void* handle_ = nullptr;
  std::unique_ptr<AsyncRead> async_;
  protocol::FrameDecoder decoder_;
};

}  // namespace suzu::win::transport
