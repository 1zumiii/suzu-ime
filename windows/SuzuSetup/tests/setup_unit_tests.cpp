// SuzuSetup 的小单测：替换被占用的 TIP DLL、从 MSI 版迁移的文件处理
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "swap_dir.h"
#include "tip_install.h"

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    g_failures++;
  }
}

void Put(const std::filesystem::path& p, const char* text) {
  std::filesystem::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}
std::string Get(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

// 旧服务停下后把 next 换上：整目录改名；目录里有文件被打开时逐个换；换不了就原样退回
void TestSwap(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  using namespace suzu::win::setup;
  for (const int mode : {0, 1, 2}) {   // 0 没人占用，1 目录里有文件开着（允许改名），2 要换的文件锁死
    const fs::path dir = root / std::to_wstring(mode);
    fs::remove_all(dir);
    Put(dir / "a.exe", "old");
    Put(dir / "share" / "x.yaml", "old");
    Put(dir / "share" / "gone.yaml", "old");
    Put(dir / "tip" / "t.dll", "keep");
    Put(dir / "next" / "a.exe", "new");
    Put(dir / "next" / "share" / "x.yaml", "new");
    Put(dir / "next" / "share" / "sub" / "y.yaml", "new");
    HANDLE h = INVALID_HANDLE_VALUE;
    if (mode != 0) {
      h = CreateFileW((dir / "share" / "x.yaml").c_str(), GENERIC_READ,
                      FILE_SHARE_READ | (mode == 1 ? FILE_SHARE_DELETE : 0), nullptr, OPEN_EXISTING, 0, nullptr);
      Check(h != INVALID_HANDLE_VALUE, "open a file inside share");
    }
    const bool ok = SwapInNext(dir.wstring());
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    Check(ok == (mode != 2), "swap result");
    const char* want = mode == 2 ? "old" : "new";
    Check(Get(dir / "a.exe") == want && Get(dir / "share" / "x.yaml") == want, "all files from one version");
    Check(fs::exists(dir / "share" / "gone.yaml") == (mode == 2), "files dropped by the new version");
    Check(fs::exists(dir / "share" / "sub" / "y.yaml") == (mode != 2), "files added by the new version");
    Check(Get(dir / "tip" / "t.dll") == "keep", "tip untouched");
    CleanSwapLeftovers(dir.wstring());
    Check(!fs::exists(dir / "next") && !fs::exists(dir / "prev.0"), "leftovers removed");
  }
  fs::remove_all(root);
}

// 宿主程序加载着 TIP 时替换它（微软《Dynamic-Link Library Updates》、小狼毫 copy_file 的做法）。
// 以映像方式映射 DLL：文件锁与宿主加载 TIP 相同（不能覆盖或删除，能改名），且不执行 DLL 代码。
void TestReplaceInUse(const std::filesystem::path& dir) {
  namespace fs = std::filesystem;
  using namespace suzu::win::setup;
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


// 在 payload 里放一个内核和指向它的 current.txt。内容就是名字，只看文件搬得对不对。
void PutCore(const std::filesystem::path& dir, const std::string& hash, bool hot) {
  for (const auto& e : std::filesystem::directory_iterator(dir)) {
    if (e.path().filename().wstring().rfind(L"SuzuTipCore-", 0) == 0) std::filesystem::remove(e.path());
  }
  const std::string name = "SuzuTipCore-" + hash + ".dll";
  std::ofstream(dir / name, std::ios::binary) << hash;
  std::ofstream(dir / "current.txt", std::ios::binary) << "current=" << name << "\r\nhot_switch=" << (hot ? 1 : 0) << "\r\n";
}

// 外壳加内核的安装：新内核用新文件名，current.txt 记住上一版，外壳只在编号变大时替换。
void TestCoreInstall(const std::filesystem::path& dir) {
  namespace fs = std::filesystem;
  using namespace suzu::win::setup;
  fs::remove_all(dir);
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  const fs::path shell = fs::path(sys) / L"version.dll";  // 有版本号的 DLL，当外壳用
  Check(ShellNumber(shell) > 0, "system DLL has a version");
  const fs::path payload = dir / "payload", tip = dir / "tip" / "x64";
  for (const wchar_t* arch : {L"x64", L"x86"}) {
    fs::create_directories(payload / arch);
    fs::create_directories(dir / "tip" / arch);
    fs::copy_file(shell, payload / arch / L"SuzuTIP.dll");
  }
  auto put = [&](const char* hash, bool hot) { PutCore(payload / "x64", hash, hot); PutCore(payload / "x86", hash, hot); };
  auto core = [&](const char* hash) { return tip / (std::string("SuzuTipCore-") + hash + ".dll"); };

  // 1. 从 3.0 升级：现有的 SuzuTIP.dll 没有编号，换成外壳
  std::ofstream(tip / "SuzuTIP.dll", std::ios::binary) << "old single dll";
  Check(ShellNumber(tip / "SuzuTIP.dll") == 0, "old TIP has no number");
  put("111111111111", false);
  Check(InstallTip(dir.wstring(), false) == 0, "install over single DLL");
  Check(SameFileContent(shell, tip / "SuzuTIP.dll"), "shell replaces old TIP");
  Check(Get(tip / "current.txt") == "current=SuzuTipCore-111111111111.dll\r\nhot_switch=0\r\n", "first config");

  // 2. 同样的包再装一次：什么都不动
  const auto stamp = fs::last_write_time(tip / "current.txt");
  Check(InstallTip(dir.wstring(), false) == 0 && fs::last_write_time(tip / "current.txt") == stamp, "reinstall keeps config");

  // 3. 只改内核：外壳重新编译过、编号没变，不替换；旧内核正被占用也不受影响
  for (const wchar_t* arch : {L"x64", L"x86"}) std::ofstream(payload / arch / L"SuzuTIP.dll", std::ios::binary | std::ios::app) << "rebuilt";
  put("222222222222", true);
  HANDLE busy = CreateFileW(core("111111111111").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  Check(InstallTip(dir.wstring(), false) == 0, "install new core");
  Check(SameFileContent(shell, tip / "SuzuTIP.dll"), "same number keeps the shell");
  Check(Get(tip / "current.txt") == "current=SuzuTipCore-222222222222.dll\r\nprevious=SuzuTipCore-111111111111.dll\r\nhot_switch=1\r\n",
        "config points to new core and keeps previous");

  // 4. 再更新：最旧的内核被占用就留着，放开后下次删掉
  put("333333333333", true);
  Check(InstallTip(dir.wstring(), false) == 0 && fs::exists(core("111111111111")), "busy old core kept");
  CloseHandle(busy);
  Check(InstallTip(dir.wstring(), false) == 0 && !fs::exists(core("111111111111")), "freed old core removed");
  Check(fs::exists(core("222222222222")) && fs::exists(core("333333333333")), "current and previous kept");

  // 5. 上次没写完的同名内核会被换掉
  std::ofstream(core("333333333333"), std::ios::binary | std::ios::trunc) << "part";
  Check(InstallTip(dir.wstring(), false) == 0 && Get(core("333333333333")) == "333333333333", "truncated core repaired");

  // 6. 包里缺内核：报错，current.txt 不动
  const std::string before = Get(tip / "current.txt");
  put("444444444444", true);
  fs::remove(payload / "x64" / "SuzuTipCore-444444444444.dll");
  Check(InstallTip(dir.wstring(), false) != 0 && Get(tip / "current.txt") == before, "missing core leaves config alone");

  Check(UninstallTip(dir.wstring(), false) == 0 && !fs::exists(dir / "tip"), "uninstall removes cores and config");
  fs::remove_all(dir);
}

// 从 0.1.28 及以前的 MSI 迁移：正被加载的 <arch>\SuzuTIP.dll 挪开（旧 MSI 卸载时就查不到占用），
// 没被加载的直接删掉；InstallTip 把 payload 放到 tip\，宿主退出后清掉 .old。不注册，只看文件。
void TestLegacyMigration(const std::filesystem::path& dir) {
  namespace fs = std::filesystem;
  using namespace suzu::win::setup;
  fs::remove_all(dir);
  wchar_t sys[MAX_PATH];
  GetSystemDirectoryW(sys, MAX_PATH);
  for (const wchar_t* arch : {L"x64", L"x86"}) {
    fs::create_directories(dir / L"payload" / arch);
    fs::create_directories(dir / arch);
    fs::copy_file(fs::path(sys) / L"msimg32.dll", dir / L"payload" / arch / L"SuzuTIP.dll");
    fs::copy_file(fs::path(sys) / L"version.dll", dir / arch / L"SuzuTIP.dll");
    PutCore(dir / L"payload" / arch, "aaaaaaaaaaaa", false);
  }
  const fs::path legacy = dir / L"x64" / L"SuzuTIP.dll";
  HMODULE h = LoadLibraryExW(legacy.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
  Check(h != nullptr, "map legacy DLL");

  Check(MoveLegacyTipsAside(dir.wstring() + L"\\."), "move legacy with trailing \\.");
  Check(!fs::exists(legacy) && fs::exists(legacy.wstring() + L".old.0"), "busy legacy moved aside");
  Check(!fs::exists(dir / L"x86" / L"SuzuTIP.dll") && !fs::exists(dir / L"x86" / L"SuzuTIP.dll.old.0"), "idle legacy deleted");

  Check(InstallTip(dir.wstring(), false) == 0, "install tip");
  Check(SameFileContent(dir / L"payload" / L"x64" / L"SuzuTIP.dll", dir / L"tip" / L"x64" / L"SuzuTIP.dll"), "tip x64 installed");
  Check(!fs::exists(dir / L"x86"), "empty legacy x86 dir removed");
  Check(fs::exists(legacy.wstring() + L".old.0"), "busy .old kept while loaded");
  if (h) FreeLibrary(h);
  Check(InstallTip(dir.wstring(), false) == 0, "install again");
  Check(!fs::exists(dir / L"x64"), "legacy dir cleaned after host exits");

  Check(UninstallTip(dir.wstring(), false) == 0, "uninstall tip");
  Check(!fs::exists(dir / L"tip"), "tip dir removed");
  fs::remove_all(dir);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  const std::filesystem::path scratch =
      argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / L"suzu-setup-tests";
  TestReplaceInUse(scratch / L"tip_replace");
  TestLegacyMigration(scratch / L"tip_legacy");
  TestCoreInstall(scratch / L"tip_core");
  TestSwap(scratch / L"swap");
  if (g_failures == 0) std::printf("setup unit tests passed\n");
  return g_failures == 0 ? 0 : 1;
}