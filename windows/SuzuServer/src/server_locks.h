#pragma once

#include <string>

namespace suzu::win::server {

struct DataDirs {
  std::wstring root;
  std::wstring rime;
  std::wstring models;
  std::wstring staging;
  std::wstring state;
  std::wstring logs;
};

// Resolves LocalAppData\Suzu using SHGetKnownFolderPath when override_root is empty,
// and creates the standard subdirectories.
bool EnsureDataDirs(const std::wstring& override_root, DataDirs& out_dirs);

class SessionMutex {
 public:
  SessionMutex() = default;
  ~SessionMutex();

  SessionMutex(const SessionMutex&) = delete;
  SessionMutex& operator=(const SessionMutex&) = delete;

  // Returns true if acquired as the sole owner; sets already_exists=true if
  // another SuzuServer is already running in this login session.
  bool Acquire(const std::wstring& mutex_name, bool& already_exists);
  void Release();

 private:
  void* handle_ = nullptr;
};

class WriterLock {
 public:
  WriterLock() = default;
  ~WriterLock();

  WriterLock(const WriterLock&) = delete;
  WriterLock& operator=(const WriterLock&) = delete;

  // Attempts to acquire the account-level exclusive writer lock file.
  // Returns true if this process owns write access to userdb; false means
  // another session holds it and this instance should run in read-only mode.
  bool TryAcquire(const std::wstring& lock_file_path);
  bool IsWriter() const noexcept { return handle_ != nullptr; }
  void Release();

 private:
  void* handle_ = nullptr;
};

}  // namespace suzu::win::server
