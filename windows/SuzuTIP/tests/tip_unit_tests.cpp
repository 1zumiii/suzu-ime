#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <suzu/win/protocol/frame.h>
#include <suzu/win/protocol/messages.h>
#include <suzu/win/transport/pipe_server.h>

#include <suzu/win/tip/host_adapter.h>
#include "core_store.h"
#include "ctrl_tap.h"
#include "cursor_swap.h"
#include "ipc_session_client.h"
#include "key_flow.h"
#include "key_lag.h"
#include "key_translator.h"
#include "preedit_caret.h"
#include "voice_hold.h"

namespace {

using namespace suzu::win::tip;

int g_failures = 0;

void Expect(bool cond, const char* expr, int line) {
  if (!cond) {
    std::cerr << "FAIL line " << line << ": " << expr << "\n";
    ++g_failures;
  }
}

#define EXPECT(expr) Expect((expr), #expr, __LINE__)

// 核心按 UTF-16 码元给光标：“没you”里光标在 y 后时为 2，不能当 UTF-8 字节去截（会落在“没”之前）
void TestPreeditCaretIsUtf16() {
  EXPECT(PreeditCaretPos(2, 4) == 2);
  EXPECT(PreeditCaretPos(4, 4) == 4);
  EXPECT(PreeditCaretPos(9, 4) == 4);
  EXPECT(PreeditCaretPos(-1, 4) == 4);
  EXPECT(PreeditCaretPos(0, 0) == 0);
}

void TestKeyTranslator() {
  // Lowercase 'a'
  {
    TranslatedKey k = TranslateVirtualKey(KeyStateInput{'A', false, false, false, false, false});
    EXPECT(k.valid && k.keycode == 'a' && k.modifiers == 0);
  }
  // Uppercase 'A' with Shift
  {
    TranslatedKey k = TranslateVirtualKey(KeyStateInput{'A', true, false, false, false, false});
    EXPECT(k.valid && k.keycode == 'A' && (k.modifiers & kRimeShiftMask) != 0);
  }
  // Shift + '1' -> '!'
  {
    TranslatedKey k = TranslateVirtualKey(KeyStateInput{'1', true, false, false, false, false});
    EXPECT(k.valid && k.keycode == '!');
  }
  // Return / BackSpace / Escape / Space / Arrows / PageUp / PageDown
  EXPECT(TranslateVirtualKey(KeyStateInput{VK_RETURN}).keycode == 0xFF0D);
  EXPECT(TranslateVirtualKey(KeyStateInput{VK_BACK}).keycode == 0xFF08);
  EXPECT(TranslateVirtualKey(KeyStateInput{VK_ESCAPE}).keycode == 0xFF1B);
  EXPECT(TranslateVirtualKey(KeyStateInput{VK_SPACE}).keycode == 0x0020);
  EXPECT(TranslateVirtualKey(KeyStateInput{VK_PRIOR}).keycode == 0xFF55);
  EXPECT(TranslateVirtualKey(KeyStateInput{VK_NEXT}).keycode == 0xFF56);
  EXPECT(TranslateVirtualKey(KeyStateInput{VK_LEFT}).keycode == 0xFF51);
  EXPECT(TranslateVirtualKey(KeyStateInput{VK_RIGHT}).keycode == 0xFF53);

  // Release mask on key_up
  {
    TranslatedKey k = TranslateVirtualKey(KeyStateInput{'A', false, false, false, false, true});
    EXPECT(k.valid && (k.modifiers & kRimeReleaseMask) != 0);
  }
}


KeyStateInput Key(uint32_t vk, bool shift = false, bool ctrl = false) {
  KeyStateInput k;
  k.vk = vk;
  k.shift = shift;
  k.ctrl = ctrl;
  return k;
}

// OnTestKeyDown must be a pure question: asking twice gives the same answer
// and the policy only depends on mirrored Rime state.
void TestKeyFlowTestIsPure() {
  KeyFlow flow;
  const KeyStateInput a = Key('A');
  const TranslatedKey ta = TranslateVirtualKey(a);
  EXPECT(flow.TestKeyDown(a, ta));
  EXPECT(flow.TestKeyDown(a, ta));  // repeated test, same answer
  EXPECT(!flow.composing());

  // Not composing: Space/Return/BackSpace belong to the application.
  EXPECT(!flow.TestKeyDown(Key(VK_SPACE), TranslateVirtualKey(Key(VK_SPACE))));
  EXPECT(!flow.TestKeyDown(Key(VK_RETURN), TranslateVirtualKey(Key(VK_RETURN))));
  EXPECT(!flow.TestKeyDown(Key(VK_BACK), TranslateVirtualKey(Key(VK_BACK))));
  // Not composing: main-row digits belong to the application (issue #3),
  // but while composing they select candidates.
  EXPECT(!flow.TestKeyDown(Key('1'), TranslateVirtualKey(Key('1'))));
  EXPECT(!flow.TestKeyDown(Key('0'), TranslateVirtualKey(Key('0'))));
  EXPECT(flow.TestKeyDown(Key('1', true), TranslateVirtualKey(Key('1', true))));  // '!' stays ours
  // Ctrl shortcuts pass through when not composing.
  EXPECT(!flow.TestKeyDown(Key('C', false, true), TranslateVirtualKey(Key('C', false, true))));
  // Caps Lock on, not composing: Rime rejects letters and punctuation, so the
  // test must not claim them (issue #3 follow-up).
  {
    KeyStateInput caps_a = Key('A');
    caps_a.caps_lock = true;
    EXPECT(!flow.TestKeyDown(caps_a, TranslateVirtualKey(caps_a)));
    KeyStateInput caps_comma = Key(VK_OEM_COMMA);
    caps_comma.caps_lock = true;
    EXPECT(!flow.TestKeyDown(caps_comma, TranslateVirtualKey(caps_comma)));
    KeyStateInput caps_shift_a = Key('A', true);
    caps_shift_a.caps_lock = true;
    EXPECT(!flow.TestKeyDown(caps_shift_a, TranslateVirtualKey(caps_shift_a)));
  }

  // Composing: editing keys are ours.
  flow.OnSnapshot(true, false);
  {
    // Caps still on while composing (the Caps press was missed): the policy stays
    // "claim"; TextService resyncs first (NeedsCapsResync) so this is not reached
    // in practice.
    KeyStateInput caps_space = Key(VK_SPACE);
    caps_space.caps_lock = true;
    EXPECT(flow.TestKeyDown(caps_space, TranslateVirtualKey(caps_space)));
  }
  EXPECT(flow.TestKeyDown(Key(VK_SPACE), TranslateVirtualKey(Key(VK_SPACE))));
  EXPECT(flow.TestKeyDown(Key(VK_BACK), TranslateVirtualKey(Key(VK_BACK))));
  EXPECT(flow.TestKeyDown(Key('1'), TranslateVirtualKey(Key('1'))));  // candidate select

  // Ascii mode, not composing: letters go straight to the application.
  flow.OnSnapshot(false, true);
  EXPECT(!flow.TestKeyDown(a, ta));
}

void TestKeyFlowModifiersAreNeverEaten() {
  KeyFlow flow;
  for (uint32_t vk : {static_cast<uint32_t>(VK_SHIFT), static_cast<uint32_t>(VK_CONTROL),
                      static_cast<uint32_t>(VK_MENU), static_cast<uint32_t>(VK_LWIN),
                      static_cast<uint32_t>(VK_CAPITAL)}) {
    EXPECT(!flow.TestKeyDown(Key(vk), TranslateVirtualKey(Key(vk))));
  }
  flow.OnSnapshot(true, false);
  EXPECT(!flow.TestKeyDown(Key(VK_SHIFT, true), TranslateVirtualKey(Key(VK_SHIFT, true))));
}

// Caps Lock 按下发给 Rime：先到先处理、判重、忽略自动重复与注入的还原键、松开跟随按下。
void TestKeyFlowCapsDown() {
  using CD = KeyFlow::CapsDown;
  KeyStateInput caps = Key(VK_CAPITAL);
  caps.caps_lock = true;  // 回调时系统状态已翻转
  const TranslatedKey tc = TranslateVirtualKey(caps);
  EXPECT(tc.valid && tc.keycode == 0xFFE5);
  // Rime 要按下之前的状态：Lock 位取反。
  EXPECT((KeyFlow::CapsPressModifiers(caps) & kRimeLockMask) == 0);
  KeyStateInput caps_off = Key(VK_CAPITAL);
  EXPECT((KeyFlow::CapsPressModifiers(caps_off) & kRimeLockMask) != 0);

  KeyFlow flow;
  EXPECT(flow.OnCapsDown(false, 100, 10000) == CD::kSend);
  flow.SetCapsEaten(false);
  // 同一次按下的第二个回调（OnTestKeyDown 之后的 OnKeyDown，或 Word 的多次测试）。
  EXPECT(flow.OnCapsDown(false, 100, 10005) == CD::kDone);
  EXPECT(!flow.caps_eaten());
  EXPECT(!flow.OnCapsUp(10100));
  // 下一次按下（时间不同）重新发给 Rime；Rime 吞了就记下来，松开也吞。
  EXPECT(flow.OnCapsDown(false, 400, 10400) == CD::kSend);
  flow.SetCapsEaten(true);
  EXPECT(flow.OnCapsDown(false, 400, 10401) == CD::kDone && flow.caps_eaten());
  EXPECT(flow.OnCapsDown(true, 450, 10450) == CD::kDone);  // 自动重复跟随
  EXPECT(flow.OnCapsUp(10600));
  // 没处理过的自动重复（TIP 刚启用时按着 Caps）：不发。
  KeyFlow fresh;
  EXPECT(fresh.OnCapsDown(true, 1, 10) == CD::kPass);
  // 注入的还原按键回到本 TIP：一小段时间内的按下与松开都放过。
  flow.ArmCapsInjectGuard(20000);
  EXPECT(flow.OnCapsDown(false, 900, 20010) == CD::kPass);
  EXPECT(!flow.OnCapsUp(20020));
  EXPECT(flow.OnCapsDown(false, 5000, 21000) == CD::kSend);  // 过了保护期
  // 焦点切换清掉判重状态。
  flow.Reset();
  EXPECT(!flow.caps_eaten());
}

// 漏掉 Caps 按下：Caps 开着而 Rime 仍在中文组字，补发一次，每次真实 Caps 事件后最多一次。
void TestKeyFlowCapsResync() {
  KeyStateInput a = Key('A');
  a.caps_lock = true;
  KeyFlow flow;
  EXPECT(!flow.NeedsCapsResync(a));  // 没在组字
  flow.OnSnapshot(true, false);
  EXPECT(flow.NeedsCapsResync(a));
  KeyStateInput no_caps = Key('A');
  EXPECT(!flow.NeedsCapsResync(no_caps));  // 大写没开
  flow.MarkCapsResynced();
  EXPECT(!flow.NeedsCapsResync(a));  // 配置里 Caps 不切换时不反复发
  // 真实的 Caps 事件重新武装。
  KeyStateInput caps = Key(VK_CAPITAL);
  caps.caps_lock = true;
  EXPECT(flow.OnCapsDown(false, 1, 10) == KeyFlow::CapsDown::kSend);
  EXPECT(flow.NeedsCapsResync(a));
  // 已经是英文：不用补发。
  flow.OnSnapshot(true, true);
  EXPECT(!flow.NeedsCapsResync(a));
}

void TestKeyFlowShiftTap() {
  using SU = KeyFlow::ShiftUp;
  KeyFlow flow;
  KeyStateInput shift_down = Key(VK_SHIFT, true);
  KeyStateInput shift_up = Key(VK_SHIFT);
  shift_up.key_up = true;
  uint32_t t = 1000;
  uint64_t now = 50000;

  // Lone tap: the first key-up callback toggles; the second callback for the
  // same release (OnTestKeyUp then OnKeyUp) reports the stored result.
  flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
  flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));  // auto-repeat
  EXPECT(flow.OnKeyUp(shift_up, t, now) == SU::kToggle);
  flow.SetShiftUpEaten(true);
  EXPECT(flow.OnKeyUp(shift_up, t, now) == SU::kDone);
  EXPECT(flow.shift_up_eaten());

  // Console hosts: the Shift press never reached the TIP and only
  // OnTestKeyUp arrives, once per release. Every release still toggles.
  // 普通程序里没有按下就不算：那是别的工具补发的松开。
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kDone);
  flow.SetConsoleHost(true);
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kToggle);
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kToggle);
  // Same message time much later is a new release, not a duplicate.
  EXPECT(flow.OnKeyUp(shift_up, t, now + 5000) == SU::kToggle);

  // Shift used as a chord (Shift+A): no toggle on release.
  flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
  const KeyStateInput upper = Key('A', true);
  flow.TestKeyDown(upper, TranslateVirtualKey(upper));
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kDone);
  EXPECT(!flow.shift_up_eaten());
  // ...and the next lone tap works again.
  flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kToggle);

  // Chord when the host never showed us the Shift press: the letter arrives
  // with Shift held.
  flow.TestKeyDown(upper, TranslateVirtualKey(upper));
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kDone);

  // Ctrl+Shift / Win+Shift are not taps either.
  flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
  KeyStateInput ctrl_shift_up = shift_up;
  ctrl_shift_up.ctrl = true;
  EXPECT(flow.OnKeyUp(ctrl_shift_up, ++t, ++now) == SU::kDone);
  KeyStateInput win_down = Key(VK_LWIN, true);
  flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
  flow.TestKeyDown(win_down, TranslateVirtualKey(win_down));
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kDone);

  // Both Shift keys held, one released: chord.
  KeyStateInput rshift_down = Key(VK_RSHIFT, true);
  flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
  flow.TestKeyDown(rshift_down, TranslateVirtualKey(rshift_down));
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kDone);

  // Focus moved while Shift was held: that release is not a tap.
  flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
  flow.Reset(/*shift_held=*/true);
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kDone);
  // Focus moved with Shift up: the next tap works.
  flow.Reset(/*shift_held=*/false);
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now) == SU::kToggle);

  // 按着 Shift 用过鼠标，或按得太久，松开都不切换；下一次单按照常。
  const auto press = [&] {
    flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
    flow.OnShiftPressed(now);
  };
  press();
  EXPECT(flow.OnKeyUp(shift_up, ++t, now += 100, /*mouse_used=*/true) == SU::kDone);
  press();
  EXPECT(flow.OnKeyUp(shift_up, ++t, now += 100) == SU::kToggle);
  press();
  EXPECT(flow.OnKeyUp(shift_up, ++t, now += KeyFlow::kShiftTapMs + 1) == SU::kDone);
  // 没看到按下（控制台）时不看鼠标：那可能是很早以前的点击。
  EXPECT(!flow.shift_press_seen());
  EXPECT(flow.OnKeyUp(shift_up, ++t, ++now, /*mouse_used=*/true) == SU::kToggle);

  // Non-Shift key ups always pass.
  KeyStateInput a_up = Key('A');
  a_up.key_up = true;
  EXPECT(flow.OnKeyUp(a_up, ++t, ++now) == SU::kPass);
}

// 切换键设成单独的 Ctrl：短按才算，组合键、鼠标、滚轮、长按与 AltGr 都不算
void TestCtrlTap() {
  CtrlTap tap;
  uint64_t now = 50000;
  KeyStateInput down = Key(VK_CONTROL);
  down.ctrl = true;
  KeyStateInput up = Key(VK_CONTROL);
  up.key_up = true;
  const auto press = [&] { return tap.OnKeyDown(down, false, now); };
  const auto release = [&](uint64_t held, bool other = false) { return tap.OnKeyUp(up, now += held, other); };

  EXPECT(press() && !press());                      // 同一次按下的两个回调
  EXPECT(!tap.OnKeyDown(down, true, now + 30));      // 自动重复
  EXPECT(release(100) && !release(0));               // 先到的回调算，后到的不算
  EXPECT(!release(100));                             // 没看到按下

  KeyStateInput c = Key('C');
  c.ctrl = true;
  press();
  tap.OnKeyDown(c, false, now);
  EXPECT(!release(100));                             // Ctrl+C
  press();
  EXPECT(!release(100, /*other=*/true));             // Ctrl+点击、Ctrl+滚轮
  press();
  EXPECT(!release(CtrlTap::kTapMs + 1));             // 长按
  press();
  EXPECT(release(100));                              // 之后照常

  // AltGr：左 Ctrl 先按下，右 Alt 跟着；松开时 Ctrl 在前，Alt 还按着
  KeyStateInput alt = Key(VK_MENU);
  alt.ctrl = alt.alt = true;
  press();
  tap.OnKeyDown(alt, false, now);
  EXPECT(!release(50));
  press();                                           // 宿主没送来右 Alt 的按下
  KeyStateInput up_alt = up;
  up_alt.alt = true;
  EXPECT(!tap.OnKeyUp(up_alt, now += 50, false));

  // 已按着 Shift 再按 Ctrl，或按着 Ctrl 再按 Shift
  KeyStateInput with_shift = down;
  with_shift.shift = true;
  tap.OnKeyDown(with_shift, false, now);
  EXPECT(!release(50));
  press();
  tap.OnKeyDown(Key(VK_SHIFT, true), false, now);
  EXPECT(!release(50));

  // 上一个字母键在按下 Ctrl 之后才松开：仍算单按
  KeyStateInput a_up = Key('A');
  a_up.key_up = true;
  press();
  EXPECT(!tap.OnKeyUp(a_up, now, false) && tap.pending() && release(50));

  // 按着时换了焦点；换到新焦点后只看到自动重复
  press();
  tap.Reset();
  EXPECT(!tap.OnKeyDown(down, true, now) && !release(50));
}

// Ctrl/Alt 组合键（issue #8）：不在 TIP 里猜 key_binder 绑了什么，先到的回调发给
// Rime，按结果吞或放行；同一次按下的后一个回调只报告结果，不再发。
void TestCoreConfig() {
  EXPECT(IsCoreFileName(L"SuzuTipCore-0123456789ab.dll"));
  for (const wchar_t* bad : {L"", L"SuzuTipCore-0123456789AB.dll", L"SuzuTipCore-0123456789a.dll", L"SuzuTipCore-0123456789abc.dll",
                             L"..\\SuzuTipCore-0123456789ab.dll", L"SuzuTipCore-..\\..\\evil.dll", L"SuzuTipCore-0123456789ab.exe"}) {
    EXPECT(!IsCoreFileName(bad));
  }
  const CoreConfig c = ParseCoreConfig(
      "current=SuzuTipCore-0123456789ab.dll\r\nprevious=SuzuTipCore-ba9876543210.dll\r\nfuture=1\r\nhot_switch=1\r\n");
  EXPECT(c.current == L"SuzuTipCore-0123456789ab.dll" && c.previous == L"SuzuTipCore-ba9876543210.dll" && c.hot_switch);
  const CoreConfig d = ParseCoreConfig("current=C:\\evil.dll\nhot_switch=0");
  EXPECT(d.current.empty() && d.previous.empty() && !d.hot_switch);
  EXPECT(ParseCoreConfig("").current.empty());
}

void TestKeyFlowRefusedChord() {
  using RC = KeyFlow::RefusedChord;
  for (const uint32_t vk : {uint32_t{'A'}, uint32_t{'V'}, uint32_t{'X'}, uint32_t{'Y'}, uint32_t{VK_HOME}, uint32_t{VK_END}}) {
    EXPECT(KeyFlow::OnRefusedChord(Key(vk, false, true)) == RC::kCancelThenPass);
    EXPECT(KeyFlow::OnRefusedChord(Key(vk)) == RC::kKeep);
  }
  EXPECT(KeyFlow::OnRefusedChord(Key('Z', false, true)) == RC::kCancelOnly);
  EXPECT(KeyFlow::OnRefusedChord(Key('Z', true, true)) == RC::kCancelThenPass);  // 重做
  EXPECT(KeyFlow::OnRefusedChord(Key('C', false, true)) == RC::kKeep);
  EXPECT(KeyFlow::OnRefusedChord(Key('S', false, true)) == RC::kKeep);
  KeyStateInput altgr_a = Key('A', false, true);
  altgr_a.alt = true;
  EXPECT(KeyFlow::OnRefusedChord(altgr_a) == RC::kKeep);
}

void TestKeyFlowChord() {
  using CD = KeyFlow::ChordDown;
  // Ctrl+Shift+3 在美式布局下是 '#' 加 Shift|Control，对应 key_binder 的 Control+Shift+numbersign。
  const KeyStateInput ctrl_shift_3 = Key('3', true, true);
  const TranslatedKey t3 = TranslateVirtualKey(ctrl_shift_3);
  EXPECT(t3.valid && t3.keycode == '#');
  EXPECT(t3.modifiers == (kRimeShiftMask | kRimeControlMask));
  const KeyStateInput ctrl_shift_4 = Key('4', true, true);
  EXPECT(TranslateVirtualKey(ctrl_shift_4).keycode == '$');
  const KeyStateInput ctrl_grave = Key(VK_OEM_3, false, true);
  const TranslatedKey tg = TranslateVirtualKey(ctrl_grave);
  EXPECT(tg.valid && tg.keycode == '`' && tg.modifiers == kRimeControlMask);

  for (bool ascii : {false, true}) {
    KeyFlow flow;
    flow.OnSnapshot(false, ascii);
    // 纯预测仍不声明吞掉：是否吞由 Rime 的实际结果决定。
    EXPECT(!flow.TestKeyDown(ctrl_shift_3, t3));
    EXPECT(flow.IsChord(ctrl_shift_3, t3));
    EXPECT(flow.IsChord(ctrl_grave, tg));
    const KeyStateInput ctrl_c = Key('C', false, true);
    EXPECT(flow.IsChord(ctrl_c, TranslateVirtualKey(ctrl_c)));

    // OnTestKeyDown 先到：发给 Rime；Rime 处理了（切换中英标点）。
    EXPECT(flow.OnChordDown(ctrl_shift_3, t3, 100, 10000) == CD::kSend);
    flow.SetChordEaten(true, true);
    // 同一次按下的 OnKeyDown（或 Word 的重复测试）只报告结果。
    EXPECT(flow.OnChordDown(ctrl_shift_3, t3, 100, 10002) == CD::kDone);
    EXPECT(flow.chord_eaten());
    // Ctrl+` 打开方案选单后进入组字：同一次按下的后一个回调仍按判重报告，不当成组字中的键再发。
    EXPECT(flow.OnChordDown(ctrl_grave, tg, 200, 10200) == CD::kSend);
    flow.SetChordEaten(true, true);
    flow.OnSnapshot(true, ascii);
    EXPECT(flow.OnChordDown(ctrl_grave, tg, 200, 10201) == CD::kDone);
    EXPECT(flow.chord_eaten());
    // 组字中同样先问 Rime，不预先声明吞掉。
    EXPECT(flow.OnChordDown(ctrl_grave, tg, 300, 10300) == CD::kSend);
    flow.OnSnapshot(false, ascii);

    // Ctrl+C：Rime 拒绝，交给应用；后一个回调也不吞。
    EXPECT(flow.OnChordDown(ctrl_c, TranslateVirtualKey(ctrl_c), 400, 10400) == CD::kSend);
    flow.SetChordEaten(false, true);
    EXPECT(flow.OnChordDown(ctrl_c, TranslateVirtualKey(ctrl_c), 400, 10401) == CD::kDone);
    EXPECT(!flow.chord_eaten());
    // 下一次按下（自动重复或再按一次，消息时间不同）重新问 Rime。
    EXPECT(flow.OnChordDown(ctrl_c, TranslateVirtualKey(ctrl_c), 430, 10430) == CD::kSend);
    // 同一个消息时间但过了很久：是新的按下，不是重复回调。
    flow.SetChordEaten(true, true);
    EXPECT(flow.OnChordDown(ctrl_c, TranslateVirtualKey(ctrl_c), 430, 20000) == CD::kSend);

    // 不属于这条路的键：不带 Ctrl/Alt 的数字与字母（issue #3）、Win 组合、修饰键本身。
    EXPECT(flow.OnChordDown(Key('1'), TranslateVirtualKey(Key('1')), 500, 10500) == CD::kNone);
    EXPECT(!flow.TestKeyDown(Key('1'), TranslateVirtualKey(Key('1'))));
    KeyStateInput caps_a = Key('A');
    caps_a.caps_lock = true;
    EXPECT(flow.OnChordDown(caps_a, TranslateVirtualKey(caps_a), 501, 10501) == CD::kNone);
    KeyStateInput win_ctrl_d = Key('D', false, true);
    win_ctrl_d.win = true;
    EXPECT(flow.OnChordDown(win_ctrl_d, TranslateVirtualKey(win_ctrl_d), 502, 10502) == CD::kNone);
    const KeyStateInput ctrl_only = Key(VK_CONTROL, false, true);
    EXPECT(flow.OnChordDown(ctrl_only, TranslateVirtualKey(ctrl_only), 503, 10503) == CD::kNone);
    // F1～F12 不带修饰键也发：开关键可以改成 F 键（ime-177）
    const KeyStateInput f4 = Key(VK_F4);
    const TranslatedKey tf4 = TranslateVirtualKey(f4);
    EXPECT(tf4.valid && tf4.keycode == 0xFFC1 && tf4.modifiers == 0);
    EXPECT(flow.IsChord(f4, tf4));
    EXPECT(flow.OnChordDown(f4, tf4, 504, 10504) == CD::kSend);
    KeyStateInput ctrl_f5 = Key(VK_F5, false, true);
    EXPECT(TranslateVirtualKey(ctrl_f5).keycode == 0xFFC2);
    EXPECT(flow.OnChordDown(ctrl_f5, TranslateVirtualKey(ctrl_f5), 504, 10506) == CD::kSend);
    const KeyStateInput f13 = Key(VK_F13);  // TIP 不认识的键不发
    EXPECT(flow.OnChordDown(f13, TranslateVirtualKey(f13), 504, 10507) == CD::kNone);
    KeyStateInput alt_x = Key('X');
    alt_x.alt = true;
    EXPECT(flow.OnChordDown(alt_x, TranslateVirtualKey(alt_x), 505, 10505) == CD::kSend);

    // Ctrl+退格送到核心又归应用时，核心已撤回过学习，两个回调都不能再报；没送到才由前端报。
    const KeyStateInput ctrl_back = Key(VK_BACK, false, true);
    const TranslatedKey tb = TranslateVirtualKey(ctrl_back);
    EXPECT(flow.OnChordDown(ctrl_back, tb, 510, 10510) == CD::kSend);
    EXPECT(!flow.chord_counted());
    flow.SetChordEaten(false, true);
    EXPECT(flow.OnChordDown(ctrl_back, tb, 510, 10511) == CD::kDone);
    EXPECT(flow.chord_counted());
    EXPECT(flow.OnChordDown(ctrl_back, tb, 540, 10540) == CD::kSend);
    flow.SetChordEaten(false, false);
    EXPECT(!flow.chord_counted());

    // 发给 Rime 的组合键按着 Shift：之后的 Shift 松开不算单按，不切换中英。
    KeyFlow shift_flow;
    shift_flow.OnSnapshot(false, ascii);
    const KeyStateInput shift_down = Key(VK_SHIFT, true);
    shift_flow.TestKeyDown(shift_down, TranslateVirtualKey(shift_down));
    EXPECT(shift_flow.OnChordDown(ctrl_shift_3, t3, 600, 10600) == CD::kSend);
    KeyStateInput shift_up = Key(VK_SHIFT);
    shift_up.key_up = true;
    EXPECT(shift_flow.OnKeyUp(shift_up, 601, 10601) == KeyFlow::ShiftUp::kDone);

    // 焦点切换清掉判重状态。
    flow.Reset();
    EXPECT(!flow.chord_eaten());
    EXPECT(flow.OnChordDown(ctrl_c, TranslateVirtualKey(ctrl_c), 430, 20000) == CD::kSend);
  }
}

void TestKeyFlowCompositionTerminated() {
  KeyFlow flow;
  // Not composing: nothing to clear.
  flow.OnCompositionTerminated();
  EXPECT(!flow.TakeClearPending());

  flow.OnSnapshot(true, false);
  flow.OnCompositionTerminated();
  EXPECT(!flow.composing());
  EXPECT(flow.TakeClearPending());
  EXPECT(!flow.TakeClearPending());  // only once

  // Focus change forgets the pending clear (the session is re-activated).
  flow.OnSnapshot(true, false);
  flow.OnCompositionTerminated();
  flow.Reset();
  EXPECT(!flow.TakeClearPending());
}

void TestLayoutTranslationFallback() {
  // Ctrl combos and editing keys never use the layout path.
  const TranslatedKey ctrl_c =
      TranslateVirtualKeyWithLayout(Key('C', false, true), 0x2E, nullptr);
  EXPECT(ctrl_c.valid && ctrl_c.keycode == 'c' &&
         (ctrl_c.modifiers & kRimeControlMask) != 0);
  const TranslatedKey ret = TranslateVirtualKeyWithLayout(Key(VK_RETURN), 0x1C, nullptr);
  EXPECT(ret.valid && ret.keycode == 0xFF0D);
}

// Fake input server: answers Hello and CreateSession, then replies to each
// ProcessKey according to the scripted mode.
enum class FakeKeyMode { kNotReady, kSnapshot, kStall };

struct FakeServer {
  std::wstring pipe;
  std::atomic<int> key_mode{static_cast<int>(FakeKeyMode::kSnapshot)};
  std::atomic<int> connections{0};
  std::atomic<bool> activate_ascii{false};   // 新会话 Activate 回报的中英文状态
  std::atomic<bool> english_prefs{false};      // 快照带上两个英文状态开关
  std::atomic<int> command_error{0};          // 非 0 时 Command 回这个错误码
  std::atomic<int> menu_delay_ms{0};          // >0 时延迟回复菜单请求（模拟队列超时）
  std::atomic<uint64_t> caps{suzu::win::protocol::kCapPing | suzu::win::protocol::kCapInputSession};
  std::mutex log_mu;
  std::vector<std::string> log;               // 按到达顺序记 cmd:<arg>、ctx:<text>、key

  void Log(std::string e) {
    std::lock_guard<std::mutex> lock(log_mu);
    log.push_back(std::move(e));
  }
  std::vector<std::string> TakeLog() {
    std::lock_guard<std::mutex> lock(log_mu);
    std::vector<std::string> out;
    out.swap(log);
    return out;
  }
  suzu::win::transport::PipeServer server{4};
  std::thread thread;
  bool started_ok = false;

  explicit FakeServer(std::wstring name) : pipe(std::move(name)) {
    auto prom = std::make_shared<std::promise<bool>>();
    auto fut = prom->get_future();
    auto signaled = std::make_shared<std::atomic<bool>>(false);
    thread = std::thread([this, prom, signaled]() {
      server.Run(
          pipe,
          [this](suzu::win::transport::PipeConnection& conn) { Serve(conn); },
          [prom, signaled]() {
            if (!signaled->exchange(true)) prom->set_value(true);
          });
      if (!signaled->exchange(true)) prom->set_value(false);
    });
    if (fut.wait_for(std::chrono::seconds(3)) == std::future_status::ready) {
      started_ok = fut.get();
    }
  }

  ~FakeServer() {
    server.RequestStop();
    if (thread.joinable()) thread.join();
  }

  void Serve(suzu::win::transport::PipeConnection& conn) {
    using namespace suzu::win::protocol;
    ++connections;
    for (;;) {
      Frame f;
      if (conn.RecvFrame(f, INFINITE) != suzu::win::transport::TransportStatus::kOk) return;
      std::vector<uint8_t> out;
      const auto type = static_cast<MessageType>(f.header.message_type);
      if (type == MessageType::kHelloRequest) {
        HelloResponse r;
        r.negotiated_minor = kProtocolMinorV1;
        HelloRequest hello;
        if (DecodeHelloRequest(f.payload, hello) != ErrorCode::kOk) return;
        r.capabilities = caps.load() & hello.capabilities;
        r.server_instance_id = "fake";
        EncodeHelloResponse(r, out);
        conn.SendFrame(static_cast<uint16_t>(MessageType::kHelloResponse), f.header.request_id, out, 1000);
      } else if (type == MessageType::kGetInputMenuStateRequest) {
        GetInputMenuStateRequest req;
        if (DecodeGetInputMenuStateRequest(f.payload, req) != ErrorCode::kOk) {
          Log("bad menu state req");
          ErrorResponse err{ErrorCode::kMalformedPayload, "bad"};
          EncodeErrorResponse(err, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse), f.header.request_id, out, 1000);
        } else if (req.session_id != 7) {
          Log("menu state wrong sid");
          ErrorResponse err{ErrorCode::kSessionNotFound, "wrong sid"};
          EncodeErrorResponse(err, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse), f.header.request_id, out, 1000);
        } else {
          Log("menu_state");
          const int delay = menu_delay_ms.load();
          if (delay > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay));
          InputMenuStateResponse resp;
          resp.has_session = true;
          resp.ascii_mode = activate_ascii.load();
          resp.traditionalization = false;
          resp.ascii_punct = true;
          resp.ai_state = InputMenuAiState::kReady;
          resp.allowed_actions = kMenuAllowInputOptions | kMenuAllowAiControl | kMenuAllowOpenSettings;
          EncodeInputMenuStateResponse(resp, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kInputMenuStateResponse), f.header.request_id, out, 1000);
        }
      } else if (type == MessageType::kExecuteInputMenuCommandRequest) {
        ExecuteInputMenuCommandRequest req;
        if (DecodeExecuteInputMenuCommandRequest(f.payload, req) != ErrorCode::kOk) {
          Log("bad menu cmd req");
          ErrorResponse err{ErrorCode::kMalformedPayload, "bad"};
          EncodeErrorResponse(err, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse), f.header.request_id, out, 1000);
        } else if (req.session_id != 7 || !IsInputOptionMenuCommand(req.command)) {
          Log("menu cmd rejected");
          ErrorResponse err{ErrorCode::kUnauthorized, "rejected"};
          EncodeErrorResponse(err, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse), f.header.request_id, out, 1000);
        } else {
          Log("menu_cmd:" + std::to_string(static_cast<uint16_t>(req.command)));
          const int delay = menu_delay_ms.load();
          if (delay > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay));
          const bool ascii = req.command == InputMenuCommand::kSetAsciiModeOn;
          activate_ascii.store(ascii);
          ExecuteInputMenuCommandResponse resp{InputMenuExecStatus::kApplied, true, ascii, false};
          EncodeExecuteInputMenuCommandResponse(resp, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandResponse), f.header.request_id, out, 1000);
        }
      } else if (type == MessageType::kCreateSessionRequest) {
        EncodeCreateSessionResponse(CreateSessionResponse{7}, out);
        conn.SendFrame(static_cast<uint16_t>(MessageType::kCreateSessionResponse), f.header.request_id, out, 1000);
      } else if (type == MessageType::kActivateSessionRequest) {
        ActivateSessionRequest req;
        DecodeActivateSessionRequest(f.payload, req);
        SnapshotResponse s;
        s.session_id = req.session_id;
        s.focus_gen = req.focus_gen;
        s.ascii_mode = activate_ascii.load();
        s.english_focus_hint = s.english_idle_revert = s.ctrl_switch = english_prefs.load();
        EncodeSnapshotResponse(s, out);
        conn.SendFrame(static_cast<uint16_t>(MessageType::kSnapshotResponse), f.header.request_id, out, 1000);
      } else if (type == MessageType::kProcessKeyRequest) {
        ProcessKeyRequest req;
        DecodeProcessKeyRequest(f.payload, req);
        Log((req.host_edit != 0 ? "key+edit:" + std::to_string(req.host_edit) : std::string("key")) +
            (req.late_ms != 0 ? "+late:" + std::to_string(req.late_ms) : std::string()));
        const auto mode = static_cast<FakeKeyMode>(key_mode.load());
        if (mode == FakeKeyMode::kStall) {
          continue;  // never answer
        }
        if (mode == FakeKeyMode::kNotReady) {
          EncodeErrorResponse(ErrorResponse{ErrorCode::kServerNotReady, "deploying"}, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse), f.header.request_id, out, 1000);
        } else {
          SnapshotResponse s;
          s.session_id = req.session_id;
          s.focus_gen = req.focus_gen;
          s.key_seq = req.key_seq;
          s.handled = true;
          s.composing = true;
          EncodeSnapshotResponse(s, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kSnapshotResponse), f.header.request_id, out, 1000);
        }
      } else if (type == MessageType::kCommandRequest) {
        CommandRequest req;
        DecodeCommandRequest(f.payload, req);
        Log("cmd:" + std::to_string(req.arg));
        if (command_error.load() != 0) {
          EncodeErrorResponse(ErrorResponse{static_cast<ErrorCode>(command_error.load()), "busy"}, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse), f.header.request_id, out, 1000);
        } else {
          SnapshotResponse s;
          s.session_id = req.session_id;
          s.focus_gen = req.focus_gen;
          s.key_seq = req.key_seq;
          EncodeSnapshotResponse(s, out);
          conn.SendFrame(static_cast<uint16_t>(MessageType::kSnapshotResponse), f.header.request_id, out, 1000);
        }
      } else if (type == MessageType::kSetHostContextRequest) {
        SetHostContextRequest req;
        DecodeSetHostContextRequest(f.payload, req);
        Log("ctx:" + req.text_before_cursor);
        conn.SendFrame(static_cast<uint16_t>(MessageType::kAckResponse), f.header.request_id, out, 1000);
      } else if (type == MessageType::kCommitResultRequest) {
        CommitResultRequest req;
        DecodeCommitResultRequest(f.payload, req);
        Log("commit:" + std::to_string(req.commit_id) + (req.ok ? ":ok" : ":failed"));
        conn.SendFrame(static_cast<uint16_t>(MessageType::kAckResponse), f.header.request_id, out, 1000);
      } else if (type == MessageType::kDestroySessionRequest) {
        return;
      }
    }
  }
};

void TestClientServerErrorKeepsConnection() {
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".err";
  FakeServer fake(pipe);
  IpcSessionClient client(pipe);
  suzu::win::protocol::SnapshotResponse snap;

  fake.key_mode = static_cast<int>(FakeKeyMode::kNotReady);
  EXPECT(!client.ProcessKey('a', 0, snap));
  EXPECT(client.last_error() == suzu::win::protocol::ErrorCode::kServerNotReady);
  EXPECT(client.IsConnected());  // a server error is not a transport failure

  fake.key_mode = static_cast<int>(FakeKeyMode::kSnapshot);
  EXPECT(client.ProcessKey('a', 0, snap));
  EXPECT(snap.handled && snap.composing);
  EXPECT(fake.connections.load() == 1);  // no reconnect was needed
}

void TestClientKeyTimeoutIsShort() {
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".stall";
  FakeServer fake(pipe);
  IpcSessionClient client(pipe);
  suzu::win::protocol::SnapshotResponse snap;

  EXPECT(client.ProcessKey('a', 0, snap));  // connect + session
  fake.key_mode = static_cast<int>(FakeKeyMode::kStall);
  const auto t0 = std::chrono::steady_clock::now();
  EXPECT(!client.ProcessKey('b', 0, snap));
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - t0)
                      .count();
  std::cout << "stalled key returned after " << ms << " ms\n";
  EXPECT(ms < 500);                // UI thread is released quickly
  EXPECT(!client.IsConnected());   // the stream is dropped, the key never replays
}

// 服务掉线后无需按键就能重连；会话重建时取到服务端当前的中英文状态（issue ime-150）。
void TestClientRestoreWithoutKey() {
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".restore";
  FakeServer fake(pipe);
  IpcSessionClient client(pipe);
  suzu::win::protocol::SnapshotResponse snap;
  bool has = false;

  EXPECT(client.Activate("notepad.exe", false, snap));
  EXPECT(!snap.ascii_mode);
  EXPECT(!client.TakeRebuilt(snap, has));  // Activate 自己的结果不算重建

  // 连接被丢掉（按键超时），随后新会话回报英文模式。
  fake.key_mode = static_cast<int>(FakeKeyMode::kStall);
  EXPECT(!client.ProcessKey('a', 0, snap));
  EXPECT(!client.IsConnected());
  fake.activate_ascii = true;
  std::this_thread::sleep_for(std::chrono::milliseconds(300));  // 过退避

  EXPECT(client.RestoreIfLost());
  EXPECT(client.IsConnected());
  has = false;
  EXPECT(client.TakeRebuilt(snap, has));
  EXPECT(has && snap.ascii_mode && !snap.composing);
  EXPECT(!client.TakeRebuilt(snap, has));  // 只取一次
  EXPECT(fake.connections.load() == 2);
}

// 服务退出后，空闲的连接仍“像连着”：存活检测要能发现，并连上重新起来的服务。
void TestClientDetectsDeadServerWithoutKey() {
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".dead";
  auto fake = std::make_unique<FakeServer>(pipe);
  IpcSessionClient client(pipe);
  suzu::win::protocol::SnapshotResponse snap;
  bool has = false;

  EXPECT(client.Activate("notepad.exe", false, snap));
  EXPECT(client.IsConnected());
  EXPECT(!client.RestoreIfLost());  // 服务在：什么也不做

  fake.reset();                     // 服务退出
  fake = std::make_unique<FakeServer>(pipe);
  fake->activate_ascii = true;
  EXPECT(client.RestoreIfLost());   // 无需按键就发现并重连
  EXPECT(client.IsConnected());
  EXPECT(client.TakeRebuilt(snap, has) && has && snap.ascii_mode);
  EXPECT(fake->connections.load() == 1);
}

// 光标换词：结果解析与码位换算。
void TestVoiceHold() {
  using Down = VoiceHold::Down;
  const auto key = [](uint32_t vk, bool ctrl = false, bool shift = false) {
    KeyStateInput ks;
    ks.vk = vk;
    ks.ctrl = ctrl;
    ks.shift = shift;
    return ks;
  };
  VoiceHold hold;
  EXPECT(!hold.enabled() && hold.OnKeyDown(key(VK_RCONTROL, true), false) == Down::kPass);
  // 单独的修饰键，分左右
  hold.Configure(VK_RCONTROL, 0);
  EXPECT(hold.lone());
  EXPECT(hold.OnKeyDown(key(VK_RCONTROL, true), true) == Down::kPass && !hold.down());  // 按下时焦点在别处
  EXPECT(hold.OnKeyDown(key(VK_LCONTROL, true), false) == Down::kInterrupt && !hold.down());
  EXPECT(hold.OnKeyDown(key(VK_RCONTROL, true, true), false) == Down::kPass && !hold.down());
  EXPECT(hold.OnKeyDown(key(VK_RCONTROL, true), false) == Down::kArm && hold.down());
  EXPECT(hold.OnKeyDown(key(VK_RCONTROL, true), false) == Down::kPass);  // 同一次按下的第二个回调
  EXPECT(hold.OnKeyDown(key(VoiceHold::kBlankVk, true), false) == Down::kPass);
  EXPECT(hold.OnKeyDown(key('C', true), false) == Down::kInterrupt);
  hold.Release();
  // F 键和组合键
  hold.Configure(VK_F8, 0);
  EXPECT(!hold.lone() && hold.OnKeyDown(key(VK_F8, true), false) == Down::kInterrupt);
  EXPECT(hold.OnKeyDown(key(VK_F8), false) == Down::kBegin);
  EXPECT(hold.OnKeyDown(key(VK_F8), true) == Down::kSwallow);
  hold.Configure('D', MOD_CONTROL);
  EXPECT(!hold.down() && hold.OnKeyDown(key('D'), false) == Down::kInterrupt);
  EXPECT(hold.OnKeyDown(key(VK_LCONTROL, true), false) == Down::kPass);
  EXPECT(hold.OnKeyDown(key('D', true), false) == Down::kBegin);
  EXPECT(hold.OnKeyDown(key(VK_LCONTROL, true), true) == Down::kPass);
  EXPECT(hold.OnKeyDown(key('D'), true) == Down::kSwallow);  // 先松开了 Ctrl，字母仍不会打出来
}

void TestCursorSwapHelpers() {
  // 解析：坏行丢弃，无法打分的分差为 "-"。
  const auto opts = suzu::win::tip::ParseSwapLines(
      u8"0\t2\t0.35\t在试\n"
      u8"1\t3\t-\t你好\n"
      "bad line\n"
      u8"2\t2\t1.0\t你\n"   // 空范围，丢弃
      "3\t4\t1.0\t\n");     // 空词，丢弃
  EXPECT(opts.size() == 2);
  if (opts.size() == 2) {
    EXPECT(opts[0].start == 0 && opts[0].end == 2 && opts[0].scored);
    EXPECT(opts[1].start == 1 && opts[1].end == 3 && !opts[1].scored);
    EXPECT(opts[1].text == u8"你好");
  }
  EXPECT(suzu::win::tip::ParseSwapLines("").empty());

  // 码位与 UTF-16：U+20BB7 占两个单元。
  const std::wstring w = L"你\xD842\xDFB7好";
  const auto sc = suzu::win::tip::ToScalars(w);
  EXPECT(sc.size() == 3 && sc[1] == 0x20BB7);
  EXPECT(suzu::win::tip::Utf16Units(sc, 0, 3) == 4);
  EXPECT(suzu::win::tip::Utf16Units(sc, 1, 2) == 2);
  EXPECT(suzu::win::tip::ScalarsToWide(sc, 0, 3) == w);
  EXPECT(suzu::win::tip::ScalarsToWide(sc, 1, 2) == std::wstring(L"\xD842\xDFB7"));
  const std::string u8 = suzu::win::tip::ScalarsToUtf8(sc);
  EXPECT(suzu::win::tip::Utf8ToWideStr(u8) == w);
  // 孤立的代理项换成 U+FFFD，不崩。
  EXPECT(suzu::win::tip::ToScalars(std::wstring(L"\xDC00")).front() == 0xFFFD);
  EXPECT(suzu::win::tip::IsHan(0x4F60) && !suzu::win::tip::IsHan('a') && !suzu::win::tip::IsHan(0x3042));
}

// 服务没起来时一直在打字（装机、重启服务），服务一起来就要能接上，不能等拉长了的重试间隔。
void TestClientReconnectsSoonAfterServerStarts() {
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".late";
  IpcSessionClient client(pipe);
  suzu::win::protocol::SnapshotResponse snap;
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
  while (std::chrono::steady_clock::now() < until) {
    EXPECT(!client.ProcessKey('a', 0, snap));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  FakeServer fake(pipe);
  const auto t0 = std::chrono::steady_clock::now();
  long long ms = 0;
  while (!client.ProcessKey('a', 0, snap) && ms < 5000) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  }
  std::cout << "reconnected " << ms << " ms after the server started\n";
  EXPECT(ms < 600);
}

void TestClientBackoffAndFocusGeneration() {
  IpcSessionClient client(L"\\\\.\\pipe\\Suzu.NonExistent.TipUnitTest.9999");
  EXPECT(!client.IsConnected());
  const uint32_t g1 = client.focus_generation();
  const uint32_t g2 = client.AdvanceFocusGeneration();
  EXPECT(g2 == g1 + 1);

  suzu::win::protocol::SnapshotResponse snap;
  // First attempt fails cleanly and activates backoff without spawning a server.
  EXPECT(!client.ProcessKey('a', 0, snap));
  EXPECT(!client.IsConnected());
  // Immediate second attempt returns false immediately due to backoff.
  EXPECT(!client.ProcessKey('b', 0, snap));
}

}  // namespace

// 提示框定位点：有行高且落在宿主窗口内才用；否则放到窗口中央。
void TestToastAnchor() {
  using suzu::win::tip::IsUsableToastAnchor;
  using suzu::win::tip::WindowToastAnchor;
  const RECT window{0, 0, 2560, 1392};
  EXPECT(IsUsableToastAnchor(RECT{224, 197, 224, 241}, window));   // 记事本：插入点有行高
  EXPECT(IsUsableToastAnchor(RECT{235, 124, 335, 144}, window));   // conhost
  EXPECT(!IsUsableToastAnchor(RECT{2559, 1376, 2560, 1376}, window));  // WezTerm 没组字时：高度为 0
  EXPECT(!IsUsableToastAnchor(RECT{0, 0, 0, 0}, window));
  EXPECT(!IsUsableToastAnchor(RECT{3000, 100, 3000, 120}, window));  // 窗口外
  EXPECT(!IsUsableToastAnchor(RECT{100, 100, 100, 120}, RECT{0, 0, 0, 0}));  // 窗口无效
  const RECT c = WindowToastAnchor(RECT{100, 200, 900, 800});
  EXPECT(c.left == 500 && c.top == 500 && c.right == 500 && c.bottom == 500);
}

// 宿主编辑：连按退格只合成一条命令，排在按键之前（至多多一次往返）。
void TestClientHostEditNetCount() {
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".edit";
  FakeServer fake(pipe);
  IpcSessionClient client(pipe);
  suzu::win::protocol::SnapshotResponse snap;

  EXPECT(client.Activate("notepad.exe", false, snap));
  fake.TakeLog();
  for (int i = 0; i < 10; ++i) client.NoteHostEdit(1);
  EXPECT(client.ProcessKey('a', 0, snap));
  const auto log = fake.TakeLog();
  EXPECT(log.size() == 2);
  EXPECT(log.size() == 2 && log[0] == "cmd:" + std::to_string(1 | (9 << 8)) && log[1] == "key");
  EXPECT(!client.HasPending());

  using Log = std::vector<std::string>;
  for (int i = 0; i < 100; ++i) client.NoteHostEdit(1);  // 一直按住：按上限报，不改成无法推算
  client.FlushPending();
  EXPECT(fake.TakeLog() == Log{"cmd:" + std::to_string(1 | (63 << 8))});
  client.NoteHostEdit(1);
  client.NoteHostEdit(4);
  client.NoteHostEdit(4);
  client.FlushPending();
  EXPECT(fake.TakeLog() == Log{"cmd:" + std::to_string(4 | (1 << 8))});
  EXPECT(!client.HasPending());
  client.NoteHostEdit(4);
  client.NoteHostEdit(3);
  client.FlushPending();
  EXPECT(fake.TakeLog() == Log{"cmd:3"});
}

// 记下上文后又发生编辑：旧上文不能发出，编辑本身仍要送到。
void TestClientHostEditDropsOlderContext() {
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".stale";
  FakeServer fake(pipe);
  IpcSessionClient client(pipe);
  suzu::win::protocol::SnapshotResponse snap;

  EXPECT(client.Activate("notepad.exe", false, snap));
  client.NoteHostEdit(1);
  client.SetPendingHostContext(0, false, "旧上文");
  client.NoteHostEdit(1);
  client.FlushPending();
  auto log = fake.TakeLog();
  EXPECT(log.size() == 1 && log[0] == "cmd:" + std::to_string(1 | (1 << 8)));
  client.SetPendingHostContext(0, false, "早于编辑");
  client.NoteHostEdit(3);
  EXPECT(client.ProcessKey('a', 0, snap));
  log = fake.TakeLog();
  EXPECT(log.size() == 2 && log[0] == "cmd:3" && log[1] == "key");
}

// 单独发的编辑被拒（服务忙）：下一键带着编辑一起发，服务在同一次核心调用里先作废上文再处理按键，
// 不会让这一键落到仍信任旧上文的会话里；送到后不再重复带。
void TestClientHostEditRidesOnKey() {
  using namespace suzu::win::protocol;
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".carry";
  FakeServer fake(pipe);
  fake.caps = kCapPing | kCapInputSession | kCapKeyHostEdit;
  IpcSessionClient client(pipe);
  SnapshotResponse snap;

  EXPECT(client.Activate("notepad.exe", false, snap));
  fake.TakeLog();
  client.NoteHostEdit(1);
  client.NoteHostEdit(1);
  fake.command_error = static_cast<int>(ErrorCode::kQueueFull);
  client.FlushPending();  // 去抖定时器单独发编辑，服务忙
  EXPECT(client.HasPendingEdit());
  fake.command_error = 0;
  EXPECT(client.ProcessKey('a', 0, snap));
  EXPECT(client.ProcessKey('b', 0, snap));
  const std::string edit = std::to_string(1 | (1 << 8));
  const auto log = fake.TakeLog();
  EXPECT(log.size() == 3 && log[0] == "cmd:" + edit && log[1] == "key+edit:" + edit && log[2] == "key");
}

// 编辑没送到（服务忙）：保留待发，不推上文；服务恢复后先发编辑。
void TestClientHostEditFailureKeepsPending() {
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".busy";
  FakeServer fake(pipe);
  IpcSessionClient client(pipe);
  suzu::win::protocol::SnapshotResponse snap;

  EXPECT(client.Activate("notepad.exe", false, snap));
  fake.command_error = static_cast<int>(suzu::win::protocol::ErrorCode::kQueueFull);
  fake.TakeLog();
  client.NoteHostEdit(1);
  client.NoteHostEdit(1);
  EXPECT(!client.SetHostContext(0, false, "新上文"));
  EXPECT(client.HasPendingEdit());
  auto log = fake.TakeLog();
  EXPECT(log.size() == 1 && log[0] == "cmd:" + std::to_string(1 | (1 << 8)));

  fake.command_error = 0;
  client.SetPendingHostContext(0, false, "后读到的");
  client.FlushPending();
  EXPECT(!client.HasPending());
  log = fake.TakeLog();
  EXPECT(log.size() == 2 && log[0] == "cmd:" + std::to_string(1 | (1 << 8)) &&
         log[1] == "ctx:后读到的");
}

// 上屏失败：先于下一个请求送到（核心把下一次操作视为上屏成功），只报一次；
// 切焦点、断开也先报。旧服务不认这条消息，不发。
void TestClientReportsCommitFailure() {
  using namespace suzu::win::protocol;
  using Log = std::vector<std::string>;
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".commit";
  FakeServer fake(pipe);
  fake.caps = kCapPing | kCapInputSession | kCapKeyHostEdit | kCapPageCommit;
  SnapshotResponse snap;
  {
    IpcSessionClient client(pipe);
    EXPECT(client.Activate("notepad.exe", false, snap));
    client.NoteCommitFailed(0);  // 旧引擎没有提交号
    EXPECT(client.ProcessKey('a', 0, snap));
    EXPECT(fake.TakeLog() == Log{"key"});
    client.NoteCommitFailed(5);
    EXPECT(client.ProcessKey('a', 0, snap) && client.ProcessKey('b', 0, snap));
    EXPECT((fake.TakeLog() == Log{"commit:5:failed", "key", "key"}));
    client.NoteCommitFailed(6);
    EXPECT(client.SetHostContext(0, false, "上文"));
    EXPECT((fake.TakeLog() == Log{"commit:6:failed", "ctx:上文"}));
    client.NoteCommitFailed(7);
    client.NoteHostEdit(1);
    client.FlushPending();
    EXPECT((fake.TakeLog() == Log{"commit:7:failed", "cmd:1"}));
    client.NoteCommitFailed(8);
    client.AdvanceFocusGeneration();
    EXPECT(client.Activate("notepad.exe", false, snap));
    EXPECT(fake.TakeLog() == Log{"commit:8:failed"});
    client.NoteCommitFailed(9);
    client.Disconnect();
    EXPECT(fake.TakeLog() == Log{"commit:9:failed"});
  }
  fake.caps = kCapPing | kCapInputSession;
  IpcSessionClient client(pipe);
  EXPECT(client.Activate("notepad.exe", false, snap));
  client.NoteCommitFailed(5);
  EXPECT(client.ProcessKey('a', 0, snap));
  EXPECT(fake.TakeLog() == Log{"key"});
}

// 两个英文状态开关随快照带来，关着时为 false；专用命令不带宿主编辑
void TestClientEnglishPrefs() {
  using Log = std::vector<std::string>;
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".english";
  FakeServer fake(pipe);
  suzu::win::protocol::SnapshotResponse snap;
  IpcSessionClient client(pipe);
  EXPECT(client.Activate("notepad.exe", false, snap));
  EXPECT(!client.english_focus_hint() && !client.english_idle_revert() && !client.ctrl_switch());
  fake.english_prefs = true;
  EXPECT(client.Activate("notepad.exe", false, snap));
  EXPECT(client.english_focus_hint() && client.english_idle_revert() && client.ctrl_switch());
  fake.TakeLog();
  client.NoteHostEdit(1);
  EXPECT(client.NoteEnglishKey(700, snap) && client.HasPendingEdit());
  EXPECT(fake.TakeLog() == Log{"cmd:700"});
}

// 前一键还没处理完就按下的才算晚到；时间按 GetTickCount 回绕也要对。
void TestKeyLag() {
  for (const uint32_t base : {1000u, 0xFFFFFF80u}) {
    suzu::win::tip::KeyLag lag;
    EXPECT(lag.Begin(base, base + 30) == 0);           // 第一键：没有前一键
    EXPECT(lag.End(base + 230) == 200);                // 等了模型 200 ms
    EXPECT(lag.Begin(base + 100, base + 231) == 131);  // 等待期间按下的
    lag.End(base + 240);
    EXPECT(lag.Begin(base + 300, base + 380) == 0);    // 空闲时按下，应用自己慢，不算排队
    lag.End(base + 390);
    lag.Busy(base + 500, base + 700);                  // 停手后的补排
    EXPECT(lag.Begin(base + 600, base + 700) == 100);
  }
  // 宿主转发的按键消息时间一直不变：不拿它算，只看上一键处理得久、刚完就到
  suzu::win::tip::KeyLag stale;
  stale.Begin(10, 5000);
  stale.End(5010);
  EXPECT(stale.Begin(10, 5011) == 0);
  stale.End(5200);
  EXPECT(stale.Begin(10, 5201) == 50);
}

// 晚到时间随按键送出；旧服务不认，不发。
void TestInputMenuNegotiation() {
  using namespace suzu::win::protocol;
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".menu";
  FakeServer fake(pipe);

  // 1. Normal test process is Medium/High-IL (not restricted for desktop menu).
  EXPECT(!IpcSessionClient::IsCurrentProcessRestrictedForDesktopMenu());

  // 2. Old server (without kCapInputMenuState): query fails safely without dropping input pipe.
  {
    IpcSessionClient client(pipe);
    InputMenuStateResponse state{};
    // Disconnected client must NOT implicitly reconnect inside GetInputMenuState.
    EXPECT(!client.GetInputMenuState(state));
    EXPECT(!client.IsConnected() && fake.TakeLog().empty());
    EXPECT(client.RestoreIfLost());
    SnapshotResponse rebuilt;
    bool has = false;
    EXPECT(client.TakeRebuilt(rebuilt, has));
    EXPECT(!client.GetInputMenuState(state));
    EXPECT(client.IsConnected() && fake.TakeLog().empty());
    ExecuteInputMenuCommandResponse resp{};
    EXPECT(!client.ExecuteInputMenuCommand(InputMenuCommand::kSetAsciiModeOn, resp));
    EXPECT(client.IsConnected());
  }

  // 3. New server with kCapInputMenuState: secure mode blocks everything.
  static std::atomic<int> g_allow_fg_calls{0};
  struct AllowFgHookGuard {
    AllowFgHookGuard() {
      g_allow_fg_calls.store(0);
      IpcSessionClient::SetAllowForegroundHookForTest(
          []() noexcept { g_allow_fg_calls.fetch_add(1); });
    }
    ~AllowFgHookGuard() {
      IpcSessionClient::SetAllowForegroundHookForTest(nullptr);
    }
  } fg_hook_guard;

  EXPECT(IpcSessionClient::ShouldAllowForegroundForCommand(
      InputMenuCommand::kOpenSettings));
  EXPECT(IpcSessionClient::ShouldAllowForegroundForCommand(
      InputMenuCommand::kOpenUserDir));
  EXPECT(!IpcSessionClient::ShouldAllowForegroundForCommand(
      InputMenuCommand::kSetAsciiModeOn));
  EXPECT(!IpcSessionClient::ShouldAllowForegroundForCommand(
      InputMenuCommand::kSetAiEnabledOn));
  EXPECT(!IpcSessionClient::ShouldAllowForegroundForCommand(
      InputMenuCommand::kRestoreAi));
  EXPECT(!IpcSessionClient::ShouldAllowForegroundForCommand(
      InputMenuCommand::kSyncUserData));

  fake.caps = kCapPing | kCapInputSession | kCapInputMenuState;
  IpcSessionClient client(pipe);
  client.SetSecureMode(true);
  InputMenuStateResponse state{};
  ExecuteInputMenuCommandResponse resp{};
  EXPECT(!client.GetInputMenuState(state));
  EXPECT(!client.IsConnected());
  EXPECT(!client.ExecuteInputMenuCommand(InputMenuCommand::kSetAsciiModeOn, resp));
  EXPECT(!client.ExecuteInputMenuCommand(InputMenuCommand::kOpenSettings, resp));
  EXPECT(g_allow_fg_calls.load() == 0);
  client.SetSecureMode(false);

  // 4. Query state + execute input option command on input pipe (explicit session connect first).
  EXPECT(client.RestoreIfLost());
  {
    SnapshotResponse rebuilt;
    bool has = false;
    EXPECT(client.TakeRebuilt(rebuilt, has));
  }
  EXPECT(client.GetInputMenuState(state));
  EXPECT(state.has_session && state.ascii_punct && state.ai_state == InputMenuAiState::kReady);
  EXPECT(client.ExecuteInputMenuCommand(InputMenuCommand::kSetAsciiModeOn, resp));
  EXPECT(resp.status == InputMenuExecStatus::kApplied && resp.has_ascii_mode && resp.ascii_mode);
  EXPECT(fake.TakeLog() == (std::vector<std::string>{"menu_state", "menu_cmd:1"}));
  EXPECT(g_allow_fg_calls.load() == 0);

  // 5. Desktop command with missing .Menu pipe fails cleanly WITHOUT breaking input pipe.
  EXPECT(!client.ExecuteInputMenuCommand(InputMenuCommand::kOpenSettings, resp));
  EXPECT(client.IsConnected());
  EXPECT(g_allow_fg_calls.load() == 0);

  // 6. Desktop command routes through dedicated .Menu pipe (ChannelKind::kMenu).
  {
    suzu::win::transport::PipeServer menu_server(4);
    auto menu_prom = std::make_shared<std::promise<bool>>();
    auto menu_fut = menu_prom->get_future();
    auto menu_sig = std::make_shared<std::atomic<bool>>(false);
    std::atomic<int> menu_cmds{0};
    std::atomic<bool> rejected_input_cmd{false};
    std::thread menu_thread([&]() {
      menu_server.Run(
          pipe + L".Menu",
          [&](suzu::win::transport::PipeConnection& conn) {
            Frame f;
            while (conn.RecvFrame(f, 2000) == suzu::win::transport::TransportStatus::kOk) {
              const auto type = static_cast<MessageType>(f.header.message_type);
              std::vector<uint8_t> out;
              if (type == MessageType::kHelloRequest) {
                HelloRequest h;
                if (DecodeHelloRequest(f.payload, h) != ErrorCode::kOk ||
                    h.channel != ChannelKind::kMenu) {
                  EncodeErrorResponse({ErrorCode::kUnauthorized, "bad channel"}, out);
                  conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse),
                                 f.header.request_id, out, 1000);
                  continue;
                }
                HelloResponse hr{kProtocolMajorV1, kProtocolMinorV1,
                                 h.capabilities & (kCapPing | kCapDesktopMenu), "menu"};
                EncodeHelloResponse(hr, out);
                conn.SendFrame(static_cast<uint16_t>(MessageType::kHelloResponse),
                               f.header.request_id, out, 1000);
              } else if (type == MessageType::kExecuteInputMenuCommandRequest) {
                ExecuteInputMenuCommandRequest req;
                if (DecodeExecuteInputMenuCommandRequest(f.payload, req) != ErrorCode::kOk ||
                    !IsDesktopMenuCommand(req.command)) {
                  rejected_input_cmd.store(true);
                  EncodeErrorResponse({ErrorCode::kUnauthorized, "bad cmd"}, out);
                  conn.SendFrame(static_cast<uint16_t>(MessageType::kErrorResponse),
                                 f.header.request_id, out, 1000);
                  continue;
                }
                menu_cmds.fetch_add(1);
                ExecuteInputMenuCommandResponse mr{InputMenuExecStatus::kQueued, false, false, false};
                EncodeExecuteInputMenuCommandResponse(mr, out);
                conn.SendFrame(static_cast<uint16_t>(MessageType::kExecuteInputMenuCommandResponse),
                               f.header.request_id, out, 1000);
              }
            }
          },
          [menu_prom, menu_sig]() {
            if (!menu_sig->exchange(true)) menu_prom->set_value(true);
          });
      if (!menu_sig->exchange(true)) menu_prom->set_value(false);
    });
    const bool menu_ready =
        menu_fut.wait_for(std::chrono::seconds(3)) == std::future_status::ready &&
        menu_fut.get();
    EXPECT(menu_ready);
    EXPECT(client.ExecuteInputMenuCommand(InputMenuCommand::kOpenSettings, resp));
    EXPECT(resp.status == InputMenuExecStatus::kQueued && menu_cmds.load() == 1);
    EXPECT(g_allow_fg_calls.load() == 1);
    EXPECT(client.ExecuteInputMenuCommand(InputMenuCommand::kOpenUserDir, resp));
    EXPECT(resp.status == InputMenuExecStatus::kQueued && menu_cmds.load() == 2);
    EXPECT(g_allow_fg_calls.load() == 2);
    EXPECT(client.ExecuteInputMenuCommand(InputMenuCommand::kSyncUserData, resp));
    EXPECT(resp.status == InputMenuExecStatus::kQueued && menu_cmds.load() == 3);
    EXPECT(g_allow_fg_calls.load() == 2);
    EXPECT(client.ExecuteInputMenuCommand(InputMenuCommand::kSetAiEnabledOn, resp));
    EXPECT(resp.status == InputMenuExecStatus::kQueued && menu_cmds.load() == 4);
    EXPECT(g_allow_fg_calls.load() == 2);
    menu_server.RequestStop();
    menu_thread.join();
  }

  // 7. Delayed server response triggers prompt timeout and disconnects without retrying.
  {
    auto wait_restore = [&client]() {
      const ULONGLONG deadline = GetTickCount64() + 1500;
      while (!client.RestoreIfLost()) {
        if (GetTickCount64() >= deadline) return false;
        Sleep(20);
      }
      return true;
    };
    fake.menu_delay_ms.store(350);
    EXPECT(!client.GetInputMenuState(state, 100));
    EXPECT(!client.IsConnected());
    EXPECT(fake.TakeLog() == std::vector<std::string>{"menu_state"});
    EXPECT(wait_restore());
    SnapshotResponse rebuilt;
    bool has = false;
    EXPECT(client.TakeRebuilt(rebuilt, has));
    EXPECT(!client.ExecuteInputMenuCommand(InputMenuCommand::kSetAsciiModeOff, resp));
    EXPECT(!client.IsConnected());
    EXPECT(fake.TakeLog() == std::vector<std::string>{"menu_cmd:2"});
    fake.menu_delay_ms.store(0);
    EXPECT(wait_restore());
    EXPECT(client.TakeRebuilt(rebuilt, has));
  }

  // 8. Pipe startup failure reports started_ok=false promptly without hanging.
  {
    const std::wstring blocked_pipe = pipe + L".blocked";
    HANDLE blocker = CreateNamedPipeW(
        blocked_pipe.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr);
    EXPECT(blocker != INVALID_HANDLE_VALUE);
    FakeServer failed_srv(blocked_pipe);
    EXPECT(!failed_srv.started_ok);
    if (blocker != INVALID_HANDLE_VALUE) CloseHandle(blocker);
  }

  // 9. Switching back to secure mode blocks further queries and input still works otherwise.
  client.SetSecureMode(true);
  EXPECT(!client.GetInputMenuState(state) && fake.TakeLog().empty());
  client.SetSecureMode(false);
  SnapshotResponse snap;
  EXPECT(client.ProcessKey('a', 0, snap));
}

void TestClientSendsLateness() {
  using namespace suzu::win::protocol;
  using Log = std::vector<std::string>;
  const std::wstring pipe =
      L"\\\\.\\pipe\\Suzu.TipUnitTest." + std::to_wstring(GetCurrentProcessId()) + L".late";
  FakeServer fake(pipe);
  SnapshotResponse snap;
  {
    IpcSessionClient client(pipe);
    EXPECT(client.ProcessKey('a', 0, snap, 90) && !client.CanCatchUp());
    EXPECT(fake.TakeLog() == Log{"key"});
  }
  fake.caps = kCapPing | kCapInputSession | kCapKeyHostEdit | kCapCatchUp;
  IpcSessionClient client(pipe);
  EXPECT(client.ProcessKey('a', 0, snap, 90) && client.CanCatchUp());
  EXPECT(fake.TakeLog() == Log{"key+late:90"});
}

int main() {
  TestKeyLag();
  TestClientSendsLateness();
  TestInputMenuNegotiation();
  TestKeyTranslator();
  TestKeyFlowTestIsPure();
  TestKeyFlowModifiersAreNeverEaten();
  TestKeyFlowCapsDown();
  TestKeyFlowCapsResync();
  TestKeyFlowShiftTap();
  TestCtrlTap();
  TestCoreConfig();
  TestKeyFlowRefusedChord();
  TestKeyFlowChord();
  TestToastAnchor();
  TestVoiceHold();
  TestCursorSwapHelpers();
  TestPreeditCaretIsUtf16();
  TestKeyFlowCompositionTerminated();
  TestLayoutTranslationFallback();
  TestClientReconnectsSoonAfterServerStarts();
  TestClientBackoffAndFocusGeneration();
  TestClientRestoreWithoutKey();
  TestClientDetectsDeadServerWithoutKey();
  TestClientServerErrorKeepsConnection();
  TestClientKeyTimeoutIsShort();
  TestClientHostEditNetCount();
  TestClientHostEditDropsOlderContext();
  TestClientHostEditFailureKeepsPending();
  TestClientHostEditRidesOnKey();
  TestClientReportsCommitFailure();
  TestClientEnglishPrefs();

  if (g_failures > 0) {
    std::cerr << g_failures << " TIP unit test(s) failed.\n";
    return 1;
  }
  std::cout << "All suzu_win_tip_unit_tests passed.\n";
  return 0;
}
