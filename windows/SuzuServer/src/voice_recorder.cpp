#include "voice_recorder.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace suzu::win::server {
namespace {

constexpr DWORD kRate = 16000;
constexpr size_t kBlock = kRate * 8 / 100;  // 80 毫秒，与声波的一格对应

float Loudness(const std::vector<int16_t>& pcm) {
  double sum = 0;
  for (const int16_t v : pcm) sum += static_cast<double>(v) * v;
  const double level = 20 * std::log10(std::sqrt(sum / (std::max)(pcm.size(), size_t{1})) / 32767 + 1e-6);
  return static_cast<float>(std::clamp((level + 55) / 40, 0.0, 1.0));
}

}  // namespace

void VoiceRecorder::Start(Sink sink, std::function<void(bool)> done) {
  thread_ = std::thread([this, sink = std::move(sink), done = std::move(done)] { Run(sink, done); });
}

void VoiceRecorder::Finish(uint32_t linger_ms) { until_ms_ = GetTickCount64() + linger_ms; }

void VoiceRecorder::Stop() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
}

void VoiceRecorder::Run(const Sink& sink, const std::function<void(bool)>& done) {
  WAVEFORMATEX format{};
  format.wFormatTag = WAVE_FORMAT_PCM;
  format.nChannels = 1;
  format.nSamplesPerSec = kRate;
  format.wBitsPerSample = 16;
  format.nBlockAlign = 2;
  format.nAvgBytesPerSec = kRate * 2;
  const HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  HWAVEIN device = nullptr;
  if (ready == nullptr || waveInOpen(&device, WAVE_MAPPER, &format, reinterpret_cast<DWORD_PTR>(ready), 0,
                                     CALLBACK_EVENT) != MMSYSERR_NOERROR) {
    if (ready != nullptr) CloseHandle(ready);
    if (!stop_) done(false);
    return;
  }
  std::array<std::vector<int16_t>, 4> blocks;
  std::array<WAVEHDR, 4> headers{};
  for (size_t i = 0; i < blocks.size(); ++i) {
    blocks[i].resize(kBlock);
    headers[i].lpData = reinterpret_cast<LPSTR>(blocks[i].data());
    headers[i].dwBufferLength = static_cast<DWORD>(kBlock * sizeof(int16_t));
    waveInPrepareHeader(device, &headers[i], sizeof(WAVEHDR));
    waveInAddBuffer(device, &headers[i], sizeof(WAVEHDR));
  }
  const bool opened = waveInStart(device) == MMSYSERR_NOERROR;
  size_t next = 0;  // 各块按放进去的次序录满
  while (opened && !stop_ && GetTickCount64() < until_ms_) {
    WaitForSingleObject(ready, 50);
    while (!stop_ && (headers[next].dwFlags & WHDR_DONE) != 0) {
      WAVEHDR& h = headers[next];
      const std::vector<int16_t> pcm(blocks[next].begin(), blocks[next].begin() + h.dwBytesRecorded / sizeof(int16_t));
      if (!pcm.empty()) sink(pcm, Loudness(pcm));
      h.dwFlags &= ~static_cast<DWORD>(WHDR_DONE);
      h.dwBytesRecorded = 0;
      waveInAddBuffer(device, &h, sizeof(WAVEHDR));
      next = (next + 1) % headers.size();
    }
  }
  waveInReset(device);
  for (WAVEHDR& h : headers) waveInUnprepareHeader(device, &h, sizeof(WAVEHDR));
  waveInClose(device);
  CloseHandle(ready);
  if (!stop_) done(opened);
}

}  // namespace suzu::win::server
