#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include <suzu/win/protocol/messages.h>

#include "voice_process.h"
#include "voice_recorder.h"

namespace suzu::win::server {

// 语音输入“千言万语”的服务端：录音、识别进程和结果。同一时间只有一个输入框在听写。
// 前端按住快捷键时发 kStart，期间定时 kPoll 取文字，松手发 kFinish（见 protocol::VoiceAction）。
class VoiceHost {
 public:
  // data_dir 是 %LOCALAPPDATA%\Suzu，语音模型在它的 voice 目录。user_dir、models_dir 里找纠错用的 PG200
  VoiceHost(std::wstring server_dir, std::wstring shared_dir, std::wstring data_dir, std::wstring user_dir,
            std::wstring models_dir, std::wstring prefs_path);
  ~VoiceHost();

  // owner 区分连接。连接断开时调用 Leave
  protocol::VoiceResponse Handle(const void* owner, const protocol::VoiceRequest& req);
  void Leave(const void* owner);
  // 每隔几秒调用一次：前端没了就停止录音，闲置久了就结束识别进程
  void Tick();

 private:
  // 识别进程在自己的线程上写，其余线程读
  struct Results {
    std::mutex mutex;
    uint32_t oldest = 1, latest = 0;  // 还在等结果的听写，更早的结果都不要了
    bool active = false;
    bool broken = false;              // 进程退出了
    std::string commit, partial;
    void Take(char kind, uint32_t session, std::string text);
  };

  void Config(protocol::VoiceResponse& out);
  void Start(const void* owner, protocol::VoiceResponse& out);
  void Poll(protocol::VoiceResponse& out);
  void Finish();
  void Cancel();
  // 结束录音，并告诉识别进程这一段说完了
  void EndRecording();
  bool OpenProcess(std::string& notice);

  const std::wstring server_dir_, shared_dir_, data_dir_, user_dir_, models_dir_, prefs_path_;
  std::mutex mutex_;
  const void* owner_ = nullptr;
  std::shared_ptr<Results> results_;
  std::shared_ptr<VoiceProcess> process_;
  std::unique_ptr<VoiceRecorder> recorder_;
  std::shared_ptr<std::atomic<bool>> finish_sent_;
  std::shared_ptr<std::atomic<bool>> mic_failed_;
  uint64_t asked_ms_ = 0;     // 前端最近一次来问
  uint64_t finished_ms_ = 0;  // 松手的时间，还在听时为 0
};

}  // namespace suzu::win::server
