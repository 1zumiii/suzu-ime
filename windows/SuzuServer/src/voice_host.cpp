#include "voice_host.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "server_log.h"
#include "util/json_lite.h"
#include "voice_meter.h"

namespace suzu::win::server {

using protocol::VoiceAction;
using protocol::VoiceResponse;

namespace {

namespace fs = std::filesystem;

constexpr uint32_t kLingerMs = 250;            // 手往往比嘴快，松手后多录一点
constexpr uint64_t kFinishTimeoutMs = 20000;
constexpr uint64_t kLostMs = 3000;             // 前端这么久没来问，当作已经退出，不能一直开着麦克风
constexpr uint64_t kIdleMs = 90000;            // 闲置这么久后结束识别进程，归还内存

// 与设置程序下载的文件一致
constexpr uintmax_t kSpeechSize = 49852403, kPausesSize = 2204103;
constexpr uintmax_t kWeightsSize = 52811488, kVocabSize = 20573;

bool HasSize(const fs::path& p, uintmax_t size) {
  std::error_code ec;
  return fs::file_size(p, ec) == size && !ec;
}

struct Model {
  fs::path weights, vocab;
  bool Ready() const { return HasSize(weights, kWeightsSize) && HasSize(vocab, kVocabSize); }
};

// 纠错用的 PG200 与打字共用：依次找模型库、单模型下载和用户自己放的那份
bool FindLanguageModel(const fs::path& user, const fs::path& models, Model& out) {
  const wchar_t* const name = L"suzu-uer6-pg200.q8_0.gguf";
  const Model places[] = {{user / L"pleroma" / name, user / L"pleroma" / L"suzu-uer.vocab.txt"},
                          {models / name, models / L"PG200.vocab.txt"},
                          {user / L"suzu.gguf", user / L"suzu.vocab.txt"}};
  for (const Model& m : places) {
    if (!m.Ready()) continue;
    out = m;
    return true;
  }
  return false;
}

}  // namespace

void VoiceHost::Results::Take(char kind, uint32_t session, std::string text) {
  std::lock_guard<std::mutex> lock(mutex);
  if (kind == 0 || kind == 'E') {
    broken = true;
    return;
  }
  if (!active || session < oldest || session > latest) return;
  if (kind == 'P') {
    partial = std::move(text);
  } else if (kind == 'T') {
    commit += text;
    partial.clear();
  } else if (kind == 'D') {
    commit += partial;
    partial.clear();
    oldest = session + 1;
    if (session == latest) active = false;
  }
}

VoiceHost::VoiceHost(std::wstring server_dir, std::wstring shared_dir, std::wstring data_dir, std::wstring user_dir,
                     std::wstring models_dir, std::wstring prefs_path)
    : server_dir_(std::move(server_dir)), shared_dir_(std::move(shared_dir)), data_dir_(std::move(data_dir)),
      user_dir_(std::move(user_dir)), models_dir_(std::move(models_dir)), prefs_path_(std::move(prefs_path)) {}

VoiceHost::~VoiceHost() {
  std::lock_guard<std::mutex> lock(mutex_);
  recorder_.reset();
  process_.reset();
}

VoiceResponse VoiceHost::Handle(const void* owner, const protocol::VoiceRequest& req) {
  std::lock_guard<std::mutex> lock(mutex_);
  VoiceResponse out;
  if (req.action == VoiceAction::kConfig) {
    Config(out);
  } else if (req.action == VoiceAction::kStart) {
    Start(owner, out);
  } else if (owner == owner_) {
    if (req.action == VoiceAction::kCancel) Cancel();
    if (req.action == VoiceAction::kFinish) Finish();
    if (req.action != VoiceAction::kCancel) Poll(out);
  }
  return out;
}

void VoiceHost::Leave(const void* owner) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (owner == owner_) Cancel();
}

void VoiceHost::Config(VoiceResponse& out) {
  std::ifstream file(fs::path(prefs_path_), std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  using suzu::input::json::Value;
  std::vector<std::pair<std::string, Value>> prefs;
  std::string why;
  if (!suzu::input::json::parse_flat_object(text, &prefs, &why)) return;
  bool on = false;
  uint32_t vk = VK_RCONTROL, mods = 0;
  for (const auto& [name, v] : prefs) {
    const bool number = v.kind == Value::Number && v.num >= 0 && v.num < 256;
    if (name == "voiceInput") on = v.kind == Value::Bool && v.b;
    if (name == "voiceKey" && number && v.num > 0) vk = static_cast<uint32_t>(v.num);
    if (name == "voiceMods" && number) mods = static_cast<uint32_t>(v.num);
  }
  std::error_code ec;
  if (!on || !fs::exists(fs::path(server_dir_) / L"suzu-voice.exe", ec)) return;
  out.vk = vk;
  out.mods = mods;
}

bool VoiceHost::OpenProcess(std::string& notice) {
  if (process_ != nullptr) {
    std::lock_guard<std::mutex> lock(results_->mutex);
    if (!results_->broken) return true;
  }
  process_.reset();
  const fs::path voice = fs::path(data_dir_) / L"voice";
  const fs::path speech = voice / L"zh.tzf", pauses = voice / L"silero_vad.onnx";
  Model language;
  if (!HasSize(speech, kSpeechSize) || !HasSize(pauses, kPausesSize) ||
      !FindLanguageModel(user_dir_, models_dir_, language)) {
    notice = "语音模型还没下载好，请到设置的“模型与推理”里查看";
    return false;
  }
  std::vector<std::wstring> args{speech.wstring(), pauses.wstring(), language.weights.wstring(),
                                 language.vocab.wstring(), (voice / L"pinyin.bin").wstring(), L"4"};
  for (const wchar_t* name : {L"8105", L"base", L"ext"}) {
    args.push_back((fs::path(shared_dir_) / L"cn_dicts" / (std::wstring(name) + L".dict.yaml")).wstring());
  }
  auto results = std::make_shared<Results>();
  auto process = std::make_shared<VoiceProcess>();
  if (!process->Start((fs::path(server_dir_) / L"suzu-voice.exe").wstring(), args,
                      [results](char kind, uint32_t session, std::string text) {
                        results->Take(kind, session, std::move(text));
                      })) {
    ServerLog("voice start_failed error=%lu", GetLastError());
    notice = "语音输入没能启动，请重试";
    return false;
  }
  results_ = std::move(results);
  process_ = std::move(process);
  return true;
}

void VoiceHost::Start(const void* owner, VoiceResponse& out) {
  if (owner_ != nullptr && owner_ != owner) Cancel();
  EndRecording();  // 上一段还在识别：这一段排在后面，文字依次出来
  if (!OpenProcess(out.notice)) return;
  owner_ = owner;
  asked_ms_ = GetTickCount64();
  finished_ms_ = 0;
  uint32_t session = 0;
  {
    std::lock_guard<std::mutex> lock(results_->mutex);
    session = ++results_->latest;
    if (!results_->active) results_->oldest = session;
    results_->active = true;
    out.partial = results_->partial;
  }
  out.active = 1;
  VoiceMeter::Get().Reset();
  process_->Send('S', session);
  finish_sent_ = std::make_shared<std::atomic<bool>>(false);
  mic_failed_ = std::make_shared<std::atomic<bool>>(false);
  recorder_ = std::make_unique<VoiceRecorder>();
  // 回调在录音线程上，不能碰 mutex_：停止录音时会持着它等录音线程
  recorder_->Start(
      [process = process_, session](const std::vector<int16_t>& pcm, float level) {
        process->Send('A', session, pcm.data(), static_cast<uint32_t>(pcm.size() * sizeof(int16_t)));
        VoiceMeter::Get().Push(level, GetTickCount64());
      },
      [process = process_, session, sent = finish_sent_, failed = mic_failed_](bool opened) {
        if (!opened) *failed = true;
        else if (!sent->exchange(true)) process->Send('F', session);
      });
}

void VoiceHost::EndRecording() {
  if (recorder_ == nullptr) return;
  recorder_.reset();
  if (process_ != nullptr && !finish_sent_->exchange(true)) {
    std::unique_lock<std::mutex> lock(results_->mutex);
    const uint32_t session = results_->latest;
    lock.unlock();
    process_->Send('F', session);
  }
}

void VoiceHost::Finish() {
  if (recorder_ == nullptr || finished_ms_ != 0) return;
  finished_ms_ = GetTickCount64();
  recorder_->Finish(kLingerMs);
  VoiceMeter::Get().Settle(finished_ms_);
}

void VoiceHost::Poll(VoiceResponse& out) {
  asked_ms_ = GetTickCount64();
  bool broken = false;
  {
    std::lock_guard<std::mutex> lock(results_->mutex);
    out.active = results_->active ? 1 : 0;
    out.commit = std::exchange(results_->commit, {});
    out.partial = results_->partial;
    broken = results_->broken;
  }
  if (out.active == 0) {
    owner_ = nullptr;
    recorder_.reset();
    return;
  }
  if (*mic_failed_) out.notice = "麦克风打不开，请检查连接和系统的麦克风权限";
  else if (broken) out.notice = "语音识别中断了，请重试";
  else if (finished_ms_ != 0 && asked_ms_ - finished_ms_ > kFinishTimeoutMs) out.notice = "识别太久没有结果，请重试";
  if (out.notice.empty()) return;
  ServerLog("voice failed mic=%d broken=%d", mic_failed_->load() ? 1 : 0, broken ? 1 : 0);
  // 已经显示的文字留下
  out.commit += std::exchange(out.partial, {});
  out.active = 0;
  Cancel();
  process_.reset();
}

void VoiceHost::Cancel() {
  recorder_.reset();
  owner_ = nullptr;
  if (process_ == nullptr) return;
  {
    std::lock_guard<std::mutex> lock(results_->mutex);
    results_->oldest = results_->latest + 1;
    results_->active = false;
    results_->commit.clear();
    results_->partial.clear();
  }
  process_->Send('C', 0);
}

void VoiceHost::Tick() {
  std::lock_guard<std::mutex> lock(mutex_);
  const uint64_t idle = GetTickCount64() - asked_ms_;
  if (owner_ != nullptr && idle > kLostMs) Cancel();
  if (owner_ == nullptr && process_ != nullptr && idle > kIdleMs) process_.reset();
}

}  // namespace suzu::win::server
