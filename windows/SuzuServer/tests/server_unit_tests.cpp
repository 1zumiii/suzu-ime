// SuzuServer 的小单测：更新提醒读版本号、缺字扫描写清单、安装期间暂停自启、外观配置校验、候选框图片
#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <utility>

#include <suzu/win/skin/skin_codec.h>

#include "appearance_store.h"
#include "chord_rule.h"
#include "default_theme.h"
#include "english_state.h"
#include "device_sync_util.h"
#include "core_queue.h"
#include "glyph_scan.h"
#include "input_menu_service.h"
#include "offline_auto.h"
#include "offline_host.h"
#include "server_lifecycle.h"
#include "skin_store.h"
#include "suzu_core.h"
#include "update_check.h"
#include "util/json_lite.h"

namespace {

int g_failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    g_failures++;
  }
}

void TestInputMenuService() {
  using namespace suzu::win::protocol;
  using namespace suzu::win::server;

  uint64_t now = 1000;
  std::atomic<bool> desktop_ready{false};
  int set_session_calls = 0;
  int set_all_calls = 0;
  int ai_enable_calls = 0;
  bool last_ai_enable = false;
  int sync_calls = 0;
  int launch_settings_calls = 0;
  int launch_user_dir_calls = 0;
  RestoreAiResult restore_result = RestoreAiResult::kRestored;
  int restore_calls = 0;
  std::string last_option;
  bool last_value = false;
  uint64_t last_session = 0;

  InputMenuBackend backend{};
  backend.query_session_state = [](uint64_t sid, MenuSessionState& out) {
    out.has_session = (sid == 7);
    out.ascii_mode = true;
    out.traditionalization = false;
    out.ascii_punct = true;
    out.ai = {true, SUZU_AI_TRIPPED, SUZU_TRIP_STALLED};
    return true;
  };
  backend.query_active_state = [](MenuSessionState& out) {
    out.has_session = true;
    out.ascii_mode = false;
    out.ai = {true, SUZU_AI_READY, 0};
    return true;
  };
  backend.set_session_option = [&](uint64_t sid, const char* opt, bool val) {
    ++set_session_calls;
    last_session = sid;
    last_option = opt;
    last_value = val;
    return MenuOptionResult{ErrorCode::kOk,
                            std::strcmp(opt, "ascii_mode") == 0 ? val : false,
                            true};
  };
  backend.set_all_sessions_option = [&](const char* opt, bool val) {
    ++set_all_calls;
    last_option = opt;
    last_value = val;
    return true;
  };
  backend.enqueue_set_ai_enabled = [&](bool enable) {
    ++ai_enable_calls;
    last_ai_enable = enable;
    return true;
  };
  backend.restore_ai_if_tripped = [&]() {
    ++restore_calls;
    return restore_result;
  };
  backend.enqueue_sync_user_data = [&]() {
    ++sync_calls;
    return true;
  };
  backend.launch_settings = [&]() {
    ++launch_settings_calls;
    return true;
  };
  backend.launch_user_dir = [&]() {
    ++launch_user_dir_calls;
    return true;
  };
  backend.clock_ms = [&]() { return now; };

  // Readonly + no external launch + desktop pipe not ready.
  {
    InputMenuService svc(backend, InputMenuConfig{false, false, &desktop_ready});
    InputMenuStateResponse state{};
    Check(svc.QueryInputMenuState(7, state) == ErrorCode::kOk, "query state ok");
    Check(state.has_session && state.ascii_mode && state.ascii_punct, "state flags copied");
    Check(state.ai_state == InputMenuAiState::kTrippedStalled, "stalled AI mapped");
    Check(state.allowed_actions == kMenuAllowInputOptions,
          "only input options allowed when desktop pipe down");

    ExecuteInputMenuCommandResponse resp{};
    Check(svc.ExecuteInputCommand(7, InputMenuCommand::kSetAiEnabledOff, resp) ==
              ErrorCode::kUnauthorized,
          "desktop command rejected on input path");
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kSetAsciiModeOn, resp) ==
              ErrorCode::kUnauthorized,
          "input command rejected on desktop path");
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kSyncUserData, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kRejected && sync_calls == 0,
          "readonly instance rejects sync");
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kOpenSettings, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kRejected && launch_settings_calls == 0,
          "external launch disabled rejects settings");
  }

  // Writer + external launch + desktop pipe ready.
  desktop_ready.store(true);
  {
    InputMenuService svc(backend, InputMenuConfig{true, true, &desktop_ready});
    InputMenuStateResponse state{};
    Check(svc.QueryInputMenuState(7, state) == ErrorCode::kOk, "query desktop ready ok");
    Check(state.allowed_actions == kMenuAllowAllMask, "all actions allowed on writer desktop");

    ExecuteInputMenuCommandResponse resp{};
    Check(svc.ExecuteInputCommand(7, InputMenuCommand::kSetAsciiModeOn, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kApplied && resp.has_ascii_mode &&
              resp.ascii_mode && resp.composing && last_session == 7 &&
              last_option == "ascii_mode" && last_value && set_session_calls == 1,
          "input command targets single session and returns state");

    // AI toggle is queued asynchronously and rate-limited.
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kSetAiEnabledOff, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kQueued && ai_enable_calls == 1 && !last_ai_enable,
          "AI toggle queued");
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kSetAiEnabledOn, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kRejected && ai_enable_calls == 1,
          "AI toggle cooldown blocks burst");
    now += InputMenuService::kAiCooldownMs;
    restore_result = RestoreAiResult::kRejected;
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kRestoreAi, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kRejected && restore_calls == 1,
          "stalled/non-tripped restore rejected");
    now += InputMenuService::kAiCooldownMs;
    restore_result = RestoreAiResult::kRestored;
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kRestoreAi, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kApplied && restore_calls == 2,
          "tripped restore applied");

    // Sync & launch cooldowns.
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kSyncUserData, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kQueued && sync_calls == 1,
          "sync queued");
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kSyncUserData, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kRejected && sync_calls == 1,
          "sync cooldown active");
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kOpenSettings, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kQueued && launch_settings_calls == 1,
          "open settings queued");
    Check(svc.ExecuteDesktopCommand(InputMenuCommand::kOpenUserDir, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kQueued && launch_user_dir_calls == 1,
          "open user dir queued");

    // Tray command uses SetOptionAllSessions for input options.
    svc.ExecuteTrayCommand(InputMenuCommand::kSetTraditionalOn);
    Check(set_all_calls == 1 && last_option == "traditionalization" && last_value,
          "tray input option updates all sessions");
    const auto tray_view = svc.QueryTrayMenuState();
    Check(tray_view.has_session && tray_view.input_options_enabled &&
              tray_view.ai_state == InputMenuAiState::kReady &&
              tray_view.allow_ai_control && tray_view.allow_open_settings &&
              tray_view.allow_sync && tray_view.allow_open_user_dir,
          "tray view state populated");

    // Launch submission failure must report kRejected (never kQueued).
    now += InputMenuService::kLaunchCooldownMs;
    InputMenuBackend fail_backend = backend;
    fail_backend.launch_settings = []() { return false; };
    InputMenuService fail_svc(fail_backend, InputMenuConfig{true, true, &desktop_ready});
    Check(fail_svc.ExecuteDesktopCommand(InputMenuCommand::kOpenSettings, resp) == ErrorCode::kOk &&
              resp.status == InputMenuExecStatus::kRejected,
          "launch submission failure reports kRejected");
  }

  // CoreQueue stall/timeout via production RunBoundedOnQueue:
  // Case A: task times out before starting -> skipped via abandoned flag.
  // Case B: task already started when timeout fires -> returns false promptly,
  // finishes cleanly in background after unblock, and queue stays healthy.
  {
    CoreQueue q(8);
    q.Start();
    {
      auto entered = std::make_shared<std::promise<void>>();
      auto entered_fut = entered->get_future();
      auto release = std::make_shared<std::promise<void>>();
      auto release_fut = release->get_future().share();
      Check(q.Enqueue([entered, release_fut]() {
        entered->set_value();
        release_fut.wait_for(std::chrono::seconds(2));
      }, "blocker"), "blocker enqueued");
      Check(entered_fut.wait_for(std::chrono::seconds(1)) == std::future_status::ready,
            "blocker started");

      auto skipped_ran = std::make_shared<std::atomic<bool>>(false);
      bool result = false;
      const bool ok = RunBoundedOnQueue(
          q, "menu.query_session", std::chrono::milliseconds(60),
          [skipped_ran]() {
            skipped_ran->store(true, std::memory_order_release);
            return true;
          },
          result);
      Check(!ok, "blocked RunBoundedOnQueue times out promptly before start");

      release->set_value();
      bool followup = false;
      const bool followup_ok = RunBoundedOnQueue(
          q, "followup_a", std::chrono::seconds(1), []() { return true; }, followup);
      Check(followup_ok && followup, "queue recovers after Case A unblock");
      Check(!skipped_ran->load(std::memory_order_acquire),
            "timed-out unstarted RunBoundedOnQueue task was skipped");
    }

    {
      auto started = std::make_shared<std::promise<void>>();
      auto started_fut = started->get_future();
      auto release = std::make_shared<std::promise<void>>();
      auto release_fut = release->get_future().share();
      auto finished = std::make_shared<std::promise<void>>();
      auto finished_fut = finished->get_future();
      auto started_once = std::make_shared<std::atomic<bool>>(false);
      auto finished_once = std::make_shared<std::atomic<bool>>(false);

      bool result = false;
      const bool ok = RunBoundedOnQueue(
          q, "menu.set_option", std::chrono::milliseconds(60),
          [started, release_fut, finished, started_once, finished_once]() {
            if (!started_once->exchange(true)) started->set_value();
            release_fut.wait_for(std::chrono::seconds(2));
            if (!finished_once->exchange(true)) finished->set_value();
            return true;
          },
          result);
      Check(started_fut.wait_for(std::chrono::seconds(1)) == std::future_status::ready,
            "in-flight task started");
      Check(!ok, "in-flight RunBoundedOnQueue times out promptly after start");

      release->set_value();
      Check(finished_fut.wait_for(std::chrono::seconds(1)) == std::future_status::ready,
            "in-flight task finishes cleanly after unblock");
      bool followup = false;
      const bool followup_ok = RunBoundedOnQueue(
          q, "followup_b", std::chrono::seconds(1), []() { return true; }, followup);
      Check(followup_ok && followup, "queue recovers after Case B unblock");
    }
    q.Stop();
  }
}

std::string ReadAll(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// 与 Mac 的 KeyChecks.focusHint、MenuBarIconChecks 相同
void TestEnglishState() {
  using namespace suzu::win::server;
  FocusHint hint;
  Check(!hint.Claim("b", false, 10), "chinese stays quiet");
  Check(hint.Claim("b", true, 11), "told once");
  hint.Switched("a", true, 20);
  Check(!hint.Claim("a", true, 21) && hint.Claim("b", true, 22) && hint.Claim("c", true, 23), "each other app once after a switch");
  Check(!hint.Claim("a", true, 30) && !hint.Claim("b", true, 31), "going back and forth does not repeat");
  Check(!hint.Claim("b", true, 21 + FocusHint::kAgainMs) && hint.Claim("b", true, 22 + FocusHint::kAgainMs), "told again after ten minutes");
  hint.Switched("b", false, 700000);
  hint.Switched("a", true, 700001);
  Check(hint.Claim("b", true, 700002), "switching anew starts over");

  constexpr uint64_t kTen = EnglishIdle::kTimeoutMs;
  EnglishIdle idle;
  idle.Update(true, 1000);
  Check(idle.DueAt() == 0 && !idle.Expired(1000 + kTen * 2), "off by default");
  idle.SetEnabled(true, 5000);
  Check(!idle.Expired(4999 + kTen) && idle.Expired(5000 + kTen), "counts from turning it on");
  idle.KeyAt(8000);
  idle.KeyAt(7000);  // 晚到的旧活动不能把时间往回拨
  Check(!idle.Expired(7999 + kTen) && idle.Expired(8000 + kTen), "a key starts over");
  idle.Update(true, 9000);
  Check(idle.DueAt() == 8000 + kTen, "changing focus is not a key");
  idle.Update(false, 9000);
  Check(!idle.Expired(9000 + kTen * 2), "chinese never expires");
  idle.Update(true, 10000);
  Check(idle.DueAt() == 10000 + kTen, "counts from entering english");
  idle.SetEnabled(false, 10001);
  Check(!idle.Expired(10000 + kTen), "turned off");

  const EnglishPrefs both = ParseEnglishPrefs("{\"englishFocusHint\": true, \"englishIdleRevert\": true}");
  Check(both.focus_hint && both.idle_revert, "prefs read");
  for (const char* bad : {"", "{", "{}", "[]", "{\"englishFocusHint\": 1}"}) {
    const EnglishPrefs off = ParseEnglishPrefs(bad);
    Check(!off.focus_hint && !off.idle_revert, "bad prefs are off");
  }
  Check(ParseWindowScale("{\"englishFocusHint\":true,\"windowScale\":0.85}") == 0.85f, "window scale read");
  Check(ParseWindowScale("{\"windowScale\":9}") == 1.5f && ParseWindowScale("{\"windowScale\":0}") == 0.7f, "window scale kept in range");
  for (const char* bad : {"", "{", "{}", "{\"windowScale\":true}"}) Check(ParseWindowScale(bad) == 1.0f, "bad window scale is 100%");
}

void TestRefusedChordRule() {
  using namespace suzu::win::server;
  using RC = RefusedChord;
  constexpr int32_t kShift = 1, kLock = 2, kCtrl = 4, kAlt = 8, kRelease = 1 << 30;
  for (const int32_t k : {int32_t{'a'}, int32_t{'v'}, int32_t{'x'}, int32_t{'y'}, 0xFF50, 0xFF57}) {
    Check(RefusedChordRule(k, kCtrl) == RC::kCancelThenPass, "ctrl chord cancels then passes");
    Check(RefusedChordRule(k, 0) == RC::kKeep, "plain key kept");
    Check(RefusedChordRule(k, kCtrl | kAlt) == RC::kKeep, "AltGr kept");
    Check(RefusedChordRule(k, kCtrl | kRelease) == RC::kKeep, "release kept");
  }
  Check(RefusedChordRule('z', kCtrl) == RC::kCancelOnly, "undo only cancels");
  Check(RefusedChordRule('Z', kCtrl | kShift) == RC::kCancelThenPass, "redo cancels then passes");
  // 开着大写锁定：不带 Shift 送来大写，带 Shift 送来小写
  Check(RefusedChordRule('A', kCtrl | kLock) == RC::kCancelThenPass, "caps ctrl+a");
  Check(RefusedChordRule('Z', kCtrl | kLock) == RC::kCancelOnly, "caps ctrl+z is undo");
  Check(RefusedChordRule('z', kCtrl | kLock | kShift) == RC::kCancelThenPass, "caps ctrl+shift+z is redo");
  for (const int32_t k : {int32_t{'c'}, int32_t{'s'}, int32_t{'f'}, 0xFF51}) {
    Check(RefusedChordRule(k, kCtrl) == RC::kKeep, "other chords kept");
  }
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
void TestDefaultThemeMark(const std::filesystem::path& dir) {
  using suzu::win::server::MarkNewUserForDefaultTheme;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  const auto fresh = dir / L"fresh", old = dir / L"old", styled = dir / L"styled";
  for (const auto& d : {fresh, old, styled}) std::filesystem::create_directories(d, ec);
  std::ofstream(old / L"installation.yaml").close();
  std::ofstream(styled / L"suzu_appearance.json").close();
  for (const auto& d : {fresh, old, styled}) MarkNewUserForDefaultTheme(d.wstring());
  Check(std::filesystem::exists(fresh / L".default-theme-pending"), "new user is marked for the default theme");
  Check(!std::filesystem::exists(old / L".default-theme-pending"), "user with installation.yaml is not marked");
  Check(!std::filesystem::exists(styled / L".default-theme-pending"), "user with an appearance is not marked");
}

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

int g_page_size_writes = 0;
std::string g_page_size_change;
SuzuStatus FakeSettingsWrite(const char* user_dir, const char* changes, char**) {
  ++g_page_size_writes;
  g_page_size_change = changes;
  std::ofstream(std::filesystem::u8path(user_dir) / "suzu_settings.yaml", std::ios::binary) << "patch:\n  \"menu/page_size\": 7\n";
  return SUZU_OK;
}

// 每页候选数归输入核心：变了才写它的设置（核心才需要重新加载），旧版单独放它的文件删掉
void TestPageSize(const std::filesystem::path& dir) {
  using suzu::win::server::ApplyPageSize;
  const std::string user = dir.u8string();
  { std::ofstream(dir / "suzu_appearance.yaml") << "patch:\n  menu/page_size: 7\n"; }
  Check(ApplyPageSize(user, FakeSettingsWrite, nullptr), "page size change is applied");
  Check(g_page_size_change == "{\"menu/page_size\":7}", "page size goes to the core settings");
  Check(!std::filesystem::exists(dir / "suzu_appearance.yaml"), "old page size file is removed");
  Check(!ApplyPageSize(user, FakeSettingsWrite, nullptr) && g_page_size_writes == 1, "same page size is not written again");
}

// 旧版外观第一次被改写前留一份原样的
void TestAppearanceBackup(const std::filesystem::path& dir) {
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);
  const std::string user = dir.u8string(), old = "{\"font_size\":20,\"border_width\":2}";
  { std::ofstream(dir / "suzu_appearance.json", std::ios::binary) << old; }
  std::string res;
  Check(suzu::win::server::WriteAppearanceJson(user, "{\"font_size\":18}", res) == 0, "old appearance rewritten");
  Check(ReadAll(dir / "suzu_appearance.v1.json") == old, "old appearance backed up");
  Check(suzu::win::server::WriteAppearanceJson(user, "{\"font_size\":14}", res) == 0, "new appearance rewritten");
  Check(ReadAll(dir / "suzu_appearance.v1.json") == old, "backup is written once");
}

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
  TestPageSize(dir);

  Check(WriteAppearanceJson(user, "{\"theme\":\"custom\",\"color_text\":\"#a1b2c3\","
                                  "\"font_family\":\"\u9739\u96f3\u5b8b\",\"corner_radius\":0,"
                                  "\"bold_highlight\":true}", res) == 0,
        "custom payload accepted");
  saved = ReadAppearanceJson(user);
  Check(saved.find("\"theme\":\"custom\"") != std::string::npos, "custom theme");
  Check(saved.find("\"color_text\":\"#A1B2C3\"") != std::string::npos, "color upper-cased");
  Check(saved.find("\"corner_radius\":0") != std::string::npos, "zero radius kept");
  Check(saved.find("\"bold_highlight\":true") != std::string::npos, "bold saved");
  Check(saved.find("\"font_weight\":400") != std::string::npos, "font weight default");
  Check(saved.find("\"highlight_font_weight\":0") != std::string::npos, "highlight weight follows");

  Check(WriteAppearanceJson(user, "{\"font_weight\":350,\"highlight_font_weight\":780,"
                                  "\"label_font_weight\":250}", res) == 0,
        "weights accepted");
  saved = ReadAppearanceJson(user);
  Check(saved.find("\"font_weight\":350") != std::string::npos, "font weight saved");
  Check(saved.find("\"highlight_font_weight\":780") != std::string::npos, "highlight weight saved");
  Check(saved.find("\"label_font_weight\":250") != std::string::npos, "label weight saved");
  Check(WriteAppearanceJson(user, "{\"font_weight\":2000}", res) != 0, "weight out of range rejected");
  Check(saved.find("\"pager_font_size\":0") != std::string::npos &&
            saved.find("\"pager_spacing\":-1") != std::string::npos &&
            saved.find("\"color_pager\":\"\"") != std::string::npos,
        "pager follows label by default");
  Check(WriteAppearanceJson(user, "{\"pager_font_size\":20.5,\"pager_font_weight\":700,"
                                  "\"pager_spacing\":0,\"color_pager\":\"#a1b2c3\"}", res) == 0,
        "pager accepted");
  saved = ReadAppearanceJson(user);
  Check(saved.find("\"pager_font_size\":20.5") != std::string::npos &&
            saved.find("\"pager_font_weight\":700") != std::string::npos &&
            saved.find("\"pager_spacing\":0") != std::string::npos &&
            saved.find("\"color_pager\":\"#A1B2C3\"") != std::string::npos,
        "pager saved");

  const char* bad[] = {
      "{\"theme\":\"neon\"}",
      "{\"color_text\":\"red\"}",
      "{\"color_text\":\"#12345G\"}",
      "{\"corner_radius\":41}",
      "{\"item_height\":10}",
      "{\"show_pagination\":1}",
      "{\"font_family\":\"a\\nb\"}",
      "{\"scene_theme\":\"..\\/x\"}",
      "{\"scene_theme\":1}",
      "{\"experimental_shader\":\"../x\"}",
  };
  for (const char* payload : bad) {
    Check(WriteAppearanceJson(user, payload, res) != 0, payload);
  }
  // 校验失败不改文件
  Check(ReadAppearanceJson(user) == saved, "rejected payload leaves file");

  // 设置程序每次都发全部键，没启用的可选项是空串
  Check(WriteAppearanceJson(user, "{\"panel_gradient_end\":\"\",\"scene_theme\":\"\"}",
                            res) == 0, "empty optional values accepted");
  Check(WriteAppearanceJson(user, "{\"scene_theme\":\"frosted_glass\",\"other_style_saved\":true,"
                                  "\"other_scene_theme\":\"crystal\"}", res) == 0, "scene theme accepted");
  saved = ReadAppearanceJson(user);
  Check(saved.find("\"scene_theme\":\"frosted_glass\"") != std::string::npos &&
            saved.find("\"other_scene_theme\":\"crystal\"") != std::string::npos, "scene theme saved");

  Check(WriteAppearanceJson(user, "{\"scene_theme\":\"crystal\",\"scene_custom_colors\":true,\"scene_speed\":0,\"scene_light\":1.5}",
                            res) == 0, "scene adjustments accepted");
  saved = ReadAppearanceJson(user);
  Check(saved.find("\"scene_custom_colors\":true") != std::string::npos && saved.find("\"scene_speed\":0") != std::string::npos &&
            saved.find("\"scene_light\":1.5") != std::string::npos, "scene adjustments saved");

  // 旧配置里的专用效果迁到同名场景主题，旧键不再写出；新键有值时以新键为准
  Check(WriteAppearanceJson(user, "{\"experimental_shader\":\"liquid_prism\",\"other_style_saved\":true,"
                                  "\"other_experimental_shader\":\"celestial_orrery\"}", res) == 0, "legacy shader accepted");
  saved = ReadAppearanceJson(user);
  Check(saved.find("\"scene_theme\":\"liquid_prism\"") != std::string::npos &&
            saved.find("\"other_scene_theme\":\"celestial_orrery\"") != std::string::npos &&
            saved.find("experimental_shader") == std::string::npos, "legacy shader becomes scene theme");
  Check(WriteAppearanceJson(user, "{\"experimental_shader\":\"liquid_prism\",\"scene_theme\":\"crystal\"}", res) == 0 &&
            ReadAppearanceJson(user).find("\"scene_theme\":\"crystal\"") != std::string::npos, "scene theme wins over legacy key");

  // 方寸绘境：小数、带透明度的颜色、另一套基础样式、分块边框
  Check(WriteAppearanceJson(user, "{\"font_size\":17.5,\"shadow_mode\":\"custom\",\"shadow_color\":\"#010201a9\","
                                  "\"badge_scale\":1.05,\"other_style_saved\":true,\"other_theme\":\"dark\","
                                  "\"frame_mode\":\"pieces\",\"frame_piece_top\":\"03-top.png\","
                                  "\"frame_part_top_y\":-2.5,\"widget_anchor\":0.9}", res) == 0,
        "gallery payload accepted");
  saved = ReadAppearanceJson(user);
  Check(saved.find("\"font_size\":17.5") != std::string::npos, "decimal kept");
  Check(saved.find("\"shadow_color\":\"#010201A9\"") != std::string::npos, "rgba color");
  Check(saved.find("\"badge_scale\":1.05") != std::string::npos, "badge scale");
  Check(saved.find("\"other_theme\":\"dark\"") != std::string::npos, "other style saved");
  Check(saved.find("\"frame_part_top_y\":-2.5") != std::string::npos, "piece part saved");
  Check(saved.find("\"frame_part_left_") == std::string::npos, "pieces without image omitted");
  Check(saved.find("\"widget_anchor\":1") != std::string::npos, "anchor snapped");
  const char* bad_gallery[] = {
      "{\"shadow_mode\":\"fancy\"}",
      "{\"background_image\":\"../x.png\"}",
      "{\"shadow_radius\":31}",
  };
  for (const char* payload : bad_gallery) {
    Check(WriteAppearanceJson(user, payload, res) != 0, payload);
  }
}

void TestDeviceSyncUtil() {
  using namespace suzu::win::server::sync_util;
  const std::string header = "# id\tname\tplatform\tpub\tuserdb\trole\n";
  Check(!HasPairedPeers(""), "empty peers.tsv");
  Check(!HasPairedPeers(header), "header only");
  // 解除配对的设备：公钥列为空
  Check(!HasPairedPeers(header + "sz01\tMac\tmacos\t\t1\thost\t0\t0\t0\t\t\t\t1\t1\n"), "unpaired row");
  Check(HasPairedPeers(header + "sz01\tMac\tmacos\t\t1\thost\r\nsz02\tPhone\tandroid\tabcd\t1\tclient\r\n"), "paired row");
}

// 候选框图片：APNG 编码再解码像素不变、文件名校验、切线识别、导入与删除（核心处理用原样返回的替身）
suzu::win::skin::Animation MakeAnim(int w, int h, int frames) {
  suzu::win::skin::Animation a;
  a.width = w;
  a.height = h;
  for (int f = 0; f < frames; f++) {
    std::vector<uint8_t> px(size_t(w) * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
      px[i] = static_cast<uint8_t>(i * 7 + f * 50);
      px[i + 1] = static_cast<uint8_t>(i * 3);
      px[i + 2] = static_cast<uint8_t>(255 - f * 80);
      px[i + 3] = static_cast<uint8_t>(i % 12 == 0 ? 128 : 255);
    }
    px[4] = px[5] = px[6] = px[7] = 0;   // 一个全透明像素
    a.frames.push_back(std::move(px));
    a.delays.push_back(f == 0 ? 0.05 : 0.2);
  }
  return a;
}

void TestSkinCodec(const std::filesystem::path& dir) {
  namespace skin = suzu::win::skin;
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);

  Check(skin::IsValidSkinName("widget-1a2b3c4d.png"), "skin name plain");
  Check(skin::IsValidSkinName("frame_top-left.v2.PNG"), "skin name mixed");
  Check(skin::IsValidSkinName(std::string(180, 'a')), "skin name 180 bytes");
  const char* bad_names[] = {"", ".png", "a..png", "a/b.png", "a\\b.png", "a b.png", "\xE4\xB8\xAD.png", "c:x.png"};
  for (const char* n : bad_names) Check(!skin::IsValidSkinName(n), n);
  Check(!skin::IsValidSkinName(std::string(181, 'a')), "skin name too long");
  Check(skin::SkinsDir(L"C:\\u") == L"C:\\u\\skins" && skin::SkinsDir(L"C:\\u\\") == L"C:\\u\\skins", "skins dir");

  // 动图：存成 APNG 再读回，像素与停留时间不变
  const skin::Animation anim = MakeAnim(5, 3, 3);
  const auto apng = dir / L"anim.png";
  Check(skin::EncodePngFile(apng.wstring(), anim), "encode apng");
  Check(ReadAll(apng).find("acTL") != std::string::npos, "apng has acTL");
  skin::Animation back;
  Check(skin::DecodeFile(apng.wstring(), back), "decode apng");
  Check(back.width == 5 && back.height == 3 && back.frames.size() == 3 && back.delays.size() == 3, "apng shape");
  if (back.frames.size() == 3) {
    for (int f = 0; f < 3; f++) Check(back.frames[f] == anim.frames[f], "apng pixels");
    Check(std::abs(back.delays[0] - 0.05) < 1e-6 && std::abs(back.delays[2] - 0.2) < 1e-6, "apng delays");
  }
  Check(skin::DecodeFile(apng.wstring(), back, 1) && back.frames.size() == 1 && back.frames[0] == anim.frames[0],
        "apng first frame only");

  // 静态图：普通 PNG，没有 acTL
  const skin::Animation still = MakeAnim(4, 4, 1);
  const auto png = dir / L"still.png";
  Check(skin::EncodePngFile(png.wstring(), still), "encode png");
  Check(ReadAll(png).find("acTL") == std::string::npos, "png has no acTL");
  Check(skin::DecodeFile(png.wstring(), back) && back.frames.size() == 1 && back.frames[0] == still.frames[0],
        "png round trip");
  Check(!skin::DecodeFile((dir / L"missing.png").wstring(), back), "missing file");
  const uint8_t junk[] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
  Check(!skin::DecodeBytes(junk, sizeof(junk), back), "junk bytes");

  // 缩放：尺寸对，全不透明的图缩完仍不透明
  skin::Animation big;
  big.width = 40;
  big.height = 20;
  big.frames.emplace_back(size_t(40) * 20 * 4, uint8_t(200));
  big.delays.push_back(0.1);
  for (size_t i = 3; i < big.frames[0].size(); i += 4) big.frames[0][i] = 255;
  Check(skin::Resize(big, 10, 5, back) && back.width == 10 && back.height == 5 && back.frames[0][3] == 255 &&
            std::abs(int(back.frames[0][0]) - 200) <= 1,
        "resize");
  std::filesystem::remove_all(dir, ec);
}

SuzuStatus FakeSkinProcess(const uint8_t* rgba, int32_t w, int32_t h, int32_t n, uint32_t flags,
                           SuzuSkinImage* out) {
  (void)flags;
  const size_t bytes = size_t(w) * h * 4 * n;
  out->width = w;
  out->height = h;
  out->frame_count = n;
  out->rgba = static_cast<uint8_t*>(std::malloc(bytes));
  if (out->rgba == nullptr) return SUZU_E_INTERNAL;
  std::memcpy(out->rgba, rgba, bytes);
  out->svg = nullptr;
  out->pixel_art = false;
  return SUZU_OK;
}

void FakeSkinFree(SuzuSkinImage* image) {
  std::free(image->rgba);
  image->rgba = nullptr;
}

std::string JsonField(const std::string& body, const char* key) {
  std::vector<std::pair<std::string, suzu::input::json::Value>> kv;
  std::string err;
  if (!suzu::input::json::parse_flat_object(body, &kv, &err)) return {};
  for (const auto& item : kv) {
    if (item.first != key) continue;
    if (item.second.kind == suzu::input::json::Value::String) return item.second.str;
    if (item.second.kind == suzu::input::json::Value::Number) return std::to_string(static_cast<long long>(item.second.num));
    if (item.second.kind == suzu::input::json::Value::Bool) return item.second.b ? "true" : "false";
  }
  return {};
}

void TestSkinStore(const std::filesystem::path& dir) {
  namespace skin = suzu::win::skin;
  using namespace suzu::win::server;
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);
  const std::string user = dir.u8string();
  const fs::path skins = dir / L"skins";

  // 九宫格切线：5 像素宽的红边，中间白色
  std::vector<uint8_t> px(30 * 30 * 4, 255);
  for (int y = 0; y < 30; y++) {
    for (int x = 0; x < 30; x++) {
      if (x < 5 || y < 5 || x >= 25 || y >= 25) {
        uint8_t* p = &px[(size_t(y) * 30 + x) * 4];
        p[1] = p[2] = 0;
      }
    }
  }
  const SkinSlices s = AutoSkinSlices(px.data(), 30, 30);
  Check(s.top == 5 && s.right == 5 && s.bottom == 5 && s.left == 5, "auto slices");

  SkinCoreFns fns;
  fns.process = FakeSkinProcess;
  fns.free_image = FakeSkinFree;
  const auto picked = dir / L"\u9739\u96f3.png";   // 中文文件名
  Check(skin::EncodePngFile(picked.wstring(), MakeAnim(20, 10, 2)), "write picked file");
  std::string res;
  const std::string payload =
      "{\"role\":\"widget\",\"path\":" + suzu::input::json::quote(picked.u8string()) +
      ",\"remove_background\":true,\"restore_pixels\":true}";
  Check(ImportSkin(user, payload, fns, res) == 0, "import widget");
  const std::string image = JsonField(res, "image"), source = JsonField(res, "source");
  Check(image.rfind("widget-", 0) == 0 && source.rfind("widget-original-", 0) == 0 &&
            source.size() > 4 && source.compare(source.size() - 4, 4, ".png") == 0,
        "import names");
  Check(JsonField(res, "frames") == "2" && JsonField(res, "width") == "20" && JsonField(res, "pixelated") == "false",
        "import shape");
  Check(fs::exists(skins / image) && fs::exists(skins / source), "import files");
  Check(ReadAll(skins / source) == ReadAll(picked), "original copied");

  // 从原图重新处理
  Check(ImportSkin(user, "{\"role\":\"widget\",\"source\":" + suzu::input::json::quote(source) + "}", fns, res) == 0 &&
            JsonField(res, "source") == source && JsonField(res, "image") != image,
        "reprocess widget");
  const std::string image2 = JsonField(res, "image");

  // 边框：只取第一帧，带切线
  const auto frame_pick = dir / L"frame.png";
  suzu::win::skin::Animation frame_img;
  frame_img.width = frame_img.height = 30;
  frame_img.frames.push_back(px);
  frame_img.delays.push_back(0.1);
  Check(skin::EncodePngFile(frame_pick.wstring(), frame_img), "write frame file");
  Check(ImportSkin(user, "{\"role\":\"frame\",\"path\":" + suzu::input::json::quote(frame_pick.u8string()) + "}",
                   fns, res) == 0 &&
            JsonField(res, "slice_top") == "5" && JsonField(res, "slice_left") == "5" &&
            JsonField(res, "frames") == "1",
        "import frame");
  const std::string frame_name = JsonField(res, "image");
  Check(ReadSkinSlices(user, "{\"image\":" + suzu::input::json::quote(frame_name) + "}", res) == 0 &&
            JsonField(res, "slice_right") == "5" && JsonField(res, "slice_bottom") == "5",
        "skin.slices");

  const char* bad[] = {
      "{\"role\":\"poster\",\"source\":\"a.png\"}",
      "{\"role\":\"widget\"}",
      "{\"role\":\"widget\",\"source\":\"../x.png\"}",
      "{\"role\":\"widget\",\"source\":\"nope.png\"}",
      "{\"role\":\"widget\",\"path\":\"relative.png\"}",
  };
  for (const char* p : bad) Check(ImportSkin(user, p, fns, res) == SUZU_E_VALIDATION, p);
  Check(ImportSkin(user, "{\"role\":\"widget\",\"source\":" + suzu::input::json::quote(source) + "}", SkinCoreFns{},
                   res) == SUZU_E_NOT_IMPLEMENTED,
        "import without core");

  Check(RemoveSkins(user, "{\"names\":\"ok.png|../evil.png\"}", res) == SUZU_E_VALIDATION, "remove rejects bad name");
  Check(fs::exists(skins / image), "rejected remove leaves files");
  Check(RemoveSkins(user, "{\"names\":\"" + image + "|" + image2 + "|" + source + "|missing.png\"}", res) == 0,
        "remove");
  Check(!fs::exists(skins / image) && !fs::exists(skins / image2) && !fs::exists(skins / source), "removed files");

  // C4：skin.normalize 按用途缩放重编码（背景高 > 400 缩到 400，挂件边长 > 512 缩到 512）
  const auto big_bg = dir / L"big-bg.png";
  Check(skin::EncodePngFile(big_bg.wstring(), MakeAnim(800, 800, 1)), "write big bg");
  Check(NormalizeSkin(user, "{\"role\":\"background\",\"path\":" + suzu::input::json::quote(big_bg.u8string()) +
                                ",\"pixelated\":false}",
                      fns, res) == 0,
        "normalize big bg");
  Check(JsonField(res, "height") == "400" && JsonField(res, "width") == "400", "normalize bg downscaled to 400");
  const auto big_widget = dir / L"big-widget.png";
  Check(skin::EncodePngFile(big_widget.wstring(), MakeAnim(800, 600, 1)), "write big widget");
  Check(NormalizeSkin(user, "{\"role\":\"widget\",\"path\":" + suzu::input::json::quote(big_widget.u8string()) +
                                ",\"pixelated\":false}",
                      fns, res) == 0,
        "normalize big widget");
  Check(JsonField(res, "width") == "512", "normalize widget downscaled to 512");

  // W2：DecodeLimits 按用途拦截超尺寸图
  skin::Animation limited;
  skin::DecodeLimits bg_lim{8192, 400, 8192ULL * 400};
  Check(!skin::DecodeFile(big_bg.wstring(), limited, 1, bg_lim), "DecodeLimits rejects 800x800 for bg");
  skin::DecodeLimits ok_lim{8192, 800, 8192ULL * 800};
  Check(skin::DecodeFile(big_bg.wstring(), limited, 1, ok_lim) && limited.width == 800, "DecodeLimits accepts within cap");

  // W7 & W8：整数项取整、分块缺省沿用整体、decorations_enabled 按 frame_mode 推断
  {
    std::string out_json;
    const std::string w78 =
        "{\"page_size\":4.6,\"frame_slice_top\":3.7,\"frame_mode\":\"pieces\","
        "\"frame_scale\":3,\"frame_edge\":\"tile\",\"frame_pixelated\":true,"
        "\"frame_piece_top\":\"t.png\"}";
    Check(WriteAppearanceJson(user, w78, out_json) == 0, "w7/w8 write");
    const std::string saved = ReadAppearanceJson(user);
    Check(JsonField(saved, "page_size") == "5" && JsonField(saved, "frame_slice_top") == "4", "w7 integer rounding");
    Check(JsonField(saved, "frame_part_top_scale") == "3" && JsonField(saved, "frame_part_top_edge") == "tile" &&
              JsonField(saved, "frame_part_top_pixelated") == "true",
          "w8 piece inherits global frame settings");
    // frame_mode=pieces 且仅有 frame_image（无分块图）时 decorations_enabled 应推断为 false
    const std::string w8_mode = "{\"frame_mode\":\"pieces\",\"frame_image\":\"whole.png\"}";
    Check(WriteAppearanceJson(user, w8_mode, out_json) == 0, "w8 mode write");
    Check(JsonField(ReadAppearanceJson(user), "decorations_enabled") == "false",
          "w8 decorations_enabled respects frame_mode");
    Check(JsonField(ReadAppearanceJson(user), "widget_flipped") == "false",
          "widget_flipped default false");
    Check(WriteAppearanceJson(user, "{\"widget_flipped\":true}", out_json) == 0 &&
              JsonField(ReadAppearanceJson(user), "widget_flipped") == "true",
          "widget_flipped round trip");
  }
  fs::remove_all(dir, ec);
}

// 与 Mac 的 OfflineAutoChecks.autoRules 相同
void TestOfflineAuto() {
  using suzu::win::server::OfflineAuto;
  const double start = 2000000000;
  struct With {
    bool away = false, dirty = false, composing = false, recovered = false;
    double back = -1, jitter = 0;
  };
  auto due = [&](const OfflineAuto& s, double minutes, With w = {}) {
    OfflineAuto::Moment m;
    m.now = start + minutes * 60;
    m.away = w.away;
    m.dirty = w.dirty;
    m.composing = w.composing;
    m.recovered = w.recovered;
    m.jitter = w.jitter;
    if (w.back >= 0) m.back = start + w.back * 60;
    return s.Due(m);
  };
  With away, away_dirty, dirty, back, typing, late, recovered;
  away.away = away_dirty.away = away_dirty.dirty = dirty.dirty = true;
  typing.composing = true;
  typing.back = 19;
  late.jitter = 600;
  recovered.recovered = true;
  OfflineAuto s;
  s.last = start;
  Check(!due(s, 5, away_dirty) && due(s, 10, away_dirty), "offline: away waits for the gap");
  Check(!due(s, 600, away), "offline: away without changes stays quiet");
  back.back = 19.9;
  Check(!due(s, 20, back), "offline: settle after coming back");
  back.back = 19.7;
  Check(due(s, 20, back), "offline: sync after coming back");
  back.back = 4;
  Check(!due(s, 5, back), "offline: checked recently");
  Check(!due(s, 20, typing), "offline: not while composing");
  Check(!due(s, 59, dirty) && due(s, 60) && !due(s, 65, late) && due(s, 70, late), "offline: hourly with jitter");
  Check(due(s, -5), "offline: clock moved back");
  Check(due(OfflineAuto(), 0), "offline: never synced");
  s.day = OfflineAuto::DayOf(start);
  s.uploads = OfflineAuto::kBusyDay;
  Check(!due(s, 30, away_dirty) && due(s, 60, away_dirty), "offline: slower after many uploads");
  s.day = "2000-1-1";
  Check(due(s, 30, away_dirty), "offline: next day recovers");
  s.failure = "network";
  s.not_before = start + 90 * 60;
  Check(!due(s, 70) && due(s, 70, recovered) && due(s, 90), "offline: network retry");
  s.failure = "busy";
  Check(!due(s, 70, recovered), "offline: throttled waits");
  s.not_before.reset();
  s.needs_user = true;
  Check(!due(s, 600), "offline: waits for user");
  s.needs_user = false;
  s.on = false;
  Check(!due(s, 600), "offline: switched off");

  const OfflineAuto p = OfflineAuto::Parse(
      "{\"on\":false,\"last\":1767100000.5,\"failure\":\"busy\",\"failures\":2,\"not_before\":1767100300,\"needs_user\":true,\"day\":\"2026-1-2\",\"uploads\":3}");
  Check(!p.on && p.last && *p.last == 1767100000.5 && p.failure == "busy" && p.not_before && p.needs_user && p.day == "2026-1-2" && p.uploads == 3,
        "offline: record read");
  const OfflineAuto none = OfflineAuto::Parse("{\"on\":true,\"last\":null,\"not_before\":null}");
  Check(none.on && !none.last && !none.not_before && OfflineAuto::Parse("").on, "offline: empty record");
}

// 等一步做完：旧任务的结果不要，停止时立刻返回
void TestOfflineHost() {
  using namespace suzu::win::server;
  OfflineHost host;
  CoreBridge::ManagementApi api;
  uint32_t status = 0;
  std::string out;
  auto step = [&](double run) {
    suzu::input::json::Value v;
    v.kind = suzu::input::json::Value::Number;
    v.num = run;
    host.Handle("offline.step", {{"run", v}}, api, nullptr, status, out);
  };
  Check(!host.OnEvent("synced", "{}") && host.OnEvent("offline_step", "{\"run\":7}"), "offline host: only its own events");
  step(7);
  Check(status == SUZU_E_NOT_FOUND, "offline host: not the current run");
  host.OnEvent("offline_progress", "{\"done\":1,\"total\":2}");
  step(0);
  Check(status == SUZU_OK && out == "{\"pending\":true,\"done\":1,\"total\":2}", "offline host: pending with progress");
  host.OnEvent("offline_step", "{\"run\":0,\"error\":\"\"}");
  step(0);
  Check(status == SUZU_OK && out == "{\"run\":0,\"error\":\"\"}", "offline host: step delivered");
  host.Interrupt();
  step(0);
  Check(status == SUZU_E_NOT_FOUND, "offline host: interrupted");
  host.Handle("offline.state", {}, api, nullptr, status, out);
  Check(status == SUZU_E_NOT_IMPLEMENTED, "offline host: old core");
}

// 启动后等 15 秒做第一次。设置程序由本程序扮演：记下收到的目录，返回“等用户处理”
int RunOfflineAuto(const std::filesystem::path& dir) {
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir / L"suzu_sync", ec);
  std::ofstream(dir / L"suzu_sync" / L"offline_remote.json") << "{}";
  wchar_t self[MAX_PATH * 2]{};
  GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
  const HANDLE told = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  suzu::win::server::OfflineAutoSync sync;
  sync.Start(self, dir.wstring(), {[] { return uint64_t{1}; }, [] { return false; }, [told] { SetEvent(told); }});
  Check(WaitForSingleObject(told, 40000) == WAIT_OBJECT_0, "offline auto: started and reported back");
  sync.Stop();
  CloseHandle(told);
  Check(ReadAll(dir / L"ran.txt") == "ran", "offline auto: got the user directory");
  return g_failures == 0 ? 0 : 1;
}

int wmain(int argc, wchar_t** argv) {
  if (argc == 3 && std::wstring(argv[1]) == L"--sync-offline") {
    std::ofstream(std::filesystem::path(argv[2]) / L"ran.txt") << "ran";
    return 3;
  }
  if (argc == 3 && std::wstring(argv[1]) == L"--offline-auto") return RunOfflineAuto(argv[2]);
  const std::filesystem::path scratch =
      argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / L"suzu-server-tests";
  TestEnglishState();
  TestInputMenuService();
  TestRefusedChordRule();
  TestReadNotifiedVersion();
  TestGlyphScan(scratch / L"glyph");
  TestInstallHold(scratch / L"hold");
  TestDefaultThemeMark(scratch / L"default-theme");
  TestAppearanceStore(scratch / L"appearance");
  TestAppearanceBackup(scratch / L"appearance");
  TestDeviceSyncUtil();
  TestOfflineAuto();
  TestOfflineHost();
  TestSkinCodec(scratch / L"skin-codec");
  TestSkinStore(scratch / L"skin-store");
  if (g_failures == 0) std::printf("server unit tests passed\n");
  return g_failures == 0 ? 0 : 1;
}
