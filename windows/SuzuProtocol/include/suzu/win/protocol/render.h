#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <suzu/win/protocol/frame.h>
#include <windows.h>
#include <objbase.h>
#include <cstdint>
#include <cstring>
#include <string>

namespace suzu::win::render {
inline constexpr wchar_t kSuffix[] = L".Render1";
constexpr auto kDraw = static_cast<uint16_t>(protocol::MessageType::kRenderRequest);
constexpr auto kReady = static_cast<uint16_t>(protocol::MessageType::kRenderResponse);
constexpr size_t kPixels = 2048 * 1024;
struct Request { uint32_t dpi, toast, work_width; };  // 0 candidates, 1 Chinese, 2 English, 3 voice (kCapVoice)
// 听写提示里图标和声波占的宽度，各含与名字的间隔（96 DPI 下的像素）
inline constexpr float kVoiceIcon = 26.0f, kVoiceWave = 117.0f;
struct Reply { GUID mapping; uint32_t visible, poll; };
static_assert(sizeof(Request) == 12 && sizeof(Reply) == 24);
struct Layout {
  uint32_t request, width, height, left, top, right, bottom;
  bool Valid() const {
    return width && height && width <= 8192 && height <= 8192 &&
           width * height <= kPixels && left < width && right < width - left &&
           top < height && bottom < height - top;
  }
};
// 场景的装置伸出候选框多远（像素），摆窗口时这一圈也不压住光标。
struct Reach { int32_t left, top, right, bottom; };
struct Surface {
  volatile DWORD sequence;
  Layout layout;
  uint32_t pixels[2][kPixels];
  Reach reach;  // 只能加在末尾：已打开的程序里可能还是旧的 TIP
};
static_assert(sizeof(Layout) == 28 && offsetof(Surface, pixels) == 32 &&
              offsetof(Surface, reach) == 32 + sizeof(uint32_t) * 2 * kPixels);
inline std::wstring Name(const GUID& id) {
  wchar_t buf[40]{};
  StringFromGUID2(id, buf, 40);
  return std::wstring(L"Local\\Suzu.Frame.") + buf;
}

// One writer. MemoryBarrier also prevents the compiler from reordering
// the private copy and the sequence checks on a read-only mapping.
inline void Publish(Surface& s, const Layout& layout, const void* data, const Reach& reach = {}) {
  const DWORD next = s.sequence + 2;
  s.sequence = next - 1;
  MemoryBarrier();
  s.layout = layout;
  s.reach = reach;
  if (data && layout.Valid())
    memcpy(s.pixels[(next >> 1) & 1], data, layout.width * layout.height * 4);
  MemoryBarrier();
  s.sequence = next;
}
template<class Allocate>
bool Copy(const Surface& s, DWORD& last, uint32_t request, Layout& out, Allocate allocate,
          Reach* reach = nullptr) {
  DWORD seq = s.sequence;
  if ((seq & 1) || seq == last) return false;
  MemoryBarrier();
  Layout l = s.layout;
  if (l.request != request || !l.Valid()) return false;
  void* dst = allocate(l.width, l.height);
  if (!dst) return false;
  memcpy(dst, s.pixels[(seq >> 1) & 1], l.width * l.height * 4);
  const Reach around = s.reach;
  MemoryBarrier();
  if (seq != s.sequence) return false;
  if (reach) *reach = around;
  last = seq;
  out = l;
  return true;
}
}  // namespace suzu::win::render
