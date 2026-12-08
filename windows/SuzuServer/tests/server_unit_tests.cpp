// SuzuServer 的小单测：更新提醒读版本号、缺字扫描写清单、安装期间暂停自启
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "glyph_scan.h"
#include "server_lifecycle.h"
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


// 安装期间暂停自启：有效期内为真，过期或期限不合理时为假并删掉标记
void TestInstallHold(const std::filesystem::path& dir) {
  namespace fs = std::filesystem;
  using namespace suzu::win::server;
  fs::remove_all(dir);
  fs::create_directories(dir);
  SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str());
  const fs::path hold = dir / L"Suzu" / L"install.hold";
  Check(!InstallHoldActive(), "no hold by default");
  SetInstallHold();
  Check(InstallHoldActive(), "hold active after set");
  ClearInstallHold();
  Check(!InstallHoldActive() && !fs::exists(hold), "hold cleared");
  { std::ofstream(hold) << "1"; }   // 很久以前就过期
  Check(!InstallHoldActive() && !fs::exists(hold), "expired hold ignored and removed");
  { std::ofstream(hold) << "99999999999999999"; }   // 期限远超 3 分钟
  Check(!InstallHoldActive(), "unreasonable hold ignored");
  fs::remove_all(dir);
}}  // namespace

int wmain(int argc, wchar_t** argv) {
  const std::filesystem::path scratch =
      argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / L"suzu-server-tests";
  TestReadNotifiedVersion();
  TestGlyphScan(scratch / L"glyph");
  TestInstallHold(scratch / L"hold");
  if (g_failures == 0) std::printf("server unit tests passed\n");
  return g_failures == 0 ? 0 : 1;
}
