#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

namespace suzu::win::server {

// 一次录音：16 kHz 单声道 16 位，系统负责换算。回调都在录音线程上
class VoiceRecorder {
 public:
  using Sink = std::function<void(const std::vector<int16_t>& pcm, float level)>;

  ~VoiceRecorder() { Stop(); }
  // done(false) 表示麦克风打不开；否则在最后一块录音之后以 done(true) 结束
  void Start(Sink sink, std::function<void(bool opened)> done);
  // 再录 linger_ms 后自己停下，不等待
  void Finish(uint32_t linger_ms);
  // 马上停下，返回后不再有回调
  void Stop();

 private:
  void Run(const Sink& sink, const std::function<void(bool)>& done);

  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<uint64_t> until_ms_{UINT64_MAX};
};

}  // namespace suzu::win::server
