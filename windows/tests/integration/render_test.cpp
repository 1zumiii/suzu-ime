#include "candidate_window.h"
#include "candidate_anchor.h"
#include <suzu/win/transport/pipe_server.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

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

  // Update only submits; dispatch messages until its frame (or the fallback) is up.
  static bool Settle(CandidateWindow& w, DWORD limit = 2000) {
    const auto end = GetTickCount64() + limit;
    while (w.awaiting_ && GetTickCount64() < end) {
      // Wake on the message itself: Sleep would add its own granularity to the timings.
      MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      MSG msg{};
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    return !w.awaiting_;
  }
  static double Ms(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
  }

  // Render server whose drawing time the test controls. Panel width encodes the request.
  struct SlowServer {
    std::wstring name;
    std::atomic<int> delay{0}, drawn{0};
    std::atomic<bool> hang{false}, drop{false};
    transport::PipeServer server{4};
    std::thread thread;
    static int Width(uint32_t id) { return 100 + static_cast<int>(id % 1000); }

    explicit SlowServer(const std::wstring& n) : name(n) {
      HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
      thread = std::thread([this, ready] {
        server.Run(name, [this](transport::PipeConnection& c) { Serve(c); }, [ready] { SetEvent(ready); });
      });
      WaitForSingleObject(ready, 5000);
      CloseHandle(ready);
    }
    ~SlowServer() {
      server.RequestStop();
      thread.join();
    }
    void Serve(transport::PipeConnection& c) {
      render::Reply info{};
      if (FAILED(CoCreateGuid(&info.mapping))) return;
      HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                    sizeof(render::Surface), render::Name(info.mapping).c_str());
      auto* view = h ? static_cast<render::Surface*>(MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, 0)) : nullptr;
      info.visible = 1;
      protocol::Frame msg;
      while (view && c.RecvLatestFrame(msg, INFINITE) == transport::TransportStatus::kOk) {
        while (hang && !c.IsStopRequested()) Sleep(5);
        Sleep(delay);
        if (drop) break;
        const uint32_t id = msg.header.request_id;
        const uint32_t w = Width(id), hgt = 40;
        std::vector<uint32_t> px(w * hgt, 0xFF203040);
        render::Publish(*view, {id, w, hgt}, px.data());
        ++drawn;
        std::vector<uint8_t> reply(sizeof(info));
        memcpy(reply.data(), &info, sizeof(info));
        if (c.SendFrame(render::kReady, id, reply, 250) != transport::TransportStatus::kOk) break;
      }
      if (view) UnmapViewOfFile(view);
      if (h) CloseHandle(h);
    }
  };

  // 装置伸出候选框时，整台不压住光标那一行，也留在屏幕内；候选框仍对齐光标
  static int Placement() {
    const RECT work{0, 0, 1000, 800};
    const render::Reach out{40, 30, 50, 20};
    const auto caret = [](LONG x, LONG y) { return RECT{x, y, x + 2, y + 20}; };
    POINT p = PlacePanel(caret(300, 100), work, 200, 60, {});
    CHECK(p.x == 300 && p.y == 124);
    p = PlacePanel(caret(990, 780), work, 200, 60, {});
    CHECK(p.x == 800 && p.y == 716);
    p = PlacePanel(caret(300, 100), work, 200, 60, out);
    CHECK(p.x == 300 && p.y - out.top == 124);
    p = PlacePanel(caret(300, 700), work, 200, 60, out);
    CHECK(p.y + 60 + out.bottom == 696);
    p = PlacePanel(caret(5, 100), work, 200, 60, out);
    CHECK(p.x == out.left);
    p = PlacePanel(caret(990, 100), work, 200, 60, out);
    CHECK(p.x + 200 + out.right == 1000);
    // 更新时旧服务可能还没退出，它给的共享区末尾没有伸出范围：照样打得开，读到的是 0
    const DWORD old_size = static_cast<DWORD>(offsetof(render::Surface, reach));
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, old_size, nullptr);
    CHECK(h != nullptr);
    auto* view = static_cast<const render::Surface*>(MapViewOfFile(h, FILE_MAP_READ, 0, 0, sizeof(render::Surface)));
    CHECK(view != nullptr && view->reach.left == 0 && view->reach.bottom == 0);
    UnmapViewOfFile(view);
    CloseHandle(h);
    return 0;
  }

  static int Async() {
    if (const int rc = Placement()) return rc;
    using Clock = std::chrono::steady_clock;
    const std::wstring name = L"\\\\.\\pipe\\SuzuRenderAsync" + std::to_wstring(GetCurrentProcessId());
    SlowServer srv(name);
    RECT anchor{100, 100, 101, 120};
    protocol::SnapshotResponse snap;
    snap.preedit = "a";
    snap.candidates = {{"一"}, {"二"}};

    {  // A slow draw never holds the caller; the window appears once the frame is ready.
      CandidateWindow w;
      w.test_pipe_ = name;
      srv.delay = 200;
      auto start = Clock::now();
      w.Update(snap, anchor);
      const double first = Ms(start);
      CHECK(w.awaiting_ && !IsWindowVisible(w.hwnd_));
      CHECK(first < 100);
      // The caret may move while the first frame is still being drawn.
      RECT moved{140, 130, 141, 150};
      w.Reposition(moved);
      CHECK(Settle(w) && Ms(start) >= 190);
      RECT rc{};
      CHECK(IsWindowVisible(w.hwnd_) && w.view_ && GetWindowRect(w.hwnd_, &rc));
      CHECK(rc.left == 140 && rc.top == 154 && w.width_ == SlowServer::Width(w.request_));

      start = Clock::now();
      w.Update(snap, moved);
      const double warm = Ms(start);
      CHECK(warm < 50 && IsWindowVisible(w.hwnd_));  // the old frame stays up
      CHECK(Settle(w) && w.width_ == SlowServer::Width(w.request_));
      std::printf("async: 200 ms draw, Update first=%.2fms warm=%.2fms\n", first, warm);
    }
    {  // Typing faster than drawing: outdated requests are skipped, the picture still advances.
      CandidateWindow w;
      w.test_pipe_ = name;
      srv.delay = 60;
      srv.drawn = 0;
      double worst = 0;
      std::vector<uint32_t> seen;
      for (int i = 0; i < 40; ++i) {
        auto start = Clock::now();
        w.Update(snap, anchor);
        worst = std::max(worst, Ms(start));
        Pump(10);
        if (w.content_ && (seen.empty() || seen.back() != w.shown_)) seen.push_back(w.shown_);
      }
      CHECK(seen.size() >= 3 && std::is_sorted(seen.begin(), seen.end()));
      CHECK(Settle(w) && w.shown_ == w.request_ && w.width_ == SlowServer::Width(w.request_));
      CHECK(srv.drawn < 25 && worst < 50);
      std::printf("async: 40 updates, drawn=%d, intermediate frames=%zu, worst Update=%.2fms\n",
                  srv.drawn.load(), seen.size(), worst);
    }
    {  // Hidden while drawing: the late frame must not bring the window back.
      CandidateWindow w;
      w.test_pipe_ = name;
      srv.delay = 80;
      w.Update(snap, anchor);
      Pump(20);
      w.Hide();
      Pump(200);
      CHECK(!IsWindowVisible(w.hwnd_) && !w.awaiting_ && !w.content_);
      w.Reposition(anchor);
      CHECK(!IsWindowVisible(w.hwnd_));
      w.Update(snap, anchor);  // reopening right away works
      w.Hide();
      w.Update(snap, anchor);
      CHECK(Settle(w) && IsWindowVisible(w.hwnd_) && w.view_ && w.shown_ == w.request_);
      // Unknown caret: ready but hidden until a position arrives.
      srv.delay = 20;
      w.Hide();
      w.Update(snap, {}, false);
      CHECK(Settle(w) && w.content_ && w.pending_show_ && !IsWindowVisible(w.hwnd_));
      w.Reposition(anchor);
      CHECK(IsWindowVisible(w.hwnd_));
      // Destroyed while drawing.
      w.Update(snap, anchor);
      w.Destroy();
      Pump(120);
    }
    {  // Every commit reopens the connection inside the host process: nothing may leak.
      CandidateWindow w;
      w.test_pipe_ = name;
      srv.delay = 0;
      DWORD before = 0, after = 0;
      for (int i = 0; i < 220; ++i) {
        w.Update(snap, anchor);
        if (i % 2) CHECK(Settle(w));  // the other half is closed with a read pending
        w.Hide();
        if (i == 20) GetProcessHandleCount(GetCurrentProcess(), &before);
      }
      Pump(200);
      GetProcessHandleCount(GetCurrentProcess(), &after);
      std::printf("async: handles %lu -> %lu after 200 reopens\n", before, after);
      CHECK(after < before + 40);
    }
    {  // No reply at all, while the user keeps typing: plain window after the limit.
      CandidateWindow w;
      w.test_pipe_ = name;
      srv.delay = 0;
      srv.hang = true;
      auto start = Clock::now();
      while (!w.content_ && Ms(start) < 2000) {
        w.Update(snap, anchor);
        Pump(40);
      }
      const double gave_up = Ms(start);
      CHECK(gave_up >= 280 && gave_up < 700);
      CHECK(!w.view_ && !w.pipe_.IsConnected() && IsWindowVisible(w.hwnd_) && w.dib_w_ > 0);
      srv.hang = false;
      Pump(550);
      w.Update(snap, anchor);
      CHECK(Settle(w) && w.view_);
      // The server goes away mid-draw: reported at once, no need to wait for the limit.
      srv.delay = 30;
      srv.drop = true;
      start = Clock::now();
      w.Update(snap, anchor);
      CHECK(Settle(w));
      const double dropped = Ms(start);
      CHECK(!w.view_ && IsWindowVisible(w.hwnd_) && dropped < 250);
      std::printf("async: hang fallback=%.0fms, disconnect fallback=%.0fms\n", gave_up, dropped);
    }
    return 0;
  }

  // Keep the same HWND and TIP instance through a real server restart.
  static int Restart(const std::wstring& pipe, const std::wstring& id) {
    CandidateWindow w;
    w.test_pipe_ = pipe + render::kSuffix;
    RECT anchor{100, 100, 101, 120};
    protocol::SnapshotResponse snap;
    snap.candidates = {{"候选"}, {"窗口"}, {"重连"}};
    w.Update(snap, anchor);
    CHECK(Settle(w));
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
      Settle(w);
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
    CHECK(Settle(w));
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
        Settle(w);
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
    const double first = Ms(start);
    CHECK(Settle(w));
    const double first_shown = Ms(start);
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
    std::printf("host=%zu first=%.2fms (frame %.2fms) animation=%lu->%lu ", sizeof(void*)*8, first,
                first_shown, before, w.sequence_);
    if (animate) CHECK(w.sequence_ >= before + 4);
    std::vector<double> times, frames;
    for (int i = 0; i < 30; ++i) {
      snap.highlighted = i % 5;
      start = Clock::now();
      w.Update(snap, anchor);
      times.push_back(Ms(start));
      CHECK(Settle(w));
      frames.push_back(Ms(start));
      CHECK(w.view_ && w.view_->layout.request == w.request_);
      Pump(4);
    }
    std::sort(times.begin(), times.end());
    std::sort(frames.begin(), frames.end());
    std::printf("warm p50=%.2fms p95=%.2fms (frame p50=%.2fms p95=%.2fms)\n", times[15], times[28],
                frames[15], frames[28]);
    int base = w.width_;
    CHECK(w.Submit(snap, {192, 0, 3840}) && Settle(w) && w.width_ > base * 3 / 2);
    w.ShowModeToast(true, anchor);
    CHECK(Settle(w));
    CHECK(w.view_ && w.toast_mode_ && w.width_ < base);
    Pump(900);
    CHECK(!IsWindowVisible(w.hwnd_) && !w.view_);
    w.Update(snap, anchor);
    CHECK(Settle(w) && w.view_ && IsWindowVisible(w.hwnd_));
    w.Hide();
    CHECK(!w.view_ && !w.pipe_.IsConnected());
    return 0;
  }
};
}  // namespace suzu::win::tip

int wmain(int argc, wchar_t** argv) {
  const bool async = argc == 2 && std::wstring(argv[1]) == L"async";
  if (argc != 3 && !async) return 2;
  CoInitialize(nullptr);
  int rc = async ? suzu::win::tip::RenderTest::Async()
           : std::wstring(argv[2]) == L"burst" ? suzu::win::tip::RenderTest::Burst(argv[1])
           : wcslen(argv[2]) > 1 ? suzu::win::tip::RenderTest::Restart(argv[1], argv[2])
                              : suzu::win::tip::RenderTest::Run(argv[1], argv[2][0] == L'1');
  CoUninitialize();
  return rc;
}
