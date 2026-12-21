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
struct Request { uint32_t dpi, toast, work_width; };  // 0 candidates, 1 Chinese, 2 English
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
struct Surface {
  volatile DWORD sequence;
  Layout layout;
  uint32_t pixels[2][kPixels];
};
static_assert(sizeof(Layout) == 28 && offsetof(Surface, pixels) == 32);
inline std::wstring Name(const GUID& id) {
  wchar_t buf[40]{};
  StringFromGUID2(id, buf, 40);
  return std::wstring(L"Local\\Suzu.Frame.") + buf;
}

// One writer. MemoryBarrier also prevents the compiler from reordering
// the private copy and the sequence checks on a read-only mapping.
inline void Publish(Surface& s, const Layout& layout, const void* data) {
  const DWORD next = s.sequence + 2;
  s.sequence = next - 1;
  MemoryBarrier();
  s.layout = layout;
  if (data && layout.Valid())
    memcpy(s.pixels[(next >> 1) & 1], data, layout.width * layout.height * 4);
  MemoryBarrier();
  s.sequence = next;
}
template<class Allocate>
bool Copy(const Surface& s, DWORD& last, uint32_t request, Layout& out, Allocate allocate) {
  DWORD seq = s.sequence;
  if ((seq & 1) || seq == last) return false;
  MemoryBarrier();
  Layout l = s.layout;
  if (l.request != request || !l.Valid()) return false;
  void* dst = allocate(l.width, l.height);
  if (!dst) return false;
  memcpy(dst, s.pixels[(seq >> 1) & 1], l.width * l.height * 4);
  MemoryBarrier();
  if (seq != s.sequence) return false;
  last = seq;
  out = l;
  return true;
}
}  // namespace suzu::win::render
