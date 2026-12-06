#include <suzu/win/transport/pipe_endpoint.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <sddl.h>

#include <vector>

namespace suzu::win::transport {

bool GetCurrentUserSid(std::wstring& out_sid) {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return false;
  }

  DWORD needed = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
  if (needed == 0) {
    CloseHandle(token);
    return false;
  }

  std::vector<uint8_t> buf(needed);
  if (!GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
    CloseHandle(token);
    return false;
  }
  CloseHandle(token);

  auto* token_user = reinterpret_cast<TOKEN_USER*>(buf.data());
  LPWSTR sid_str = nullptr;
  if (!ConvertSidToStringSidW(token_user->User.Sid, &sid_str)) {
    return false;
  }
  out_sid.assign(sid_str);
  LocalFree(sid_str);
  return true;
}

uint32_t GetCurrentSessionId() {
  DWORD session_id = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &session_id);
  return static_cast<uint32_t>(session_id);
}

std::wstring BuildDefaultPipeName() {
  std::wstring sid;
  if (!GetCurrentUserSid(sid)) {
    sid = L"unknown";
  }
  return L"\\\\.\\pipe\\Suzu." + sid + L"." + std::to_wstring(GetCurrentSessionId());
}

std::wstring BuildDefaultServerMutexName() {
  std::wstring sid;
  if (!GetCurrentUserSid(sid)) {
    sid = L"unknown";
  }
  return L"Local\\SuzuServer." + sid + L"." + std::to_wstring(GetCurrentSessionId());
}

bool Utf8ToWide(std::string_view utf8, std::wstring& out_wide) {
  out_wide.clear();
  if (utf8.empty()) {
    return true;
  }
  const int needed = MultiByteToWideChar(
      CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
      nullptr, 0);
  if (needed <= 0) {
    return false;
  }
  out_wide.resize(static_cast<size_t>(needed));
  const int written = MultiByteToWideChar(
      CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
      out_wide.data(), needed);
  return written == needed;
}

bool WideToUtf8(std::wstring_view wide, std::string& out_utf8) {
  out_utf8.clear();
  if (wide.empty()) {
    return true;
  }
  const int needed = WideCharToMultiByte(
      CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
      nullptr, 0, nullptr, nullptr);
  if (needed <= 0) {
    return false;
  }
  out_utf8.resize(static_cast<size_t>(needed));
  const int written = WideCharToMultiByte(
      CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
      out_utf8.data(), needed, nullptr, nullptr);
  return written == needed;
}

}  // namespace suzu::win::transport
