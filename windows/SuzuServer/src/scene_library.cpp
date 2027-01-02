#include "scene_library.h"

#include <algorithm>
#include <cstdio>

#include "candidate_window_helpers.h"

namespace suzu::win::tip {

namespace {

constexpr ULONGLONG kCheckIntervalMs = 250;
constexpr DWORD kMaxThemeBytes = 256 * 1024;
constexpr DWORD kMaxAssetBytes = 8 * 1024 * 1024;
// 候选窗同一时刻只有一个；换程序时新旧两个连接可能短暂并存
constexpr size_t kMaxIdle = 2;

ULONGLONG ModifiedTime(const std::wstring& path) {
  WIN32_FILE_ATTRIBUTE_DATA a{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return 0;
  return (static_cast<ULONGLONG>(a.ftLastWriteTime.dwHighDateTime) << 32) |
         a.ftLastWriteTime.dwLowDateTime;
}

template <class Bytes>
bool ReadWholeFile(const std::wstring& path, DWORD max_bytes, Bytes& out) {
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size{};
  bool ok = GetFileSizeEx(f, &size) && size.QuadPart > 0 && size.QuadPart <= max_bytes;
  if (ok) {
    out.resize(static_cast<size_t>(size.QuadPart));
    DWORD got = 0;
    ok = ReadFile(f, &out[0], static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size();
  }
  CloseHandle(f);
  return ok;
}

// 文件名只收字母、数字和 . _ -，与外观配置的校验一致，不会跳出 scenes 目录
bool IsPlainName(const std::string& s) {
  return !s.empty() && s.size() <= 180 && s[0] != '.' && s.find("..") == std::string::npos &&
         std::all_of(s.begin(), s.end(), [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-';
         });
}

std::wstring Widen(const std::string& ascii) { return std::wstring(ascii.begin(), ascii.end()); }

std::vector<std::wstring> SceneDirs(const std::wstring& user_dir) {
  std::vector<std::wstring> dirs;
  if (!user_dir.empty()) dirs.push_back(user_dir + L"\\scenes\\");
  if (const std::wstring shared = FindSharedPath(L"scenes"); !shared.empty()) dirs.push_back(shared + L"\\");
  return dirs;
}

}  // namespace

SceneLibrary::Result SceneLibrary::Load(const std::wstring& user_dir, const std::string& id) {
  std::lock_guard<std::mutex> lock(mu_);
  if (id.empty()) {
    id_.clear();
    current_ = {};
    files_.clear();
    idle_.clear();
    return {};
  }
  const ULONGLONG now = GetTickCount64();
  if (id == id_ && user_dir == user_dir_) {
    if (!stale_ && now - checked_ms_ < kCheckIntervalMs) return current_;
    checked_ms_ = now;
    if (!stale_ && std::all_of(files_.begin(), files_.end(),
                    [](const Stamp& f) { return ModifiedTime(f.first) == f.second; })) {
      return current_;
    }
  } else {
    current_ = {};
    for (const auto& canvas : idle_) canvas->motion.Reset();  // 换了主题，留着的状态对不上
  }
  id_ = id;
  user_dir_ = user_dir;
  checked_ms_ = now;
  Read(user_dir, id);
  return current_;
}

bool SceneLibrary::Check(const std::wstring& user_dir, const std::string& json, std::string& error) {
  const std::vector<std::wstring> dirs = SceneDirs(user_dir);
  const auto asset = [&dirs](const std::string& name, std::vector<uint8_t>& bytes) {
    return IsPlainName(name) && std::any_of(dirs.begin(), dirs.end(), [&](const std::wstring& dir) {
             return ReadWholeFile(dir + Widen(name), kMaxAssetBytes, bytes);
           });
  };
  if (json.size() > kMaxThemeBytes) {
    error = "theme is larger than 256 KB";
    return false;
  }
  suzu::render::SceneTheme theme;
  return suzu::render::LoadSceneTheme(json, asset, theme, error);
}

void SceneLibrary::SetDraft(const std::string& id, const std::string& json) {
  std::lock_guard<std::mutex> lock(mu_);
  if (id == draft_id_ && json == draft_) return;
  stale_ = stale_ || id_ == id || id_ == draft_id_;
  draft_id_ = id;
  draft_ = json;
}

void SceneLibrary::Read(const std::wstring& user_dir, const std::string& id) {
  files_.clear();
  stale_ = false;
  current_.failed = true;
  if (!IsPlainName(id)) return;
  // 先记时间再读：读的过程中文件又变了，下次检查会重读
  auto watch = [this](const std::wstring& path) {
    files_.emplace_back(path, ModifiedTime(path));
    return files_.back().second != 0;
  };
  const std::vector<std::wstring> dirs = SceneDirs(user_dir);
  std::string error = "not found";
  const bool draft = !draft_id_.empty() && id == draft_id_;
  for (const std::wstring& dir : dirs) {
    const std::wstring path = dir + Widen(id) + L".json";
    if (!draft && !watch(path)) continue;
    std::string json;
    auto theme = std::make_shared<suzu::render::SceneTheme>();
    const auto asset = [&](const std::string& name, std::vector<uint8_t>& bytes) {
      if (!IsPlainName(name)) return false;
      const std::wstring file = dir + Widen(name);
      if (watch(file)) return ReadWholeFile(file, kMaxAssetBytes, bytes);
      // 由内置场景改来的主题仍引用安装目录里的模型
      return dir != dirs.back() && watch(dirs.back() + Widen(name)) &&
             ReadWholeFile(dirs.back() + Widen(name), kMaxAssetBytes, bytes);
    };
    if (draft) json = draft_;
    if (!draft && !ReadWholeFile(path, kMaxThemeBytes, json)) {
      error = "cannot read file";
    } else if (suzu::render::LoadSceneTheme(json, asset, *theme, error)) {
      current_ = {std::move(theme), false};
      return;
    }
    break;  // 用户目录里的同名主题有误时如实报告，不悄悄换成内置的
  }
  std::fprintf(stderr, "[scene] %s: %s\n", id.c_str(), error.c_str());
}

std::unique_ptr<SceneCanvas> SceneLibrary::Borrow() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (!idle_.empty()) {
      auto canvas = std::move(idle_.back());
      idle_.pop_back();
      canvas->motion.Suspend();  // 上一次候选窗的选中位置与这次无关，部件的状态短时间内接着用
      return canvas;
    }
  }
  return std::make_unique<SceneCanvas>();
}

void SceneLibrary::Return(std::unique_ptr<SceneCanvas> canvas) {
  if (canvas == nullptr) return;
  std::lock_guard<std::mutex> lock(mu_);
  if (!id_.empty() && idle_.size() < kMaxIdle) idle_.push_back(std::move(canvas));
}

}  // namespace suzu::win::tip
