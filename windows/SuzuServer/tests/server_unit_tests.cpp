// SuzuServer 的小单测：更新提醒读版本号、缺字扫描写清单、替换被占用的 TIP DLL
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "glyph_scan.h"
#include "tip_install.h"
#include "update_check.h"

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    g_failures++;
  }
}

std::string ReadAll(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void TestReadNotifiedVersion() {
  using suzu::win::server::ReadNotifiedVersion;
  // 设置应用写出的格式（System.Text.Json，camelCase、缩进）
  const std::string json =
      "{\n  \"autoCheckEnabled\": true,\n  \"lastNotifiedVersion\": \"0.1.23\",\n"
      "  \"cachedLatest\": {\n    \"version\": \"0.1.23\"\n  }\n}";
  Check(ReadNotifiedVersion(json) == L"0.1.23", "reads lastNotifiedVersion");
  Check(ReadNotifiedVersion("{\"lastNotifiedVersion\":\"1.2.3\"}") == L"1.2.3", "compact json");
  Check(ReadNotifiedVersion("{}").empty(), "missing field");
  Check(ReadNotifiedVersion("{\"lastNotifiedVersion\":null}").empty(), "null value");
  Check(ReadNotifiedVersion("{\"lastNotifiedVersion\":\"1.2<script>\"}").empty(), "rejects non-version text");
}

void TestGlyphScan(const std::filesystem::path& dir) {
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);
  const auto file = dir / L"glyph_missing.txt";
  suzu::win::server::StartGlyphScanIfNeeded(dir.wstring());
  for (int i = 0; i < 600 && !std::filesystem::exists(file); i++) Sleep(100);
  const std::string body = ReadAll(file);
  Check(body.rfind("# ", 0) == 0, "glyph list has header");
  // 基本区汉字都画得出，未分配的 2A6E0-2A6FF 一定画不出
  Check(body.find("\n4E00") == std::string::npos, "basic CJK drawable");
  Check(body.find("2A6E0-2A6FF") != std::string::npos, "unassigned ext-B tail listed");

  // 标记一致时不重扫：把正文改掉，再调一次，文件不变
  const std::string marked = body.substr(0, body.find('\n') + 1) + "TEST\n";
  { std::ofstream(file, std::ios::binary | std::ios::trunc) << marked; }
  suzu::win::server::StartGlyphScanIfNeeded(dir.wstring());
  Sleep(1500);
  Check(ReadAll(file) == marked, "no rescan when tag matches");
}


// 宿主程序加载着 TIP 时替换它（微软《Dynamic-Link Library Updates》、小狼毫 copy_file 的做法）。
// 以映像方式映射 DLL：文件锁与宿主加载 TIP 相同（不能覆盖或删除，能改名），且不执行 DLL 代码。
void TestReplaceInUse(const std::filesystem::path& dir) {
  namespace fs = std::filesystem;
  using namespace suzu::win::server;
  fs::remove_all(dir);
  fs::create_directories(dir);
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  const fs::path a = dir / L"a.dll", b = dir / L"b.dll", live = dir / L"SuzuTIP.dll";
  fs::copy_file(fs::path(sys) / L"version.dll", a);
  fs::copy_file(fs::path(sys) / L"msimg32.dll", b);
  Check(!SameFileContent(a, b), "two distinct test DLLs");

  // 1. 没被占用：直接覆盖，不留 .old
  Check(ReplaceFileInUse(a, live) && SameFileContent(a, live), "copy when not in use");
  Check(!fs::exists(live.wstring() + L".old.0"), "no .old when not in use");

  // 2. 被占用：旧文件改名为 .old.0，新文件就位，已加载的映像不受影响
  HMODULE h1 = LoadLibraryExW(live.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
  Check(h1 != nullptr, "map live DLL as image");
  Check(!DeleteFileW(live.c_str()), "mapped DLL cannot be deleted (lock is real)");
  Check(ReplaceFileInUse(b, live), "replace while in use");
  Check(SameFileContent(b, live), "live path has new DLL");
  Check(SameFileContent(a, live.wstring() + L".old.0"), "old DLL moved to .old.0");

  // 3. 新 DLL 也被加载后再替换：.old.0 仍被占用，用下一个槽位
  HMODULE h2 = LoadLibraryExW(live.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
  Check(ReplaceFileInUse(a, live), "replace again while both in use");
  Check(SameFileContent(a, live), "live path updated again");
  Check(SameFileContent(b, live.wstring() + L".old.1"), "second old DLL moved to .old.1");

  // 4. 清理：还被占用的留着，释放后能删掉
  Check(CleanStaleOldFiles(live) == 2, "busy .old files kept");
  if (h1) FreeLibrary(h1);
  if (h2) FreeLibrary(h2);
  Check(CleanStaleOldFiles(live) == 0, "freed .old files removed");
  Check(!fs::exists(live.wstring() + L".old.0") && !fs::exists(live.wstring() + L".old.1"), ".old files gone");

  // 5. 卸载时删除被占用的 DLL：改名移走，原路径空出来
  HMODULE h3 = LoadLibraryExW(live.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
  Check(RemoveFileInUse(live), "remove while in use");
  Check(!fs::exists(live), "live path freed");
  if (h3) FreeLibrary(h3);
  Check(CleanStaleOldFiles(live) == 0 && RemoveFileInUse(live), "cleanup after remove");
}

// 从 0.1.25 的结构（<arch>\SuzuTIP.dll 由 MSI 安装、正被加载）升级：--install-tip 把它挪开，
// --rollback-tip 放回并删掉 tip\。不注册（--no-register），只看文件。
void TestLegacyMoveAndRollback(const std::filesystem::path& dir) {
  namespace fs = std::filesystem;
  using namespace suzu::win::server;
  fs::remove_all(dir);
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  for (const wchar_t* arch : {L"x64", L"x86"}) {
    fs::create_directories(dir / L"payload" / arch);
    fs::create_directories(dir / arch);
    fs::copy_file(fs::path(sys) / L"msimg32.dll", dir / L"payload" / arch / L"SuzuTIP.dll");
    fs::copy_file(fs::path(sys) / L"version.dll", dir / arch / L"SuzuTIP.dll");
  }
  const fs::path legacy = dir / L"x64" / L"SuzuTIP.dll";
  HMODULE h = LoadLibraryExW(legacy.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
  Check(h != nullptr, "map legacy DLL");

  Check(RunInstallTip(dir.wstring(), false) == 0, "install-tip with legacy in use");
  Check(SameFileContent(dir / L"payload" / L"x64" / L"SuzuTIP.dll", dir / L"tip" / L"x64" / L"SuzuTIP.dll"), "tip x64 installed");
  Check(!fs::exists(legacy) && fs::exists(legacy.wstring() + L".old.0"), "busy legacy moved aside");
  Check(!fs::exists(dir / L"x86" / L"SuzuTIP.dll") && !fs::exists(dir / L"x86" / L"SuzuTIP.dll.old.0"), "idle legacy deleted");

  Check(RunRollbackTip(dir.wstring(), false) == 0, "rollback-tip");
  Check(fs::exists(legacy) && !fs::exists(legacy.wstring() + L".old.0"), "busy legacy restored");
  Check(!fs::exists(dir / L"tip" / L"x64"), "tip x64 removed on rollback");
  if (h) FreeLibrary(h);
  fs::remove_all(dir);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  const std::filesystem::path scratch =
      argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / L"suzu-server-tests";
  TestReadNotifiedVersion();
  TestGlyphScan(scratch / L"glyph");
  TestReplaceInUse(scratch / L"tip_replace");
  TestLegacyMoveAndRollback(scratch / L"tip_legacy");
  if (g_failures == 0) std::printf("server unit tests passed\n");
  return g_failures == 0 ? 0 : 1;
}
