// SuzuServer 的小单测：更新提醒读版本号、缺字扫描写清单、安装期间暂停自启、外观配置校验
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "appearance_store.h"
#include "device_sync_util.h"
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

void TestAppearanceStore(const std::filesystem::path& dir) {
  using suzu::win::server::ReadAppearanceJson;
  using suzu::win::server::WriteAppearanceJson;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);
  const std::string user = dir.u8string();
  std::string res;

  const std::string def = ReadAppearanceJson(user);
  Check(def.find("\"corner_radius\":6") != std::string::npos, "default has corner radius");
  Check(def.find("\"color_panel_bg\":\"#FCFCFD\"") != std::string::npos, "default has colors");

  // 旧版设置程序只发五个键：其余补默认值
  Check(WriteAppearanceJson(user, "{\"layout\":\"vertical\",\"font_size\":18,\"page_size\":7,"
                                  "\"theme\":\"dark\",\"show_comment\":false}", res) == 0,
        "old payload accepted");
  std::string saved = ReadAppearanceJson(user);
  Check(saved.find("\"layout\":\"vertical\"") != std::string::npos, "layout saved");
  Check(saved.find("\"item_height\":24") != std::string::npos, "missing keys get defaults");
  Check(ReadAll(dir / "suzu_appearance.yaml").find("menu/page_size: 7") != std::string::npos,
        "page size yaml");

  Check(WriteAppearanceJson(user, "{\"theme\":\"custom\",\"color_text\":\"#a1b2c3\","
                                  "\"font_family\":\"\u9739\u96f3\u5b8b\",\"corner_radius\":0,"
                                  "\"bold_highlight\":true}", res) == 0,
        "custom payload accepted");
  saved = ReadAppearanceJson(user);
  Check(saved.find("\"theme\":\"custom\"") != std::string::npos, "custom theme");
  Check(saved.find("\"color_text\":\"#A1B2C3\"") != std::string::npos, "color upper-cased");
  Check(saved.find("\"corner_radius\":0") != std::string::npos, "zero radius kept");
  Check(saved.find("\"bold_highlight\":true") != std::string::npos, "bold saved");

  const char* bad[] = {
      "{\"theme\":\"neon\"}",
      "{\"color_text\":\"red\"}",
      "{\"color_text\":\"#12345G\"}",
      "{\"corner_radius\":17}",
      "{\"item_height\":10}",
      "{\"show_pagination\":1}",
      "{\"font_family\":\"a\\nb\"}",
  };
  for (const char* payload : bad) {
    Check(WriteAppearanceJson(user, payload, res) != 0, payload);
  }
  // 校验失败不改文件
  Check(ReadAppearanceJson(user) == saved, "rejected payload leaves file");
}

void TestDeviceSyncUtil() {
  using namespace suzu::win::server::sync_util;
  const std::string header = "# id\tname\tplatform\tpub\tuserdb\trole\n";
  Check(!HasPairedPeers(""), "empty peers.tsv");
  Check(!HasPairedPeers(header), "header only");
  // 解除配对的设备：公钥列为空
  Check(!HasPairedPeers(header + "sz01\tMac\tmacos\t\t1\thost\t0\t0\t0\t\t\t\t1\t1\n"), "unpaired row");
  Check(HasPairedPeers(header + "sz01\tMac\tmacos\t\t1\thost\r\nsz02\tPhone\tandroid\tabcd\t1\tclient\r\n"), "paired row");
  Check(InstanceLabel("ORION-PC") == "ORION-PC", "plain name");
  Check(InstanceLabel("a.b\tc") == "a-bc", "dots and control chars");
  Check(InstanceLabel("") == "Windows", "empty name");
  const std::string longname(70, 'x');
  Check(InstanceLabel(longname).size() == 63, "63 bytes");
  std::string zh;
  for (int i = 0; i < 30; i++) zh += "\xE4\xB8\xAD";   // 30 个“中”，90 字节
  Check(InstanceLabel(zh).size() == 63, "cut at char boundary");
  Check(InstanceNameOf("Orion's MacBook._suzu-sync._tcp.local") == "Orion's MacBook", "instance name");
  Check(InstanceNameOf("Pixel._SUZU-SYNC._TCP.LOCAL.") == "Pixel", "case and trailing dot");
  Check(InstanceNameOf("x._http._tcp.local").empty(), "other service");
}

int wmain(int argc, wchar_t** argv) {
  const std::filesystem::path scratch =
      argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / L"suzu-server-tests";
  TestReadNotifiedVersion();
  TestGlyphScan(scratch / L"glyph");
  TestInstallHold(scratch / L"hold");
  TestAppearanceStore(scratch / L"appearance");
  TestDeviceSyncUtil();
  if (g_failures == 0) std::printf("server unit tests passed\n");
  return g_failures == 0 ? 0 : 1;
}
