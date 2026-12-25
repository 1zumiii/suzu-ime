// SuzuMcp.exe：AI 应用连接的主题 MCP 入口。真正的服务是 settings\SuzuSettings.exe theme mcp，这里只逐行转发。
//
// 覆盖安装要换掉 SuzuSettings.exe，会先结束它。这个小程序不受影响，AI 应用的连接一直在：下一个请求来时
// 启动新版接着用。它自己被换下时只是改了名，仍能运行到 AI 应用退出，见 SuzuSetup/src/swap_dir.cpp。
//
// 与服务约定（--relay）：每转过去一行，服务一定回一行，没有话要回时回空行。
// 参数原样转给服务。退出码：0 对方关闭了连接，1 服务反复启动不了。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <string>

#include "server_lifecycle.h"

namespace {

// 安装时新文件还没全部换好，起不来就等一等。InstallHold 自己最多有效 3 分钟
constexpr int kStartTries = 60;
constexpr DWORD kStartRetryMs = 500;
constexpr DWORD kExitWaitMs = 5000;

void Log(const char* what, DWORD code) {
  std::fprintf(stderr, "[suzu_mcp] %s error=%lu\n", what, code);
  std::fflush(stderr);
}

bool WriteAll(HANDLE to, const std::string& text) {
  size_t at = 0;
  while (at < text.size()) {
    DWORD n = 0;
    if (!WriteFile(to, text.data() + at, static_cast<DWORD>(text.size() - at), &n, nullptr) || n == 0) return false;
    at += n;
  }
  return true;
}

// 逐行读，结果不含换行符
class LineReader {
 public:
  bool Next(HANDLE from, std::string& line) {
    for (size_t scanned = 0;;) {
      const size_t end = buffer_.find('\n', scanned);
      if (end != std::string::npos) {
        line = buffer_.substr(0, end);
        buffer_.erase(0, end + 1);
        return true;
      }
      scanned = buffer_.size();
      char chunk[65536];
      DWORD n = 0;
      if (!ReadFile(from, chunk, sizeof(chunk), &n, nullptr) || n == 0) {
        line = std::move(buffer_);  // 最后一行可能没有换行符
        buffer_.clear();
        return !line.empty();
      }
      buffer_.append(chunk, n);
    }
  }
  void Clear() { buffer_.clear(); }

 private:
  std::string buffer_;
};

class Service {
 public:
  Service(std::wstring exe, std::wstring args) : exe_(std::move(exe)), args_(std::move(args)) {
    // 这个程序怎么退出，服务都跟着结束
    job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
  }

  bool Running() const { return process_ != nullptr; }

  bool Start() {
    for (int i = 0; i < kStartTries; ++i) {
      if (i > 0) Sleep(kStartRetryMs);
      while (suzu::win::server::InstallHoldActive()) Sleep(kStartRetryMs);
      if (Launch()) return true;
    }
    return false;
  }

  // 转一行过去，等它回一行
  bool Ask(const std::string& line, std::string& reply) {
    return WriteAll(in_, line + "\n") && reader_.Next(out_, reply);
  }

  void Stop() {
    if (in_ != nullptr) CloseHandle(in_);
    if (process_ != nullptr) WaitForSingleObject(process_, kExitWaitMs);
    if (out_ != nullptr) CloseHandle(out_);
    if (process_ != nullptr) CloseHandle(process_);
    in_ = out_ = process_ = nullptr;
    reader_.Clear();
  }

 private:
  bool Launch() {
    HANDLE child_in = nullptr, child_out = nullptr;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    if (!CreatePipe(&child_in, &in_, &sa, 0)) return false;
    if (!CreatePipe(&out_, &child_out, &sa, 0)) {
      CloseHandle(child_in);
      Stop();
      return false;
    }
    SetHandleInformation(in_, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = child_in;
    si.hStdOutput = child_out;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (si.hStdError != nullptr) SetHandleInformation(si.hStdError, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    std::wstring cmd = L"\"" + exe_ + L"\" theme mcp --relay" + args_;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(exe_.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
                                   nullptr, nullptr, &si, &pi);
    if (!ok) Log("cannot start service", GetLastError());
    CloseHandle(child_in);
    CloseHandle(child_out);
    if (!ok) {
      Stop();
      return false;
    }
    AssignProcessToJobObject(job_, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    return true;
  }

  const std::wstring exe_, args_;
  HANDLE job_ = nullptr, process_ = nullptr, in_ = nullptr, out_ = nullptr;
  LineReader reader_;
};

std::wstring SettingsPath() {
  std::wstring path(32768, L'\0');
  path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return path.substr(0, path.find_last_of(L'\\')) + L"\\settings\\SuzuSettings.exe";
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR args, int) {
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
  Service service(SettingsPath(), args != nullptr && *args != L'\0' ? L" " + std::wstring(args) : L"");
  LineReader reader;
  std::string line, reply;
  bool started = false;
  while (reader.Next(in, line)) {
    if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
    // 服务中途被安装程序结束时换新版重做这一行，再不行就不是安装的缘故
    bool done = false;
    for (int i = 0; i < 2 && !done; ++i) {
      if (!service.Running()) {
        if (!service.Start()) break;
        // 新版的工具可能有增减，请对方重新取一次列表
        if (started) WriteAll(out, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/tools/list_changed\"}\n");
        started = true;
      }
      done = service.Ask(line, reply);
      if (!done) service.Stop();
    }
    if (!done) {
      Log("service keeps failing", GetLastError());
      return 1;
    }
    if (reply.find_first_not_of(" \t\r") != std::string::npos && !WriteAll(out, reply + "\n")) break;
  }
  service.Stop();
  return 0;
}
