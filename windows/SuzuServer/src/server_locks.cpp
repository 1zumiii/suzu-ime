#include "server_locks.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>

#include <filesystem>

#include "appearance_store.h"
#include "default_theme.h"

namespace suzu::win::server {

bool EnsureDataDirs(const std::wstring& override_root, DataDirs& out_dirs) {
  std::wstring root = override_root;
  if (root.empty()) {
    PWSTR known_path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE,
                                    nullptr, &known_path)) ||
        known_path == nullptr) {
      return false;
    }
    root = std::wstring(known_path) + L"\\Suzu";
    CoTaskMemFree(known_path);
  }

  out_dirs.root = root;
  out_dirs.rime = root + L"\\rime";
  out_dirs.models = root + L"\\models";
  out_dirs.staging = root + L"\\staging";
  out_dirs.state = root + L"\\state";
  out_dirs.logs = root + L"\\logs";

  std::error_code ec;
  for (const auto& dir :
       {out_dirs.root, out_dirs.rime, out_dirs.models, out_dirs.staging,
        out_dirs.state, out_dirs.logs}) {
    std::filesystem::create_directories(std::filesystem::path(dir), ec);
    if (ec) {
      return false;
    }
  }
  // 核心启动前判断是不是从没用过 Suzu 的新用户（核心随后会写 installation.yaml）
  MarkNewUserForDefaultTheme(out_dirs.rime);
  // 老用户升级时保留显示输入码原值（true），新用户保持默认关闭
  MigrateLegacyShowPreedit(std::filesystem::path(out_dirs.rime).u8string());
  return true;
}

SessionMutex::~SessionMutex() { Release(); }

bool SessionMutex::Acquire(const std::wstring& mutex_name,
                           bool& already_exists) {
  Release();
  already_exists = false;
  HANDLE h = CreateMutexW(nullptr, TRUE, mutex_name.c_str());
  if (h == nullptr) {
    return false;
  }
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    already_exists = true;
    CloseHandle(h);
    return false;
  }
  handle_ = h;
  return true;
}

void SessionMutex::Release() {
  if (handle_ != nullptr) {
    ReleaseMutex(static_cast<HANDLE>(handle_));
    CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
  }
}

WriterLock::~WriterLock() { Release(); }

bool WriterLock::TryAcquire(const std::wstring& lock_file_path) {
  Release();
  HANDLE h = CreateFileW(lock_file_path.c_str(), GENERIC_READ | GENERIC_WRITE,
                         0,  // exclusive share mode: only one writer across sessions
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return false;
  }
  handle_ = h;
  return true;
}

void WriterLock::Release() {
  if (handle_ != nullptr) {
    CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
  }
}

}  // namespace suzu::win::server
