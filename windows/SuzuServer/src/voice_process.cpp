#include "voice_process.h"

#include <array>
#include <memory>

namespace suzu::win::server {
namespace {

constexpr uint32_t kLongest = 1 << 20;

bool ReadAll(HANDLE file, void* data, uint32_t size) {
  auto* at = static_cast<char*>(data);
  while (size > 0) {
    DWORD got = 0;
    if (!ReadFile(file, at, size, &got, nullptr) || got == 0) return false;
    at += got;
    size -= got;
  }
  return true;
}

bool WriteAll(HANDLE file, const void* data, uint32_t size) {
  auto* at = static_cast<const char*>(data);
  while (size > 0) {
    DWORD put = 0;
    if (!WriteFile(file, at, size, &put, nullptr) || put == 0) return false;
    at += put;
    size -= put;
  }
  return true;
}

void Put(uint8_t* at, uint32_t v) {
  for (int i = 0; i < 4; ++i) at[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t Take(const uint8_t* at) {
  return at[0] | at[1] << 8 | at[2] << 16 | static_cast<uint32_t>(at[3]) << 24;
}

void Close(HANDLE& h) {
  if (h != nullptr) CloseHandle(h);
  h = nullptr;
}

}  // namespace

bool VoiceProcess::Start(const std::wstring& exe, const std::vector<std::wstring>& args, Listener listener) {
  listener_ = std::move(listener);
  HANDLE child_in = nullptr, child_out = nullptr;
  if (!CreatePipe(&child_in, &input_, nullptr, 1 << 18)) return false;
  if (!CreatePipe(&output_, &child_out, nullptr, 0)) {
    Close(child_in);
    return false;
  }
  SetHandleInformation(child_in, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  SetHandleInformation(child_out, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);

  // 只把这两个句柄交给子进程
  std::array<HANDLE, 2> inherited{child_in, child_out};
  SIZE_T bytes = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
  const auto room = std::make_unique<char[]>(bytes);
  auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room.get());
  bool ok = InitializeProcThreadAttributeList(attributes, 1, 0, &bytes) != FALSE;
  const bool listed = ok;
  ok = ok && UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
                                       sizeof(inherited), nullptr, nullptr);
  std::wstring line = L"\"" + exe + L"\"";
  for (const auto& arg : args) line += L" \"" + arg + L"\"";
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof(si);
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = child_in;
  si.StartupInfo.hStdOutput = child_out;
  si.lpAttributeList = attributes;
  PROCESS_INFORMATION pi{};
  ok = ok && CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE,
                            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                            &si.StartupInfo, &pi);
  if (listed) DeleteProcThreadAttributeList(attributes);
  Close(child_in);
  Close(child_out);
  if (!ok) return false;
  CloseHandle(pi.hThread);
  process_ = pi.hProcess;
  reader_ = std::thread([this] { Read(); });
  return true;
}

void VoiceProcess::Read() {
  std::array<uint8_t, 9> head{};
  while (ReadAll(output_, head.data(), static_cast<uint32_t>(head.size()))) {
    const uint32_t size = Take(head.data() + 5);
    if (size > kLongest) break;
    std::string text(size, '\0');
    if (size > 0 && !ReadAll(output_, text.data(), size)) break;
    listener_(static_cast<char>(head[0]), Take(head.data() + 1), std::move(text));
  }
  listener_(0, 0, {});
}

void VoiceProcess::Send(char kind, uint32_t session, const void* data, uint32_t size) {
  std::lock_guard<std::mutex> lock(write_mutex_);
  if (input_ == nullptr) return;
  std::array<uint8_t, 9> head{static_cast<uint8_t>(kind)};
  Put(head.data() + 1, session);
  Put(head.data() + 5, size);
  if (!WriteAll(input_, head.data(), static_cast<uint32_t>(head.size())) ||
      (size > 0 && !WriteAll(input_, data, size))) {
    Close(input_);
  }
}

VoiceProcess::~VoiceProcess() {
  {
    std::lock_guard<std::mutex> lock(write_mutex_);
    Close(input_);  // 语音进程读到输入结束就会退出
  }
  if (process_ != nullptr && WaitForSingleObject(process_, 1000) != WAIT_OBJECT_0) TerminateProcess(process_, 1);
  if (reader_.joinable()) reader_.join();
  Close(output_);
  Close(process_);
}

}  // namespace suzu::win::server
