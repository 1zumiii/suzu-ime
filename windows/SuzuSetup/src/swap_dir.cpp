#include "swap_dir.h"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <utility>
#include <vector>

namespace suzu::win::setup {

namespace {

namespace fs = std::filesystem;
using Moves = std::vector<std::pair<fs::path, fs::path>>;

// 杀毒软件可能正在扫描刚写好的文件，失败时稍等再试
bool Move(const fs::path& from, const fs::path& to, Moves& done, int tries) {
  for (int i = 0; i < tries; ++i) {
    if (i > 0) Sleep(50);
    if (MoveFileExW(from.c_str(), to.c_str(), 0)) {
      done.emplace_back(from, to);
      return true;
    }
  }
  return false;
}

bool SwapEntry(const fs::path& src, const fs::path& dst, const fs::path& old, Moves& done) {
  std::error_code ec;
  if (!fs::exists(dst, ec)) return Move(src, dst, done, 10);
  const bool dirs = fs::is_directory(src, ec) && fs::is_directory(dst, ec);
  if (Move(dst, old, done, dirs ? 4 : 10)) return Move(src, dst, done, 10);
  if (!dirs) {
    std::fwprintf(stderr, L"[suzu_setup] cannot move %ls error=%lu\n", dst.c_str(), GetLastError());
    return false;
  }
  fs::create_directories(old, ec);
  std::vector<fs::path> gone, fresh;
  for (const auto& e : fs::directory_iterator(dst, ec)) {
    if (!fs::exists(src / e.path().filename())) gone.push_back(e.path().filename());
  }
  for (const auto& e : fs::directory_iterator(src, ec)) fresh.push_back(e.path().filename());
  for (const auto& n : fresh) {
    if (!SwapEntry(src / n, dst / n, old / n, done)) return false;
  }
  for (const auto& n : gone) Move(dst / n, old / n, done, 1);  // 新版没有的文件，移不走也不影响使用
  return true;
}

}  // namespace

bool SwapInNext(const std::wstring& install_dir) {
  const fs::path dir = install_dir, next = dir / L"next";
  std::error_code ec;
  if (!fs::is_directory(next, ec)) return false;
  fs::path prev;
  for (int i = 0; i < 100; ++i) {
    prev = dir / (L"prev." + std::to_wstring(i));
    if (!fs::exists(prev, ec)) break;
  }
  if (!fs::create_directory(prev, ec)) return false;
  std::vector<fs::path> names;
  for (const auto& e : fs::directory_iterator(next, ec)) names.push_back(e.path().filename());
  Moves done;
  for (const auto& n : names) {
    if (SwapEntry(next / n, dir / n, prev / n, done)) continue;
    for (auto it = done.rbegin(); it != done.rend(); ++it) MoveFileExW(it->second.c_str(), it->first.c_str(), 0);
    return false;
  }
  return !names.empty();
}

void CleanSwapLeftovers(const std::wstring& install_dir) {
  const fs::path dir = install_dir;
  std::error_code ec;
  fs::remove_all(dir / L"next", ec);
  for (int i = 0; i < 100; ++i) fs::remove_all(dir / (L"prev." + std::to_wstring(i)), ec);
}

}  // namespace suzu::win::setup
