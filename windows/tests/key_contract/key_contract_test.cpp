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

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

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

struct Key {
  uint32_t vk;
  const char* name;
};

const Key kKeys[] = {
    {'A', "A"},           {'Z', "Z"},
    {'1', "1"},           {'0', "0"},
    {VK_OEM_COMMA, ","},  {VK_OEM_PERIOD, "."},
    {VK_OEM_1, ";"},      {VK_OEM_2, "/"},
    {VK_OEM_7, "'"},      {VK_OEM_4, "["},
    {VK_OEM_MINUS, "-"},  {VK_OEM_PLUS, "="},
    {VK_OEM_3, "`"},      {VK_SPACE, "Space"},
    {VK_RETURN, "Enter"}, {VK_BACK, "Backspace"},
    {VK_ESCAPE, "Esc"},   {VK_TAB, "Tab"},
    {VK_LEFT, "Left"},    {VK_DOWN, "Down"},
    {VK_PRIOR, "PgUp"},   {VK_HOME, "Home"},
    {VK_DELETE, "Del"},   {VK_NUMPAD1, "Num1"},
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
};

enum class State { kIdleZh, kComposingZh, kIdleEn };
const char* StateName(State s) {
  switch (s) {
    case State::kIdleZh: return "中文空闲";
    case State::kComposingZh: return "中文组字";
    case State::kIdleEn: return "英文空闲";
  }
  return "?";
}

// 已知、暂不修的不一致，每条写明原因。key 为 nullptr 的条目覆盖一组键，组里有的键
// 本来就一致；指明了 key 的条目一旦变得一致，测试会失败并提示删掉它。
struct KnownGap {
  State state;
  const char* mods;  // nullptr 表示任意
  const char* key;   // nullptr 表示任意
  const char* why;
};
const KnownGap kKnownGaps[] = {
    {State::kComposingZh, "Caps", nullptr,
     "组字中途开 Caps：TIP 不把 Caps Lock 发给 Rime（待定），Rime 拒绝多数键而组字还在；"
     "放行会让键漏进文档又留着组字，暂按吞键处理"},
    {State::kComposingZh, "Caps+Shift", nullptr, "同上"},
    {State::kComposingZh, "Ctrl", nullptr,
     "组字中按 Ctrl 组合键：Rime 只处理 Ctrl+数字、Ctrl+Enter/Backspace/Left/Del 等，"
     "其余拒绝；TIP 组字时一律声明吞掉，严格宿主里会丢这些快捷键（待定）"},
    {State::kComposingZh, "Alt", nullptr, "组字中按 Alt 组合键：Rime 全部拒绝，同上（待定）"},
    {State::kIdleZh, "Ctrl", "`", "Ctrl+` 方案选单：TIP 不把 Ctrl 组合键发给 Rime，选单打不开（是否开放待定）"},
    {State::kIdleEn, "Ctrl", "`", "同上"},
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
             const std::wstring& work) {
    const std::wstring user = work + L"\\user";
    const std::wstring state = work + L"\\state";
    const std::wstring logs = work + L"\\log";
    for (const auto& d : {work, user, state, logs}) CreateDirectoryW(d.c_str(), nullptr);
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
    return true;
  }

  // 把会话带到给定状态。返回 false 表示做不到（测试本身出错）。
  bool Enter(State st) {
    protocol::SnapshotResponse s;
    for (int i = 0; i < 3 && last_.composing; ++i) Send(kXkEscape, 0, s);
    const bool want_ascii = st == State::kIdleEn;
    if (last_.ascii_mode != want_ascii) {
      Send(kXkShiftL, 0, s);
      Send(kXkShiftL, kReleaseMask, s);
    }
    if (last_.ascii_mode != want_ascii || last_.composing) return false;
    if (st == State::kComposingZh) {
      Send('n', 0, s);
      Send('i', 0, s);
      return last_.composing && !last_.ascii_mode;
    }
    return true;
  }

  const protocol::SnapshotResponse& last() const { return last_; }

 private:
  CoreBridge bridge_;
  uint64_t session_ = 0;
  protocol::SnapshotResponse last_;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 4) {
    std::fprintf(stderr, "用法：suzu_win_key_contract_test <核心目录> <共享数据目录> <工作目录>\n");
    return 2;
  }
  SetConsoleOutputCP(CP_UTF8);
  Harness h;
  if (!h.Start(argv[1], argv[2], argv[3])) return 2;

  int failures = 0, known = 0, healed = 0, checked = 0;
  for (State st : {State::kIdleZh, State::kComposingZh, State::kIdleEn}) {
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
        const protocol::SnapshotResponse before = h.last();
        KeyFlow flow;
        flow.OnSnapshot(before.composing, before.ascii_mode);
        const bool claim = flow.TestKeyDown(ks, tk);

        protocol::SnapshotResponse after;
        if (!h.Send(tk.keycode, tk.modifiers, after)) {
          std::fprintf(stderr, "ProcessKey 失败\n");
          h.Stop();
          return 2;
        }
        ++checked;
        // Rime 拒绝了这个键，却改了状态：宿主还会再处理一次这个键。
        const bool side_effect = !after.handled &&
                                 (!after.commit_text.empty() ||
                                  after.composing != before.composing ||
                                  after.preedit != before.preedit);
        const bool ok = claim == after.handled && !side_effect;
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
          std::printf("已知    %-8s %-10s %-9s %s\n", StateName(st), m.name, k.name, kind);
        } else {
          ++failures;
          std::printf("违约    %-8s %-10s %-9s %s  commit=\"%s\" preedit=\"%s\"->\"%s\"\n",
                      StateName(st), m.name, k.name, kind, after.commit_text.c_str(),
                      before.preedit.c_str(), after.preedit.c_str());
        }
      }
    }
  }
  h.Stop();
  std::printf("\n检查 %d 个组合：违约 %d，已知 %d，已知清单中已一致 %d\n", checked, failures,
              known, healed);
  if (known > 0) {
    std::printf("已知不一致的原因：\n");
    for (const auto& g : kKnownGaps) {
      std::printf("  %s %s %s：%s\n", StateName(g.state), g.mods ? g.mods : "*",
                  g.key ? g.key : "*", g.why);
    }
  }
  return failures == 0 && healed == 0 ? 0 : 1;
}
