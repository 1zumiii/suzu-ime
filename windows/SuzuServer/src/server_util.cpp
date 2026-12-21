#include "server_util.h"

#include <windows.h>

#include <filesystem>
#include <iterator>
#include <sstream>
#include <vector>

namespace suzu::win::server {

std::string GenerateInstanceId() {
  const DWORD pid = GetCurrentProcessId();
  const ULONGLONG ticks = GetTickCount64();
  LARGE_INTEGER qpc{};
  QueryPerformanceCounter(&qpc);
  std::ostringstream oss;
  oss << "suzu-" << pid << "-" << ticks << "-" << qpc.QuadPart;
  return oss.str();
}

std::wstring GetServerExeDir() {
  wchar_t buf[MAX_PATH * 4]{};
  DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) {
    return {};
  }
  return std::filesystem::path(buf).parent_path().wstring();
}

std::wstring GetDefaultSharedDir() {
  const std::wstring dir = GetServerExeDir();
  if (dir.empty()) {
    return {};
  }
  return (std::filesystem::path(dir) / L"share").wstring();
}

void SendError(suzu::win::transport::PipeConnection& conn,
               uint32_t request_id,
               suzu::win::protocol::ErrorCode code,
               const std::string& detail) {
  suzu::win::protocol::ErrorResponse err{code, detail};
  std::vector<uint8_t> payload;
  if (suzu::win::protocol::EncodeErrorResponse(err, payload) ==
      suzu::win::protocol::ErrorCode::kOk) {
    conn.SendFrame(static_cast<uint16_t>(suzu::win::protocol::MessageType::kErrorResponse),
                   request_id, payload, 2000);
  }
}

}  // namespace suzu::win::server
