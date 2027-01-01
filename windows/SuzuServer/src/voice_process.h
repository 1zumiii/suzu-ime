#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace suzu::win::server {

// 语音进程 suzu-voice.exe 的一头，消息格式见 core/voice/voice_service.cpp。
// 识别在单独的进程里做，它占的内存随进程退出归还，出了问题也不影响打字。
class VoiceProcess {
 public:
  // kind 为 0 表示进程已经退出。在读取线程上调用，不能在里面销毁本对象
  using Listener = std::function<void(char kind, uint32_t session, std::string text)>;

  ~VoiceProcess();
  bool Start(const std::wstring& exe, const std::vector<std::wstring>& args, Listener listener);
  // 进程已经退出时什么也不做
  void Send(char kind, uint32_t session, const void* data = nullptr, uint32_t size = 0);

 private:
  void Read();

  std::mutex write_mutex_;
  HANDLE input_ = nullptr;
  HANDLE output_ = nullptr;
  HANDLE process_ = nullptr;
  std::thread reader_;
  Listener listener_;
};

}  // namespace suzu::win::server
