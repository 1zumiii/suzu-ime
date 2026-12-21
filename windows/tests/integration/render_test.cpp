#include "candidate_window.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
namespace suzu::win::tip {
struct RenderTest {
  static void Pump(DWORD ms) {
    auto end = GetTickCount64() + ms;
    do {
      MSG msg{};
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
      Sleep(2);
    } while (GetTickCount64() < end);
  }

  // Keep the same HWND and TIP instance through a real server restart.
  static int Restart(const std::wstring& pipe, const std::wstring& id) {
    CandidateWindow w;
    w.test_pipe_ = pipe + render::kSuffix;
    RECT anchor{100, 100, 101, 120};
    protocol::SnapshotResponse snap;
    snap.candidates = {{"候选"}, {"窗口"}, {"重连"}};
    w.Update(snap, anchor);
    const HWND hwnd = w.hwnd_;
    const int before = w.height_;
    CHECK(w.view_ && IsWindowVisible(hwnd));
    auto signal = [&](const wchar_t* suffix) {
      HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, (id + suffix).c_str());
      if (!e) return false;
      BOOL ok = SetEvent(e);
      CloseHandle(e);
      return ok != FALSE;
    };
    CHECK(signal(L".Stop"));
    for (int i = 0; i < 400 && w.pipe_.IsPeerAlive(); ++i) Pump(10);
    CHECK(!w.pipe_.IsPeerAlive());
    w.Update(snap, anchor);
    CHECK(!w.view_ && w.hwnd_ == hwnd && IsWindowVisible(hwnd));
    CHECK(signal(L".Fallback"));
    for (int i = 0; i < 30 && !w.view_; ++i) {
      Pump(200);
      w.Update(snap, anchor);
    }
    CHECK(w.view_ && w.hwnd_ == hwnd && IsWindowVisible(hwnd));
    CHECK(w.height_ > before);
    std::printf("same HWND, fallback, reconnect, panel height %d -> %d\n", before, w.height_);
    return 0;
  }

  // A widget above the panel changes the canvas height. Its first frame
  // after each commit must match the fully decoded one.
  static int Burst(const std::wstring& pipe) {
    CandidateWindow w;
    w.test_pipe_ = pipe + render::kSuffix;
    RECT anchor{100, 100, 101, 120};
    protocol::SnapshotResponse snap;
    snap.candidates = {{"候选"}, {"窗口"}, {"动画"}};
    w.Update(snap, anchor);
    const int first = w.dib_h_;
    Pump(900);
    CHECK(w.view_);
    const int expected = w.dib_h_;
    int misses = 0, fallbacks = 0;
    for (int i = 0; i < 12; ++i) {
      w.Hide();
      Pump(40);
      for (int j = 0; j < 4; ++j) {
        snap.highlighted = j % 3;
        w.Update(snap, anchor);
        if (!w.view_) ++fallbacks;
        if (j == 0 && w.dib_h_ != expected) ++misses;
        Pump(32);
      }
    }
    std::printf("burst: first=%d settled=%d undecorated=%d/12 fallback=%d/48\n",
                first, expected, misses, fallbacks);
    CHECK(!misses && !fallbacks && w.margin_top_ > 10);
    return 0;
  }

  static int Run(const std::wstring& pipe, bool animate) {
    // Bad metadata, stale responses and a write racing the copy must be rejected.
    auto s = std::make_unique<render::Surface>();
    uint32_t pixels[] = {1, 2, 3, 4}, copy[4]{};
    render::Layout l{1, 2, 2};
    DWORD seq = 0;
    auto alloc = [&](UINT, UINT) { return copy; };
    render::Publish(*s, l, pixels);
    CHECK(!render::Copy(*s, seq, 2, l, alloc));
    CHECK(!render::Copy(*s, seq, 1, l, [&](UINT, UINT) {
      render::Publish(*s, l, pixels);
      return copy;
    }));
    CHECK(render::Copy(*s, seq, 1, l, alloc) && seq == 4 && copy[3] == 4);
    CHECK(!render::Copy(*s, seq, 1, l, alloc));
    l.left = UINT_MAX;
    CHECK(!l.Valid());
    l = {1, UINT_MAX, UINT_MAX};
    CHECK(!l.Valid());

    CandidateWindow w;
    RECT anchor{100, 100, 101, 120};
    protocol::SnapshotResponse snap;
    snap.preedit = "nihao";
    snap.highlighted = 0;
    snap.candidates = {{"你好", "ni hao"}, {"拟好"}, {"你好世界"}, {"您好"}, {"你好呀"}};
    w.test_pipe_ = pipe + L".absent";
    w.Update(snap, anchor);
    CHECK(!w.view_ && IsWindowVisible(w.hwnd_) && w.dib_w_ > 0);
    w.Hide();
    w.test_pipe_ = pipe + render::kSuffix;
    Pump(520);
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now();
    w.Update(snap, {}, false);
    double first = std::chrono::duration<double, std::milli>(Clock::now()-start).count();
    CHECK(w.view_ && w.sequence_ && w.pending_show_ && !IsWindowVisible(w.hwnd_));
    w.Reposition(anchor);
    CHECK(IsWindowVisible(w.hwnd_));
    RECT rc{};
    CHECK(GetWindowRect(w.hwnd_, &rc) && rc.left + w.margin_left_ == 100 &&
          rc.top + w.margin_top_ == 124);
    const RECT original = rc;
    for (int i = 0; i < 12; ++i) w.Reposition(anchor);
    CHECK(GetWindowRect(w.hwnd_, &rc) && EqualRect(&rc, &original));
    RECT moved = anchor;
    OffsetRect(&moved, 30, 12);
    w.Reposition(moved);
    CHECK(GetWindowRect(w.hwnd_, &rc) && rc.left == original.left + 30 &&
          rc.top == original.top + 12);
    w.Reposition(anchor);
    auto* data = static_cast<uint32_t*>(w.bits_);
    CHECK(std::any_of(data, data + w.dib_w_*w.dib_h_, [](uint32_t v) { return v >> 24; }));
    DWORD before = w.sequence_;
    Pump(350);
    std::printf("host=%zu first=%.2fms animation=%lu->%lu ", sizeof(void*)*8, first,
                before, w.sequence_);
    if (animate) CHECK(w.sequence_ >= before + 4);
    std::vector<double> times;
    for (int i = 0; i < 30; ++i) {
      snap.highlighted = i % 5;
      start = Clock::now();
      w.Update(snap, anchor);
      times.push_back(std::chrono::duration<double, std::milli>(Clock::now()-start).count());
      CHECK(w.view_ && w.view_->layout.request == w.request_);
      Pump(4);
    }
    std::sort(times.begin(), times.end());
    std::printf("warm p50=%.2fms p95=%.2fms\n", times[15], times[28]);
    int base = w.width_;
    CHECK(w.Request(snap, {192, 0, 3840}) && w.width_ > base * 3 / 2);
    w.ShowModeToast(true, anchor);
    CHECK(w.view_ && w.toast_mode_ && w.width_ < base);
    Pump(900);
    CHECK(!IsWindowVisible(w.hwnd_) && !w.view_);
    w.Update(snap, anchor);
    CHECK(w.view_ && IsWindowVisible(w.hwnd_));
    w.Hide();
    CHECK(!w.view_ && !w.pipe_.IsConnected());
    return 0;
  }
};
}  // namespace suzu::win::tip

int wmain(int argc, wchar_t** argv) {
  if (argc != 3) return 2;
  CoInitialize(nullptr);
  int rc = std::wstring(argv[2]) == L"burst" ? suzu::win::tip::RenderTest::Burst(argv[1])
           : wcslen(argv[2]) > 1 ? suzu::win::tip::RenderTest::Restart(argv[1], argv[2])
                              : suzu::win::tip::RenderTest::Run(argv[1], argv[2][0] == L'1');
  CoUninitialize();
  return rc;
}
