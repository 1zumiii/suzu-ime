#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <iostream>

#include "ipc_session_client.h"
#include "key_translator.h"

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

int main() {
  TestKeyTranslator();
  TestClientBackoffAndFocusGeneration();

  if (g_failures > 0) {
    std::cerr << g_failures << " TIP unit test(s) failed.\n";
    return 1;
  }
  std::cout << "All suzu_win_tip_unit_tests passed.\n";
  return 0;
}
