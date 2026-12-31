// 按键契约测试：TIP 在 OnTestKeyDown 里的预测（KeyFlow::TestKeyDown）必须与真实
// Rime 核心对同一个键的处理结果一致。
//
// 测试阶段声明吞键而 Rime 实际拒绝，WPS 表格、微信等只认测试结果的宿主会丢键
// （issue #3 的数字键、Caps Lock 大写）；测试阶段放行而 Rime 本会处理，这个键就
// 永远到不了 Rime，输入法功能失效。两种都算违约。Rime 拒绝了却改了组字状态或
// 上屏了文字，也算违约：宿主会再把这个键插进文档，等于一个键起了两次作用。
//
// 这里加载真正的 rime_llm.dll 与随包的方案数据，不用 mock，免得测试按 TIP 自己的
// 规则出题。用法：
//   suzu_win_key_contract_test <rime_llm.dll 所在目录> <共享数据目录> <工作目录>
// 工作目录里放用户目录与部署结果，首次运行要编译词库，较慢；之后复用。
// 可选第 4 个参数：真实用户目录（如 %LOCALAPPDATA%\Suzu\rime）。从中复制设置页与手写的配置补丁
// （suzu_settings.yaml、*.custom.yaml）到工作目录再部署，用来核对用户改过的
// 快捷键；只读取真实目录，不写入。随包默认配置与用户配置请用不同的工作目录。

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "custom_marks.h"
#include "core_bridge.h"
#include "key_flow.h"
#include "key_translator.h"

namespace protocol = suzu::win::protocol;
using suzu::win::server::CoreBridge;
using suzu::win::tip::KeyFlow;
using suzu::win::tip::KeyStateInput;
using suzu::win::tip::TranslatedKey;
using suzu::win::tip::TranslateVirtualKey;

namespace {

constexpr int32_t kXkShiftL = 0xFFE1;
constexpr int32_t kXkEscape = 0xFF1B;
constexpr int32_t kReleaseMask = 1 << 30;
constexpr int32_t kShift = 1 << 0;
constexpr int32_t kControl = 1 << 2;

struct Key {
  uint32_t vk;
  const char* name;
};

const Key kKeys[] = {
    {'A', "A"}, {'B', "B"}, {'C', "C"}, {'D', "D"}, {'E', "E"}, {'F', "F"}, {'G', "G"},
    {'H', "H"}, {'I', "I"}, {'J', "J"}, {'K', "K"}, {'L', "L"}, {'M', "M"}, {'N', "N"},
    {'O', "O"}, {'P', "P"}, {'Q', "Q"}, {'R', "R"}, {'S', "S"}, {'T', "T"}, {'U', "U"},
    {'V', "V"}, {'W', "W"}, {'X', "X"}, {'Y', "Y"}, {'Z', "Z"},
    {'3', "3"},           {'4', "4"},
    {'1', "1"},           {'0', "0"},
    {VK_OEM_COMMA, ","},  {VK_OEM_PERIOD, "."},
    {VK_OEM_1, ";"},      {VK_OEM_2, "/"},
    {VK_OEM_7, "'"},      {VK_OEM_4, "["},
    {VK_OEM_MINUS, "-"},  {VK_OEM_PLUS, "="},
    {VK_OEM_3, "`"},      {VK_SPACE, "Space"},
    {VK_RETURN, "Enter"}, {VK_BACK, "Backspace"},
    {VK_ESCAPE, "Esc"},   {VK_TAB, "Tab"},
    {VK_LEFT, "Left"},    {VK_RIGHT, "Right"},    {VK_DOWN, "Down"},
    {VK_PRIOR, "PgUp"},   {VK_HOME, "Home"},      {VK_END, "End"},
    {VK_DELETE, "Del"},   {VK_NUMPAD1, "Num1"},
    {VK_F4, "F4"},        {VK_F5, "F5"},
};

struct Mods {
  bool shift, caps, ctrl, alt;
  const char* name;
};

const Mods kMods[] = {
    {false, false, false, false, "-"},
    {true, false, false, false, "Shift"},
    {false, true, false, false, "Caps"},
    {true, true, false, false, "Caps+Shift"},
    {false, false, true, false, "Ctrl"},
    {false, false, false, true, "Alt"},
    {true, false, true, false, "Ctrl+Shift"},
};

// 中文组字（英文标点）：用户按 Ctrl+Shift+3 切到英文标点后组字。这时 Rime 对标点键先上屏
// 候选、再把键交给应用，是“拒绝但有副作用”的典型路径。
enum class State { kIdleZh, kComposingZh, kComposingZhAsciiPunct, kIdleEn };
const char* StateName(State s) {
  switch (s) {
    case State::kIdleZh: return "中文空闲";
    case State::kComposingZh: return "中文组字";
    case State::kComposingZhAsciiPunct: return "组字英标";
    case State::kIdleEn: return "英文空闲";
  }
  return "?";
}

// Ctrl/Alt 组合键（KeyFlow::IsChord）不靠预测：TIP 在先到的回调里把键发给 Rime，
// 按 Rime 的结果吞或放行，所以“吞不吞”天然一致，只检查 Rime 拒绝时有没有副作用。
// 为防 Rime 把应用的常用快捷键也吃掉，随包配置下另外核对这几个键在空闲时必须被 Rime 拒绝。
const char* const kAppShortcuts[] = {"A", "C", "V", "X", "Z", "Y", "S"};
bool IsAppShortcut(const char* key) {
  for (const char* k : kAppShortcuts) {
    if (std::string(k) == key) return true;
  }
  return false;
}

// 组字中引擎不处理的这几个组合键，由服务结束组字（SuzuServer/src/chord_rule.h）。这是有意的状态
// 改变，不算“拒绝但有副作用”，单独核对：组字清空、不上屏；撤销不再交给应用，其余交给应用。
// 期望值在这里另写一份，不调用服务的规则函数，免得规则写错时测试跟着错。
enum class ServerRule { kNone, kPass, kEat };
ServerRule ServerRuleFor(State st, const char* mods, const char* key) {
  if (st != State::kComposingZh && st != State::kComposingZhAsciiPunct) return ServerRule::kNone;
  const std::string m = mods, k = key;
  if (m != "Ctrl" && m != "Ctrl+Shift") return ServerRule::kNone;
  if (k == "Z") return m == "Ctrl" ? ServerRule::kEat : ServerRule::kPass;
  for (const char* p : {"A", "V", "X", "Y", "Home", "End"}) {
    if (k == p) return ServerRule::kPass;
  }
  return ServerRule::kNone;
}

// 已知、暂不修的不一致：技术债务，不是已解决。每条标明影响范围与类别：
//   scope  “严格宿主”：只在只认测试结果的宿主（微信、WPS 表格编辑框等）出错；“所有宿主”：到处都出错。
//   kind   “故障”：用户能感知的错误（丢键、功能打不开）；“差异”：契约不一致但有意保留，用户基本感知不到。
// key 为 nullptr 的条目覆盖一组键，组里有的键本来就一致；指明了 key 的条目一旦变得一致，
// 测试会失败并提示删掉它。完整清单与处理计划见记忆库任务（Windows TIP 按键契约技术债）。
struct KnownGap {
  State state;
  const char* mods;  // nullptr 表示任意
  const char* key;   // nullptr 表示任意
  const char* scope;
  const char* kind;
  const char* why;
};
const KnownGap kKnownGaps[] = {
    // 英文标点状态下组字时按标点：Rime 先上屏候选，再把标点交给应用（拒绝但有副作用）。
    // 普通宿主里得到“候选+标点”，严格宿主里标点丢失。
    {State::kComposingZhAsciiPunct, "-", nullptr, "严格宿主", "故障", "英文标点状态组字后按标点，标点丢失"},
    {State::kComposingZhAsciiPunct, "Shift", nullptr, "严格宿主", "故障", "同上（Shift 标点，如 ! ?）"},
};
const KnownGap* FindKnown(State st, const char* mods, const char* key) {
  for (const auto& g : kKnownGaps) {
    if (g.state == st && (g.mods == nullptr || std::string(g.mods) == mods) &&
        (g.key == nullptr || std::string(g.key) == key)) {
      return &g;
    }
  }
  return nullptr;
}

class Harness {
 public:
  bool Start(const std::wstring& core_dir, const std::wstring& share,
             const std::wstring& work, const std::wstring& real_user) {
    const std::wstring user = work + L"\\user";
    const std::wstring state = work + L"\\state";
    const std::wstring logs = work + L"\\log";
    for (const auto& d : {work, user, state, logs}) CreateDirectoryW(d.c_str(), nullptr);
    if (!real_user.empty()) {
      for (const wchar_t* pattern : {L"suzu_settings.yaml", L"*.custom.yaml"}) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((real_user + L"\\" + pattern).c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
          const std::wstring name = fd.cFileName;
          if (!CopyFileW((real_user + L"\\" + name).c_str(), (user + L"\\" + name).c_str(), FALSE)) {
            std::fprintf(stderr, "复制用户配置失败\n");
            FindClose(h);
            return false;
          }
          std::printf("用户配置：%ls\n", name.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
      }
    }
    if (!bridge_.Initialize(core_dir, share, user, state, logs)) {
      std::fprintf(stderr, "核心加载失败\n");
      return false;
    }
    const auto* mgmt = bridge_.management_api();
    if (mgmt != nullptr && mgmt->deploy_state != nullptr) {
      const auto t0 = std::chrono::steady_clock::now();
      while (mgmt->deploy_state(bridge_.raw_core()) == SUZU_DEPLOY_RUNNING) {
        if (std::chrono::steady_clock::now() - t0 > std::chrono::minutes(15)) {
          std::fprintf(stderr, "部署超时\n");
          return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
      }
    }
    for (const std::string& mark : suzu::win::CustomMarks::Read()) std::printf("自定义标记：%s\n", mark.c_str());
    if (bridge_.CreateSession(session_) != protocol::ErrorCode::kOk) return false;
    protocol::ActivateSessionRequest req;
    req.session_id = session_;
    req.app_id = "key_contract_test.exe";
    return bridge_.ActivateSession(req, last_) == protocol::ErrorCode::kOk &&
           !last_.schema_id.empty();
  }

  void Stop() { bridge_.Shutdown(); }

  bool Send(int32_t keycode, int32_t mods, protocol::SnapshotResponse& out) {
    protocol::ProcessKeyRequest req;
    req.session_id = session_;
    req.keycode = keycode;
    req.modifiers = mods;
    if (bridge_.ProcessKey(req, out) != protocol::ErrorCode::kOk) return false;
    last_ = out;
    // 随包 key_binder 的开关键（Ctrl+Shift+3 中英标点、Ctrl+Shift+4 简繁）。快照不带这两个
    // 选项，在这里记下，下一个用例开始前复原，免得一个用例改的状态影响后面的用例。
    if (out.handled && mods == (kShift | kControl)) {
      if (keycode == '#') ascii_punct_ = !ascii_punct_;
      if (keycode == '$') traditional_ = !traditional_;
    }
    return true;
  }

  // 把会话带到给定状态。返回 false 表示做不到（测试本身出错）。
  bool Enter(State st) {
    protocol::SnapshotResponse s;
    for (int i = 0; i < 3 && last_.composing; ++i) Send(kXkEscape, 0, s);
    const bool want_punct = st == State::kComposingZhAsciiPunct;
    if (ascii_punct_ != want_punct) Send('#', kShift | kControl, s);
    if (traditional_) Send('$', kShift | kControl, s);
    if (ascii_punct_ != want_punct || traditional_) return false;
    const bool want_ascii = st == State::kIdleEn;
    if (last_.ascii_mode != want_ascii) {
      Send(kXkShiftL, 0, s);
      Send(kXkShiftL, kReleaseMask, s);
    }
    if (last_.ascii_mode != want_ascii || last_.composing) return false;
    if (st == State::kComposingZh || st == State::kComposingZhAsciiPunct) {
      Send('n', 0, s);
      Send('i', 0, s);
      return last_.composing && !last_.ascii_mode;
    }
    return true;
  }

  // 用户按下 Caps Lock：按 TIP 的做法（KeyFlow::OnCapsDown）把 Caps_Lock 发给 Rime，结果同步进 flow。
  // turning_on 为按下之前系统大写是关着的；回调时系统状态已翻转，所以 ks.caps_lock 取反。
  // 返回 false 表示 ProcessKey 失败（测试本身出错）。
  bool PressCaps(bool turning_on, KeyFlow& flow, protocol::SnapshotResponse& out) {
    KeyStateInput ks;
    ks.vk = VK_CAPITAL;
    ks.caps_lock = turning_on;
    const TranslatedKey tk = TranslateVirtualKey(ks);
    if (!tk.valid) return false;
    if (flow.OnCapsDown(false, ++caps_event_time_, caps_event_time_ * 5000ull) != KeyFlow::CapsDown::kSend) {
      return false;
    }
    if (!Send(tk.keycode, KeyFlow::CapsPressModifiers(ks), out)) return false;
    flow.OnSnapshot(out.composing, out.ascii_mode);
    flow.SetCapsEaten(out.handled);
    return true;
  }

  const protocol::SnapshotResponse& last() const { return last_; }

  // 停在英文时的两个开关，走真实核心；时间用假的，不真等十分钟。返回没通过的条数。
  int CheckEnglish(const std::wstring& work) {
    using protocol::kCmdEnglishKey;
    using protocol::kCmdFocusHint;
    static uint64_t now = 0;
    now = 1000000;
    constexpr uint64_t kTen = suzu::win::server::EnglishIdle::kTimeoutMs;
    int bad = 0;
    const auto check = [&bad](bool ok, const char* what) {
      if (!ok) ++bad, std::printf("违约    英文状态：%s\n", what);
    };
    const std::wstring path = work + L"\\input_prefs.json";
    const auto write = [&path](const char* text) {
      DeleteFileW(path.c_str());
      if (*text == 0) return;
      Sleep(20);  // 修改时间要和上一份不同
      std::ofstream(std::filesystem::path(path), std::ios::binary) << text;
    };
    const auto focus = [this](uint64_t session, const char* app) {
      protocol::ActivateSessionRequest req;
      req.session_id = session;
      req.app_id = app;
      protocol::SnapshotResponse s;
      bridge_.ActivateSession(req, s);
      if (session == session_) last_ = s;
      return s;
    };
    const auto command = [this](uint64_t session, int32_t cmd, int32_t arg) {
      protocol::CommandRequest req;
      req.session_id = session;
      req.command = cmd;
      req.arg = arg;
      protocol::SnapshotResponse s;
      if (bridge_.Command(req, s) != protocol::ErrorCode::kOk) s.handled = s.ascii_mode = true;
      return s;
    };
    uint64_t other = 0;
    if (bridge_.CreateSession(other) != protocol::ErrorCode::kOk) return 1;
    write("");
    bridge_.SetClockForTest([] { return now; });
    bridge_.SetEnglishPrefsPath(path);

    // 托盘图标听到的状态和通知次数
    check(Enter(State::kIdleZh), "从中文开始");
    bool tray = false;
    int told = 0;
    bridge_.SetAsciiListener([&](bool ascii) { tray = ascii, ++told; });

    // 都关着：不提示，过多久都停在英文
    check(Enter(State::kIdleEn), "进入英文");
    check(tray && told == 1, "按键切到英文，托盘跟着变");
    check(bridge_.ToggleOptionAllSessions("ascii_mode") && !tray, "托盘菜单切到中文");
    check(bridge_.ToggleOptionAllSessions("ascii_mode") && tray && told == 3, "托盘菜单切回英文");
    protocol::SnapshotResponse s = focus(other, "b");
    check(s.ascii_mode && !s.english_focus_hint && !s.english_idle_revert, "默认关闭");
    check(!command(other, kCmdFocusHint, 0).handled, "关着不提示");
    now += kTen * 2;
    check(!bridge_.EnglishIdleDue(now) && focus(session_, "a").ascii_mode, "关着不切回");

    // 打开后换一次输入框就生效
    write("{\"englishFocusHint\":true,\"englishIdleRevert\":true}");
    s = focus(other, "b");
    check(s.ascii_mode && s.english_focus_hint && s.english_idle_revert, "打开后生效");
    check(command(other, kCmdFocusHint, 0).handled && !command(other, kCmdFocusHint, 0).handled, "同一个应用只提示一次");
    now += kTen - 1;
    check(command(other, kCmdEnglishKey, 0).ascii_mode, "没到时间");
    now += kTen - 1;
    check(!bridge_.EnglishIdleDue(now) && command(other, kCmdEnglishKey, 500).ascii_mode, "按过键重新计时");
    now += kTen - 500;
    check(bridge_.EnglishIdleDue(now), "到点");
    check(tray && told == 3, "没切换就不重复通知");
    check(!command(other, kCmdEnglishKey, 0).ascii_mode, "到点后按键前先切回中文");
    check(!tray && told == 4, "自动切回中文，托盘跟着变");
    check(!focus(session_, "a").ascii_mode && !command(session_, kCmdFocusHint, 0).handled, "别的输入框也是中文，不提示");

    // 定时切回：手动切换过的不会被反着切到英文
    check(Enter(State::kIdleEn), "再进入英文");
    check(!command(session_, kCmdFocusHint, 0).handled, "刚切到英文时已经看过提示");
    check(focus(other, "b").ascii_mode && command(other, kCmdFocusHint, 0).handled, "重新切到英文后别的应用再提示");
    now += kTen;
    bridge_.RevertEnglishIfIdle();
    bridge_.RevertEnglishIfIdle();
    check(!focus(session_, "a").ascii_mode && !bridge_.EnglishIdleDue(now + kTen * 9), "定时切回中文");

    // 到点前关掉开关
    check(Enter(State::kIdleEn), "第三次进入英文");
    write("");
    now += kTen;
    bridge_.RevertEnglishIfIdle();
    check(focus(session_, "a").ascii_mode, "关掉后不再切回");

    // 大写锁定带来的英文也会切回，关大写后仍是中文
    write("{\"englishIdleRevert\":true}");
    focus(session_, "a");
    check(Enter(State::kIdleZh), "回到中文");
    KeyFlow flow;
    check(PressCaps(true, flow, s) && s.ascii_mode, "开大写进英文");
    now += kTen;
    bridge_.RevertEnglishIfIdle();
    check(PressCaps(false, flow, s) && !s.ascii_mode, "关大写后是中文");
    write("");
    focus(session_, "a");
    bridge_.SetAsciiListener(nullptr);
    bridge_.DestroySession(other);
    return bad;
  }

 private:
  CoreBridge bridge_;
  uint64_t session_ = 0;
  protocol::SnapshotResponse last_;
  bool ascii_punct_ = false;
  bool traditional_ = false;
  uint32_t caps_event_time_ = 0;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 4) {
    std::fprintf(stderr, "用法：suzu_win_key_contract_test <核心目录> <共享数据目录> <工作目录> [真实用户目录]\n");
    return 2;
  }
  SetConsoleOutputCP(CP_UTF8);
  Harness h;
  if (!h.Start(argv[1], argv[2], argv[3], argc > 4 ? argv[4] : L"")) return 2;

  // 设了 SUZU_KEY_CONTRACT_DUMP 就逐条打印预测与实际，供排查用。
  const bool dump = GetEnvironmentVariableW(L"SUZU_KEY_CONTRACT_DUMP", nullptr, 0) > 0;
  const bool bundled = argc <= 4;  // 没给真实用户目录：只用随包默认配置
  int failures = 0, known = 0, healed = 0, checked = 0, ruled = 0;

  // Caps Lock 按下本身（issue #3 追报：组字时开 Caps，字母和 Backspace 都失灵）。
  // 随包配置 good_old_caps_lock: true、Caps_Lock: clear：开 Caps 时组字被清掉且进入英文，
  // 不上屏；Rime 把 Caps 键交还系统（未处理），由系统切换大写，TIP 不能吞键，否则系统大写
  // 状态不变而 Rime 以为变了；关 Caps 回到中文。用自定义配置跑时这些期望可能不适用，
  // 违约会直接列出，由使用者对照配置判断。
  for (State st : {State::kIdleZh, State::kComposingZh, State::kComposingZhAsciiPunct,
                   State::kIdleEn}) {
    if (!h.Enter(st)) {
      std::fprintf(stderr, "无法进入状态 %s\n", StateName(st));
      h.Stop();
      return 2;
    }
    const bool was_ascii = h.last().ascii_mode;
    KeyFlow flow;
    flow.OnSnapshot(h.last().composing, h.last().ascii_mode);
    protocol::SnapshotResponse on, off;
    if (!h.PressCaps(true, flow, on)) {
      std::fprintf(stderr, "Caps 按下失败\n");
      h.Stop();
      return 2;
    }
    ++checked;
    const bool want_ascii = true;  // 开 Caps 后进入英文（IdleEn 本来就是英文）
    const bool bad_on = on.handled || !on.commit_text.empty() || on.composing || !on.preedit.empty() ||
                        on.ascii_mode != want_ascii;
    if (dump) {
      std::printf("DUMP\t%s\tCapsOn\thandled=%d\tcommit=%s\tpreedit=%s\tcomposing=%d\tascii=%d\n", StateName(st),
                  on.handled ? 1 : 0, on.commit_text.c_str(), on.preedit.c_str(), on.composing ? 1 : 0,
                  on.ascii_mode ? 1 : 0);
    }
    if (bad_on) {
      ++failures;
      std::printf("违约    %-8s Caps 按下：handled=%d commit=\"%s\" preedit=\"%s\" composing=%d ascii=%d（应未处理、无上屏、无组字、英文）\n",
                  StateName(st), on.handled ? 1 : 0, on.commit_text.c_str(), on.preedit.c_str(),
                  on.composing ? 1 : 0, on.ascii_mode ? 1 : 0);
    }
    // 之后 TIP 的镜像必须与 Rime 一致，空闲的英文状态不再吞字母。
    if (flow.composing() != on.composing || flow.ascii_mode() != on.ascii_mode) {
      ++failures;
      std::printf("违约    %-8s Caps 按下后镜像与 Rime 不一致\n", StateName(st));
    }
    // 再按一次关 Caps：回到按之前的中英状态，不留组字。
    ++checked;
    flow.OnSnapshot(on.composing, on.ascii_mode);
    KeyFlow flow2;
    flow2.OnSnapshot(on.composing, on.ascii_mode);
    if (!h.PressCaps(false, flow2, off)) {
      std::fprintf(stderr, "Caps 关闭失败\n");
      h.Stop();
      return 2;
    }
    if (dump) {
      std::printf("DUMP\t%s\tCapsOff\thandled=%d\tcommit=%s\tpreedit=%s\tcomposing=%d\tascii=%d\n", StateName(st),
                  off.handled ? 1 : 0, off.commit_text.c_str(), off.preedit.c_str(), off.composing ? 1 : 0,
                  off.ascii_mode ? 1 : 0);
    }
    if (off.handled || !off.commit_text.empty() || off.composing || off.ascii_mode != was_ascii) {
      ++failures;
      std::printf("违约    %-8s Caps 关闭：handled=%d commit=\"%s\" composing=%d ascii=%d（应未处理、无上屏、恢复 ascii=%d）\n",
                  StateName(st), off.handled ? 1 : 0, off.commit_text.c_str(), off.composing ? 1 : 0,
                  off.ascii_mode ? 1 : 0, was_ascii ? 1 : 0);
    }
  }

  // 漏掉 Caps 按下（宿主没送、在别的窗口按的）：Caps 已开、Rime 仍在中文组字。TIP 在下一个键之前
  // 补发一次 Caps（KeyFlow::NeedsCapsResync），之后与正常按 Caps 的结果一致。
  for (State st : {State::kComposingZh, State::kComposingZhAsciiPunct}) {
    if (!h.Enter(st)) {
      std::fprintf(stderr, "无法进入状态 %s\n", StateName(st));
      h.Stop();
      return 2;
    }
    KeyFlow flow;
    flow.OnSnapshot(h.last().composing, h.last().ascii_mode);
    KeyStateInput ks;
    ks.vk = VK_BACK;
    ks.caps_lock = true;
    ++checked;
    if (!flow.NeedsCapsResync(ks)) {
      ++failures;
      std::printf("违约    %-8s 漏掉 Caps 按下：TIP 没发现要补发\n", StateName(st));
      continue;
    }
    protocol::SnapshotResponse fixed;
    if (!h.Send(0xFFE5, 0, fixed)) {
      h.Stop();
      return 2;
    }
    flow.MarkCapsResynced();
    flow.OnSnapshot(fixed.composing, fixed.ascii_mode);
    if (dump) {
      std::printf("DUMP\t%s\tResync\thandled=%d\tcommit=%s\tcomposing=%d\tascii=%d\n", StateName(st),
                  fixed.handled ? 1 : 0, fixed.commit_text.c_str(), fixed.composing ? 1 : 0,
                  fixed.ascii_mode ? 1 : 0);
    }
    if (fixed.handled || !fixed.commit_text.empty() || fixed.composing || !fixed.ascii_mode ||
        flow.NeedsCapsResync(ks) ||
        flow.TestKeyDown(ks, TranslateVirtualKey(ks))) {
      ++failures;
      std::printf("违约    %-8s 补发 Caps 后：handled=%d commit=\"%s\" composing=%d ascii=%d（应清掉组字、英文、不再吞 Backspace）\n",
                  StateName(st), fixed.handled ? 1 : 0, fixed.commit_text.c_str(),
                  fixed.composing ? 1 : 0, fixed.ascii_mode ? 1 : 0);
    }
    KeyFlow restore;
    restore.OnSnapshot(fixed.composing, fixed.ascii_mode);
    protocol::SnapshotResponse off;
    if (!h.PressCaps(false, restore, off)) {
      h.Stop();
      return 2;
    }
  }

  for (State st : {State::kIdleZh, State::kComposingZh, State::kComposingZhAsciiPunct,
                   State::kIdleEn}) {
    for (const auto& m : kMods) {
      for (const auto& k : kKeys) {
        KeyStateInput ks;
        ks.vk = k.vk;
        ks.shift = m.shift;
        ks.caps_lock = m.caps;
        ks.ctrl = m.ctrl;
        ks.alt = m.alt;
        const TranslatedKey tk = TranslateVirtualKey(ks);
        if (!tk.valid) continue;  // TIP 不认识的键不会发给 Rime

        if (!h.Enter(st)) {
          std::fprintf(stderr, "无法进入状态 %s\n", StateName(st));
          h.Stop();
          return 2;
        }
        // 带 Caps 的组合：用户先在这个状态下按了 Caps，之后才按这个键。
        KeyFlow flow;
        flow.OnSnapshot(h.last().composing, h.last().ascii_mode);
        if (m.caps) {
          protocol::SnapshotResponse on;
          if (!h.PressCaps(true, flow, on)) {
            std::fprintf(stderr, "Caps 按下失败\n");
            h.Stop();
            return 2;
          }
        }
        const protocol::SnapshotResponse before = h.last();
        // 组合键：TIP 发给 Rime 后按结果吞键，声明结果就是 after.handled，下面再补上。
        const bool ask = flow.IsChord(ks, tk);
        bool claim = ask ? false : flow.TestKeyDown(ks, tk);

        protocol::SnapshotResponse after;
        if (!h.Send(tk.keycode, tk.modifiers, after)) {
          std::fprintf(stderr, "ProcessKey 失败\n");
          h.Stop();
          return 2;
        }
        ++checked;
        if (ask) claim = after.handled;
        if (m.caps) {
          // 关掉 Caps，下一个用例从干净的中英状态开始。
          KeyFlow restore;
          restore.OnSnapshot(after.composing, after.ascii_mode);
          protocol::SnapshotResponse off;
          if (!h.PressCaps(false, restore, off)) {
            h.Stop();
            return 2;
          }
        }
        if (dump) {
          std::printf("DUMP\t%s\t%s\t%s\tclaim=%d%s\thandled=%d\tcommit=%s\tpreedit=%s\n", StateName(st), m.name,
                      k.name, claim ? 1 : 0, ask ? "(ask)" : "", after.handled ? 1 : 0,
                      after.commit_text.c_str(), after.preedit.c_str());
        }
        // 服务的组合键规则。引擎自己绑了这个键时（随包配置的 Ctrl+X 隐藏候选）规则不适用：
        // 引擎处理了，且不是撤销，就按普通键核对。
        const ServerRule rule = ServerRuleFor(st, m.name, k.name);
        if (rule == ServerRule::kEat || (rule == ServerRule::kPass && !after.handled)) {
          ++ruled;
          const bool want_handled = rule == ServerRule::kEat;
          if (after.handled != want_handled || after.composing || !after.preedit.empty() ||
              !after.commit_text.empty() || !after.candidates.empty()) {
            ++failures;
            std::printf("违约    %-8s %-10s %-9s 应结束组字并%s：handled=%d composing=%d commit=\"%s\" preedit=\"%s\"\n",
                        StateName(st), m.name, k.name, want_handled ? "吞键" : "交给应用", after.handled ? 1 : 0,
                        after.composing ? 1 : 0, after.commit_text.c_str(), after.preedit.c_str());
          }
          continue;
        }
        // Rime 拒绝了这个键，却改了状态：宿主还会再处理一次这个键。
        const bool side_effect = !after.handled &&
                                 (!after.commit_text.empty() ||
                                  after.composing != before.composing ||
                                  after.preedit != before.preedit);
        const bool ok = claim == after.handled && !side_effect;
        // 随包配置下，空闲时 Ctrl+A/C/V 等应用快捷键必须交给应用（Rime 不处理）。用户配置可能有意
        // 改绑，那时不核对。
        if (bundled && ask && (st == State::kIdleZh || st == State::kIdleEn) &&
            std::string(m.name) == "Ctrl" && IsAppShortcut(k.name) && after.handled) {
          ++failures;
          std::printf("违约    %-8s %-10s %-9s 空闲时应用快捷键被 Rime 吞掉\n", StateName(st), m.name,
                      k.name);
          continue;
        }
        const KnownGap* gap = FindKnown(st, m.name, k.name);
        if (ok) {
          if (gap != nullptr && gap->key != nullptr) {
            ++healed;
            std::printf("已一致  %s %s %s（已知清单里的条目可以删了）\n", StateName(st), m.name, k.name);
          }
          continue;
        }
        const char* kind = side_effect        ? "拒绝但有副作用"
                           : claim            ? "预测吞键、实际拒绝（宿主可能丢键）"
                                              : "预测放行、实际会处理（功能失效）";
        if (gap != nullptr) {
          ++known;
          std::printf("已知    %-8s %-10s %-9s %s  [%s/%s]\n", StateName(st), m.name, k.name, kind,
                      gap->scope, gap->kind);
        } else {
          ++failures;
          std::printf("违约    %-8s %-10s %-9s %s  commit=\"%s\" preedit=\"%s\"->\"%s\"\n",
                      StateName(st), m.name, k.name, kind, after.commit_text.c_str(),
                      before.preedit.c_str(), after.preedit.c_str());
        }
      }
    }
  }
  failures += h.CheckEnglish(argv[3]);
  h.Stop();
  std::printf("\n检查 %d 个组合：违约 %d，已知 %d，已知清单中已一致 %d，按服务规则核对 %d\n", checked, failures,
              known, healed, ruled);
  if (bundled && ruled == 0) {
    ++failures;
    std::printf("违约    没有一个组合走到服务规则\n");
  }
  if (known > 0) {
    std::printf("已知不一致（技术债务，未解决）：\n");
    for (const auto& g : kKnownGaps) {
      std::printf("  [%s/%s] %s %s %s：%s\n", g.scope, g.kind, StateName(g.state),
                  g.mods ? g.mods : "*", g.key ? g.key : "*", g.why);
    }
  }
  return failures == 0 && healed == 0 ? 0 : 1;
}
