// 候选框图片的编解码。WIC 负责单帧解码和 PNG 编码；APNG 的帧控制块、GIF 的帧合成自己处理，
// 写出的 APNG 与 Mac（ImageIO）互读。
#include "suzu/win/skin/skin_codec.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <propidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>

namespace suzu::win::skin {

namespace {

using Microsoft::WRL::ComPtr;

constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
constexpr uint32_t kMaxSide = 16384;
constexpr size_t kMaxTotalPixels = 100'000'000;   // 所有帧合计，约 400 MB
constexpr size_t kMaxFileBytes = 256u << 20;
constexpr size_t kIdatSplit = 1u << 20;           // 写出时每个 IDAT/fdAT 块最多 1 MiB

// 本线程没初始化 COM 时临时初始化；已是 STA 时（RPC_E_CHANGED_MODE）直接用
class ComScope {
 public:
  ComScope() : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
  ~ComScope() {
    if (SUCCEEDED(hr_)) CoUninitialize();
  }
  ComScope(const ComScope&) = delete;
  ComScope& operator=(const ComScope&) = delete;

 private:
  HRESULT hr_;
};

ComPtr<IWICImagingFactory> CreateFactory() {
  ComPtr<IWICImagingFactory> f;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) {
    return nullptr;
  }
  return f;
}

uint32_t Be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint16_t Be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

void PutBe32(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back(static_cast<uint8_t>(x >> 24));
  v.push_back(static_cast<uint8_t>(x >> 16));
  v.push_back(static_cast<uint8_t>(x >> 8));
  v.push_back(static_cast<uint8_t>(x));
}

void PutBe16(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back(static_cast<uint8_t>(x >> 8));
  v.push_back(static_cast<uint8_t>(x));
}

uint32_t Crc32(const uint8_t* data, size_t n) {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      t[i] = c;
    }
    return t;
  }();
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; i++) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

// 写一个 PNG 块：长度、类型、数据、CRC（覆盖类型和数据）
void PutChunk(std::vector<uint8_t>& out, const char* type, const uint8_t* data, size_t n) {
  PutBe32(out, static_cast<uint32_t>(n));
  const size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  if (n > 0) out.insert(out.end(), data, data + n);
  PutBe32(out, Crc32(out.data() + start, n + 4));
}

struct Chunk {
  std::string type;
  const uint8_t* data = nullptr;
  uint32_t size = 0;
};

bool IsPng(const uint8_t* p, size_t n) { return n >= 8 && std::memcmp(p, kPngSig, 8) == 0; }

// 拆 PNG 块（不校验 CRC，交给 WIC）。第一块须是 13 字节的 IHDR
bool ParseChunks(const uint8_t* p, size_t n, std::vector<Chunk>& out) {
  out.clear();
  if (!IsPng(p, n)) return false;
  size_t i = 8;
  while (i + 12 <= n) {
    const uint32_t len = Be32(p + i);
    if (len > n - i - 12) return false;
    Chunk c;
    c.type.assign(reinterpret_cast<const char*>(p + i + 4), 4);
    c.data = p + i + 8;
    c.size = len;
    out.push_back(c);
    i += 12 + size_t(len);
    if (out.back().type == "IEND") break;
  }
  return !out.empty() && out[0].type == "IHDR" && out[0].size == 13;
}

bool CreateDecoder(IWICImagingFactory* f, const uint8_t* data, size_t size, ComPtr<IWICBitmapDecoder>& dec) {
  if (size == 0 || size > kMaxFileBytes) return false;
  ComPtr<IWICStream> stream;
  if (FAILED(f->CreateStream(&stream))) return false;
  if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size)))) return false;
  return SUCCEEDED(f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec));
}

struct EffectiveLimits {
  uint32_t max_w = kMaxSide;
  uint32_t max_h = kMaxSide;
  size_t max_pixels = kMaxTotalPixels;
};

EffectiveLimits ClampLimits(const DecodeLimits& lim) noexcept {
  EffectiveLimits out;
  out.max_w = lim.max_width > 0 ? std::min<uint32_t>(static_cast<uint32_t>(lim.max_width), kMaxSide) : kMaxSide;
  out.max_h = lim.max_height > 0 ? std::min<uint32_t>(static_cast<uint32_t>(lim.max_height), kMaxSide) : kMaxSide;
  out.max_pixels =
      lim.max_total_pixels > 0 ? std::min<size_t>(lim.max_total_pixels, kMaxTotalPixels) : kMaxTotalPixels;
  return out;
}

// 转成 RGBA（非预乘）
bool ToRgba(IWICBitmapSource* src, const EffectiveLimits& lim, int& w, int& h, std::vector<uint8_t>& out) {
  UINT uw = 0, uh = 0;
  if (FAILED(src->GetSize(&uw, &uh)) || uw == 0 || uh == 0 || uw > lim.max_w || uh > lim.max_h ||
      size_t(uw) * uh > lim.max_pixels) {
    return false;
  }
  ComPtr<IWICBitmapSource> conv;
  if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA, src, &conv))) return false;
  const UINT stride = uw * 4;
  out.assign(size_t(stride) * uh, 0);
  if (FAILED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(out.size()), out.data()))) return false;
  w = static_cast<int>(uw);
  h = static_cast<int>(uh);
  return true;
}

double NormalizeDelay(double d) { return (d < 0.02 || !std::isfinite(d)) ? 0.1 : d; }

// 按非预乘 alpha 做 source-over
void BlendOver(uint8_t* d, const uint8_t* s) {
  const int sa = s[3];
  if (sa == 0) return;
  if (sa == 255) {
    std::memcpy(d, s, 4);
    return;
  }
  const int da = d[3];
  const int oa = sa * 255 + da * (255 - sa);   // 输出 alpha × 255
  for (int c = 0; c < 3; c++) {
    d[c] = static_cast<uint8_t>((s[c] * sa * 255 + d[c] * da * (255 - sa) + oa / 2) / oa);
  }
  d[3] = static_cast<uint8_t>((oa + 127) / 255);
}

// 把一帧画到画布的 (x0, y0)，超出画布的部分丢掉
void DrawFrame(std::vector<uint8_t>& canvas, int cw, int ch, const std::vector<uint8_t>& img, int w, int h, int x0,
               int y0, bool over) {
  for (int y = 0; y < h; y++) {
    const int cy = y0 + y;
    if (cy < 0 || cy >= ch) continue;
    for (int x = 0; x < w; x++) {
      const int cx = x0 + x;
      if (cx < 0 || cx >= cw) continue;
      uint8_t* d = &canvas[(size_t(cy) * cw + cx) * 4];
      const uint8_t* s = &img[(size_t(y) * w + x) * 4];
      if (over) {
        BlendOver(d, s);
      } else {
        std::memcpy(d, s, 4);
      }
    }
  }
}

void ClearRect(std::vector<uint8_t>& canvas, int cw, int ch, int x0, int y0, int w, int h) {
  for (int y = std::max(0, y0); y < std::min(ch, y0 + h); y++) {
    for (int x = std::max(0, x0); x < std::min(cw, x0 + w); x++) {
      std::memset(&canvas[(size_t(y) * cw + x) * 4], 0, 4);
    }
  }
}

// 画布能存几帧；画布超限或一帧都放不下时为 0。帧太多时只取前面的
size_t FramesThatFit(int cw, int ch, const EffectiveLimits& lim) {
  if (cw <= 0 || ch <= 0 || uint32_t(cw) > lim.max_w || uint32_t(ch) > lim.max_h) return 0;
  const size_t pixels = size_t(cw) * size_t(ch);
  if (pixels == 0 || pixels > lim.max_pixels) return 0;
  return lim.max_pixels / pixels;
}

// ---- APNG ----

enum : uint8_t { kDisposeNone = 0, kDisposeBackground = 1, kDisposePrevious = 2 };
enum : uint8_t { kBlendSource = 0, kBlendOver = 1 };

struct ApngFrame {
  uint32_t w = 0, h = 0, x = 0, y = 0;
  uint16_t delay_num = 0, delay_den = 0;
  uint8_t dispose = 0, blend = 0;
  std::vector<uint8_t> data;   // 压缩数据（IDAT 或去掉序号的 fdAT）
};

// 有 acTL 时按 APNG 解码，is_apng 置真；没有时交给 WIC 当普通 PNG
bool DecodeApng(IWICImagingFactory* f, const std::vector<Chunk>& chunks, Animation& out, size_t max_frames,
                const EffectiveLimits& lim, bool& is_apng) {
  is_apng = false;
  for (const auto& c : chunks) {
    if (c.type == "IDAT") break;
    if (c.type == "acTL") is_apng = true;
  }
  if (!is_apng) return false;

  const uint8_t* ihdr = chunks[0].data;
  const int cw = static_cast<int>(std::min<uint32_t>(Be32(ihdr), kMaxSide + 1));
  const int ch = static_cast<int>(std::min<uint32_t>(Be32(ihdr + 4), kMaxSide + 1));
  const size_t fit = FramesThatFit(cw, ch, lim);
  if (fit == 0) return false;
  std::vector<const Chunk*> extras;   // 解码每帧都要带上的块：调色板、透明色
  std::vector<ApngFrame> frames;
  int cur = -1;
  for (const auto& c : chunks) {
    if (c.type == "PLTE" || c.type == "tRNS") {
      extras.push_back(&c);
    } else if (c.type == "fcTL" && c.size >= 26) {
      if (frames.size() >= max_frames) break;   // 前一帧的数据已经读全
      ApngFrame fr;
      fr.w = Be32(c.data + 4);
      fr.h = Be32(c.data + 8);
      fr.x = Be32(c.data + 12);
      fr.y = Be32(c.data + 16);
      fr.delay_num = Be16(c.data + 20);
      fr.delay_den = Be16(c.data + 22);
      fr.dispose = c.data[24];
      fr.blend = c.data[25];
      frames.push_back(std::move(fr));
      cur = static_cast<int>(frames.size()) - 1;
    } else if (c.type == "IDAT") {
      // 默认图像只有在 fcTL 之后才算第一帧
      if (cur >= 0) frames[cur].data.insert(frames[cur].data.end(), c.data, c.data + c.size);
    } else if (c.type == "fdAT" && c.size >= 4) {
      if (cur >= 0) frames[cur].data.insert(frames[cur].data.end(), c.data + 4, c.data + c.size);
    }
  }
  if (frames.empty()) return false;
  if (frames.size() > fit) frames.resize(fit);

  std::vector<uint8_t> canvas(size_t(cw) * ch * 4, 0);
  std::vector<uint8_t> saved;
  for (size_t i = 0; i < frames.size(); i++) {
    const ApngFrame& fr = frames[i];
    if (fr.w == 0 || fr.h == 0 || fr.w > kMaxSide || fr.h > kMaxSide || fr.data.empty()) break;
    // 单独拼成一张 PNG：IHDR 换成本帧尺寸
    std::vector<uint8_t> png(kPngSig, kPngSig + 8);
    uint8_t hdr[13];
    std::memcpy(hdr, ihdr, 13);
    hdr[0] = static_cast<uint8_t>(fr.w >> 24);
    hdr[1] = static_cast<uint8_t>(fr.w >> 16);
    hdr[2] = static_cast<uint8_t>(fr.w >> 8);
    hdr[3] = static_cast<uint8_t>(fr.w);
    hdr[4] = static_cast<uint8_t>(fr.h >> 24);
    hdr[5] = static_cast<uint8_t>(fr.h >> 16);
    hdr[6] = static_cast<uint8_t>(fr.h >> 8);
    hdr[7] = static_cast<uint8_t>(fr.h);
    PutChunk(png, "IHDR", hdr, 13);
    for (const Chunk* e : extras) PutChunk(png, e->type.c_str(), e->data, e->size);
    PutChunk(png, "IDAT", fr.data.data(), fr.data.size());
    PutChunk(png, "IEND", nullptr, 0);

    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (!CreateDecoder(f, png.data(), png.size(), dec) || FAILED(dec->GetFrame(0, &frame)) ||
        !ToRgba(frame.Get(), lim, w, h, rgba)) {
      break;
    }
    uint8_t dispose = fr.dispose;
    if (i == 0 && dispose == kDisposePrevious) dispose = kDisposeBackground;
    if (dispose == kDisposePrevious) saved = canvas;
    const int x0 = static_cast<int>(std::min<uint32_t>(fr.x, kMaxSide));
    const int y0 = static_cast<int>(std::min<uint32_t>(fr.y, kMaxSide));
    DrawFrame(canvas, cw, ch, rgba, w, h, x0, y0, fr.blend == kBlendOver);
    out.frames.push_back(canvas);
    const double den = fr.delay_den == 0 ? 100.0 : double(fr.delay_den);
    out.delays.push_back(NormalizeDelay(double(fr.delay_num) / den));
    if (dispose == kDisposeBackground) {
      ClearRect(canvas, cw, ch, x0, y0, w, h);
    } else if (dispose == kDisposePrevious) {
      canvas.swap(saved);
    }
  }
  if (out.frames.empty()) return false;
  out.width = cw;
  out.height = ch;
  return true;
}

// ---- GIF ----

UINT ReadMetaUInt(IWICMetadataQueryReader* r, const wchar_t* name, UINT def) {
  if (r == nullptr) return def;
  PROPVARIANT v;
  PropVariantInit(&v);
  UINT out = def;
  if (SUCCEEDED(r->GetMetadataByName(name, &v))) {
    if (v.vt == VT_UI1) {
      out = v.bVal;
    } else if (v.vt == VT_UI2) {
      out = v.uiVal;
    } else if (v.vt == VT_UI4) {
      out = v.ulVal;
    }
  }
  PropVariantClear(&v);
  return out;
}

bool DecodeGif(IWICBitmapDecoder* dec, Animation& out, size_t max_frames, const EffectiveLimits& lim) {
  UINT count = 0;
  if (FAILED(dec->GetFrameCount(&count)) || count == 0) return false;
  size_t n = std::min<size_t>(count, max_frames);
  ComPtr<IWICMetadataQueryReader> root;
  (void)dec->GetMetadataQueryReader(&root);
  int cw = static_cast<int>(ReadMetaUInt(root.Get(), L"/logscrdesc/Width", 0));
  int ch = static_cast<int>(ReadMetaUInt(root.Get(), L"/logscrdesc/Height", 0));
  if (cw > 0 && ch > 0 && FramesThatFit(cw, ch, lim) == 0) return false;
  std::vector<uint8_t> canvas, saved;
  for (UINT i = 0; i < n; i++) {
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(i, &frame))) break;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (!ToRgba(frame.Get(), lim, w, h, rgba)) break;
    ComPtr<IWICMetadataQueryReader> meta;
    (void)frame->GetMetadataQueryReader(&meta);
    const int x0 = static_cast<int>(ReadMetaUInt(meta.Get(), L"/imgdesc/Left", 0));
    const int y0 = static_cast<int>(ReadMetaUInt(meta.Get(), L"/imgdesc/Top", 0));
    const UINT disposal = ReadMetaUInt(meta.Get(), L"/grctlext/Disposal", 0);
    const UINT delay = ReadMetaUInt(meta.Get(), L"/grctlext/Delay", 0);   // 1/100 秒
    if (i == 0) {
      if (cw <= 0 || ch <= 0) {
        cw = x0 + w;
        ch = y0 + h;
      }
      const size_t fit = FramesThatFit(cw, ch, lim);
      if (fit == 0) return false;
      n = std::min(n, fit);
      canvas.assign(size_t(cw) * ch * 4, 0);
    }
    if (disposal == 3) saved = canvas;
    DrawFrame(canvas, cw, ch, rgba, w, h, x0, y0, true);
    out.frames.push_back(canvas);
    out.delays.push_back(NormalizeDelay(delay / 100.0));
    if (disposal == 2) {
      ClearRect(canvas, cw, ch, x0, y0, w, h);
    } else if (disposal == 3) {
      canvas.swap(saved);
    }
  }
  if (out.frames.empty()) return false;
  out.width = cw;
  out.height = ch;
  return true;
}

// 其他格式：WIC 给出的各帧尺寸相同时都要，停留时间按 0.1 秒
bool DecodeGeneric(IWICBitmapDecoder* dec, Animation& out, size_t max_frames, const EffectiveLimits& lim) {
  UINT count = 0;
  if (FAILED(dec->GetFrameCount(&count)) || count == 0) return false;
  size_t total = 0;
  for (UINT i = 0; i < count && out.frames.size() < max_frames; i++) {
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(i, &frame))) break;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (!ToRgba(frame.Get(), lim, w, h, rgba)) break;
    if (i == 0) {
      out.width = w;
      out.height = h;
    } else if (w != out.width || h != out.height) {
      break;
    }
    total += size_t(w) * h;
    if (total > lim.max_pixels) break;
    out.frames.push_back(std::move(rgba));
    out.delays.push_back(0.1);
  }
  return !out.frames.empty();
}

// ---- 编码 ----

bool EncodeFramePng(IWICImagingFactory* f, const uint8_t* rgba, int w, int h, std::vector<uint8_t>& png) {
  const size_t bytes = size_t(w) * h * 4;
  std::vector<uint8_t> bgra(rgba, rgba + bytes);
  for (size_t i = 0; i < bytes; i += 4) std::swap(bgra[i], bgra[i + 2]);

  ComPtr<IStream> stream;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;
  ComPtr<IWICBitmapEncoder> enc;
  if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
      FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
    return false;
  }
  ComPtr<IWICBitmapFrameEncode> frame;
  ComPtr<IPropertyBag2> props;
  if (FAILED(enc->CreateNewFrame(&frame, &props)) || FAILED(frame->Initialize(props.Get())) ||
      FAILED(frame->SetSize(static_cast<UINT>(w), static_cast<UINT>(h)))) {
    return false;
  }
  WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
  if (FAILED(frame->SetPixelFormat(&fmt)) || fmt != GUID_WICPixelFormat32bppBGRA) return false;
  if (FAILED(frame->WritePixels(static_cast<UINT>(h), static_cast<UINT>(w) * 4, static_cast<UINT>(bgra.size()),
                                bgra.data())) ||
      FAILED(frame->Commit()) || FAILED(enc->Commit())) {
    return false;
  }
  STATSTG st{};
  HGLOBAL mem = nullptr;
  if (FAILED(stream->Stat(&st, STATFLAG_NONAME)) || FAILED(GetHGlobalFromStream(stream.Get(), &mem))) return false;
  const size_t n = static_cast<size_t>(st.cbSize.QuadPart);
  if (n == 0 || n > GlobalSize(mem)) return false;
  const void* p = GlobalLock(mem);
  if (p == nullptr) return false;
  const uint8_t* b = static_cast<const uint8_t*>(p);
  png.assign(b, b + n);
  GlobalUnlock(mem);
  return true;
}

bool ValidAnimation(const Animation& a) {
  if (a.width <= 0 || a.height <= 0 || a.frames.empty() || uint32_t(a.width) > kMaxSide ||
      uint32_t(a.height) > kMaxSide) {
    return false;
  }
  const size_t bytes = size_t(a.width) * a.height * 4;
  for (const auto& f : a.frames) {
    if (f.size() != bytes) return false;
  }
  return true;
}

void PutSplit(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
  for (size_t i = 0; i < data.size(); i += kIdatSplit) {
    PutChunk(out, type, data.data() + i, std::min(kIdatSplit, data.size() - i));
  }
}

}  // namespace

bool DecodeBytes(const uint8_t* data, size_t size, Animation& out, size_t max_frames, const DecodeLimits& limits) {
  out = Animation{};
  if (data == nullptr || size == 0 || size > kMaxFileBytes) return false;
  if (max_frames == 0) max_frames = 1;
  const EffectiveLimits lim = ClampLimits(limits);
  try {
    ComScope com;
    ComPtr<IWICImagingFactory> f = CreateFactory();
    if (!f) return false;

    if (IsPng(data, size)) {
      std::vector<Chunk> chunks;
      if (ParseChunks(data, size, chunks)) {
        bool is_apng = false;
        const bool ok = DecodeApng(f.Get(), chunks, out, max_frames, lim, is_apng);
        if (is_apng) {
          if (ok) return true;
          out = Animation{};   // APNG 解坏了或超限：退回 WIC 读默认图像（同样受 limits 限制）
        }
      }
    }

    ComPtr<IWICBitmapDecoder> dec;
    if (!CreateDecoder(f.Get(), data, size, dec)) return false;
    GUID container{};
    bool ok = false;
    if (SUCCEEDED(dec->GetContainerFormat(&container)) && container == GUID_ContainerFormatGif) {
      ok = DecodeGif(dec.Get(), out, max_frames, lim);
    } else {
      ok = DecodeGeneric(dec.Get(), out, max_frames, lim);
    }
    if (!ok) out = Animation{};
    return ok;
  } catch (const std::bad_alloc&) {
    out = Animation{};
    return false;
  }
}

bool DecodeFile(const std::wstring& path, Animation& out, size_t max_frames, const DecodeLimits& limits) {
  out = Animation{};
  try {
    std::error_code ec;
    const auto size = std::filesystem::file_size(std::filesystem::path(path), ec);
    if (ec || size == 0 || size > kMaxFileBytes) return false;
    std::ifstream in(std::filesystem::path(path), std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return DecodeBytes(bytes.data(), bytes.size(), out, max_frames, limits);
  } catch (const std::bad_alloc&) {
    out = Animation{};
    return false;
  }
}

bool EncodePngBytes(const Animation& anim, std::vector<uint8_t>& out) {
  out.clear();
  if (!ValidAnimation(anim)) return false;
  ComScope com;
  ComPtr<IWICImagingFactory> f = CreateFactory();
  if (!f) return false;
  const size_t n = anim.frames.size();
  if (n == 1) return EncodeFramePng(f.Get(), anim.frames[0].data(), anim.width, anim.height, out);

  // 每帧先用 WIC 编成 PNG，取出 IDAT 数据，再拼成 APNG：
  // IHDR、acTL、首帧 IDAT 之前的附加块，然后每帧一个 fcTL，首帧数据放 IDAT，其余放 fdAT
  std::vector<uint8_t> ihdr;
  std::vector<std::vector<uint8_t>> extras;   // 首帧的附加块（整块，含长度和 CRC）
  std::vector<std::vector<uint8_t>> idats(n);
  for (size_t i = 0; i < n; i++) {
    std::vector<uint8_t> png;
    std::vector<Chunk> chunks;
    if (!EncodeFramePng(f.Get(), anim.frames[i].data(), anim.width, anim.height, png) ||
        !ParseChunks(png.data(), png.size(), chunks)) {
      return false;
    }
    const std::vector<uint8_t> hdr(chunks[0].data, chunks[0].data + 13);
    if (i == 0) {
      ihdr = hdr;
    } else if (hdr != ihdr) {
      return false;
    }
    bool seen_idat = false;
    for (const auto& c : chunks) {
      if (c.type == "IDAT") {
        seen_idat = true;
        idats[i].insert(idats[i].end(), c.data, c.data + c.size);
      } else if (i == 0 && !seen_idat && c.type != "IHDR" && c.type != "IEND" && c.type != "acTL" &&
                 c.type != "fcTL" && c.type != "fdAT") {
        std::vector<uint8_t> chunk;
        PutChunk(chunk, c.type.c_str(), c.data, c.size);
        extras.push_back(std::move(chunk));
      }
    }
    if (idats[i].empty()) return false;
  }

  out.assign(kPngSig, kPngSig + 8);
  PutChunk(out, "IHDR", ihdr.data(), ihdr.size());
  std::vector<uint8_t> actl;
  PutBe32(actl, static_cast<uint32_t>(n));
  PutBe32(actl, 0);   // 无限循环
  PutChunk(out, "acTL", actl.data(), actl.size());
  for (const auto& e : extras) out.insert(out.end(), e.begin(), e.end());
  uint32_t seq = 0;
  for (size_t i = 0; i < n; i++) {
    const double d = i < anim.delays.size() ? anim.delays[i] : 0.1;
    const long ms = (std::isfinite(d) && d > 0) ? std::lround(d * 1000.0) : 100;
    std::vector<uint8_t> fctl;
    PutBe32(fctl, seq++);
    PutBe32(fctl, static_cast<uint32_t>(anim.width));
    PutBe32(fctl, static_cast<uint32_t>(anim.height));
    PutBe32(fctl, 0);
    PutBe32(fctl, 0);
    PutBe16(fctl, static_cast<uint16_t>(std::clamp<long>(ms, 1, 65535)));
    PutBe16(fctl, 1000);
    fctl.push_back(kDisposeNone);
    fctl.push_back(kBlendSource);
    PutChunk(out, "fcTL", fctl.data(), fctl.size());
    if (i == 0) {
      PutSplit(out, "IDAT", idats[0]);
      continue;
    }
    const std::vector<uint8_t>& data = idats[i];
    for (size_t off = 0; off < data.size(); off += kIdatSplit) {
      const size_t len = std::min(kIdatSplit, data.size() - off);
      std::vector<uint8_t> fdat;
      fdat.reserve(len + 4);
      PutBe32(fdat, seq++);
      fdat.insert(fdat.end(), data.begin() + off, data.begin() + off + len);
      PutChunk(out, "fdAT", fdat.data(), fdat.size());
    }
  }
  PutChunk(out, "IEND", nullptr, 0);
  return true;
}

bool EncodePngFile(const std::wstring& path, const Animation& anim) {
  std::vector<uint8_t> bytes;
  if (!EncodePngBytes(anim, bytes)) return false;
  const std::wstring tmp = path + L".tmp";
  {
    std::ofstream out(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) {
      out.close();
      DeleteFileW(tmp.c_str());
      return false;
    }
  }
  if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    DeleteFileW(tmp.c_str());
    return false;
  }
  return true;
}

bool Resize(const Animation& in, int width, int height, Animation& out) {
  if (!ValidAnimation(in) || width <= 0 || height <= 0 || uint32_t(width) > kMaxSide ||
      uint32_t(height) > kMaxSide) {
    return false;
  }
  if (width == in.width && height == in.height) {
    out = in;
    return true;
  }
  ComScope com;
  ComPtr<IWICImagingFactory> f = CreateFactory();
  if (!f) return false;
  Animation res;
  res.width = width;
  res.height = height;
  res.delays = in.delays;
  res.delays.resize(in.frames.size(), 0.1);
  for (const auto& src : in.frames) {
    // 换成预乘的 BGRA 再缩放，透明处的颜色不会渗到边上
    std::vector<uint8_t> pm(src.size());
    for (size_t i = 0; i < src.size(); i += 4) {
      const int a = src[i + 3];
      pm[i] = static_cast<uint8_t>((src[i + 2] * a + 127) / 255);
      pm[i + 1] = static_cast<uint8_t>((src[i + 1] * a + 127) / 255);
      pm[i + 2] = static_cast<uint8_t>((src[i] * a + 127) / 255);
      pm[i + 3] = static_cast<uint8_t>(a);
    }
    ComPtr<IWICBitmap> bmp;
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(f->CreateBitmapFromMemory(static_cast<UINT>(in.width), static_cast<UINT>(in.height),
                                         GUID_WICPixelFormat32bppPBGRA, static_cast<UINT>(in.width) * 4,
                                         static_cast<UINT>(pm.size()), pm.data(), &bmp)) ||
        FAILED(f->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(bmp.Get(), static_cast<UINT>(width), static_cast<UINT>(height),
                                  WICBitmapInterpolationModeFant))) {
      return false;
    }
    std::vector<uint8_t> dst(size_t(width) * height * 4, 0);
    if (FAILED(scaler->CopyPixels(nullptr, static_cast<UINT>(width) * 4, static_cast<UINT>(dst.size()),
                                  dst.data()))) {
      return false;
    }
    for (size_t i = 0; i < dst.size(); i += 4) {
      const int a = dst[i + 3];
      const uint8_t b = dst[i], g = dst[i + 1], r = dst[i + 2];
      if (a == 0) {
        dst[i] = dst[i + 1] = dst[i + 2] = 0;
        continue;
      }
      dst[i] = static_cast<uint8_t>(std::min(255, (r * 255 + a / 2) / a));
      dst[i + 1] = static_cast<uint8_t>(std::min(255, (g * 255 + a / 2) / a));
      dst[i + 2] = static_cast<uint8_t>(std::min(255, (b * 255 + a / 2) / a));
    }
    res.frames.push_back(std::move(dst));
  }
  out = std::move(res);
  return true;
}

namespace {

constexpr float kPi = 3.14159265358979323846f;

const std::array<float, 256>& SrgbToLinearTable() {
  static const std::array<float, 256> lut = []() {
    std::array<float, 256> t{};
    for (int i = 0; i < 256; ++i) {
      const float s = static_cast<float>(i) / 255.0f;
      t[static_cast<size_t>(i)] =
          (s <= 0.04045f) ? (s / 12.92f) : std::pow((s + 0.055f) / 1.055f, 2.4f);
    }
    return t;
  }();
  return lut;
}

inline float LinearToSrgb(float l) noexcept {
  if (l <= 0.0f) return 0.0f;
  if (l >= 1.0f) return 1.0f;
  return (l <= 0.0031308f) ? (l * 12.92f) : (1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f);
}

inline float Lanczos3(float x) noexcept {
  x = std::fabs(x);
  if (x < 1e-6f) return 1.0f;
  if (x >= 3.0f) return 0.0f;
  const float pix = kPi * x;
  return (std::sin(pix) / pix) * (std::sin(pix / 3.0f) / (pix / 3.0f));
}

struct AxisWeights {
  std::vector<int> start;
  std::vector<int> count;
  std::vector<int> offset;
  std::vector<float> weights;
};

AxisWeights BuildLanczosWeights(int src_len, int dst_len) {
  AxisWeights aw;
  aw.start.resize(static_cast<size_t>(dst_len));
  aw.count.resize(static_cast<size_t>(dst_len));
  aw.offset.resize(static_cast<size_t>(dst_len));
  const float scale = (dst_len < src_len) ? (static_cast<float>(dst_len) / src_len) : 1.0f;
  const float support = 3.0f / scale;
  const float inv_scale = static_cast<float>(src_len) / dst_len;
  for (int i = 0; i < dst_len; ++i) {
    const float center = (static_cast<float>(i) + 0.5f) * inv_scale - 0.5f;
    const int left = std::max(0, static_cast<int>(std::floor(center - support)));
    const int right = std::min(src_len - 1, static_cast<int>(std::ceil(center + support)));
    aw.start[static_cast<size_t>(i)] = left;
    aw.count[static_cast<size_t>(i)] = right - left + 1;
    aw.offset[static_cast<size_t>(i)] = static_cast<int>(aw.weights.size());
    float sum = 0.0f;
    for (int j = left; j <= right; ++j) {
      const float w = Lanczos3((static_cast<float>(j) - center) * scale);
      aw.weights.push_back(w);
      sum += w;
    }
    if (std::fabs(sum) > 1e-6f) {
      const float inv = 1.0f / sum;
      for (int k = 0; k < aw.count[static_cast<size_t>(i)]; ++k) {
        aw.weights[static_cast<size_t>(aw.offset[static_cast<size_t>(i)] + k)] *= inv;
      }
    }
  }
  return aw;
}

}  // namespace

// 线性光预乘 Alpha 管线：
// PBGRA(sRGB预乘) -> 解预乘 -> sRGB->Linear -> Linear预乘 -> 可分离 Lanczos-3 缩放
// -> 透明边缘安全轻锐化(缩小时) -> 解预乘 -> Linear->sRGB -> D2D PBGRA(sRGB预乘)
bool ResizePbgra(const uint8_t* pbgra, int src_w, int src_h, int dst_w, int dst_h, std::vector<uint8_t>& out) {
  out.clear();
  if (pbgra == nullptr || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 ||
      uint32_t(src_w) > kMaxSide || uint32_t(src_h) > kMaxSide || uint32_t(dst_w) > kMaxSide ||
      uint32_t(dst_h) > kMaxSide) {
    return false;
  }
  try {
    const auto& lut = SrgbToLinearTable();
    const size_t src_n = static_cast<size_t>(src_w) * src_h;
    const size_t mid_n = static_cast<size_t>(dst_w) * src_h;
    const size_t dst_n = static_cast<size_t>(dst_w) * dst_h;

    // 1. sRGB 预乘 -> Linear 预乘（保证透明边缘缩放零黑/白边）
    std::vector<float> lin(src_n * 4);
    for (size_t i = 0; i < src_n; ++i) {
      const size_t p = i * 4;
      const uint8_t a8 = pbgra[p + 3];
      if (a8 == 0) {
        lin[p] = lin[p + 1] = lin[p + 2] = lin[p + 3] = 0.0f;
        continue;
      }
      const float af = static_cast<float>(a8) / 255.0f;
      const int sb = std::min(255, (static_cast<int>(pbgra[p + 0]) * 255 + a8 / 2) / a8);
      const int sg = std::min(255, (static_cast<int>(pbgra[p + 1]) * 255 + a8 / 2) / a8);
      const int sr = std::min(255, (static_cast<int>(pbgra[p + 2]) * 255 + a8 / 2) / a8);
      lin[p + 0] = lut[static_cast<size_t>(sb)] * af;
      lin[p + 1] = lut[static_cast<size_t>(sg)] * af;
      lin[p + 2] = lut[static_cast<size_t>(sr)] * af;
      lin[p + 3] = af;
    }

    // 2. 水平 Lanczos-3
    const AxisWeights wx = BuildLanczosWeights(src_w, dst_w);
    std::vector<float> mid(mid_n * 4);
    for (int y = 0; y < src_h; ++y) {
      const float* row = lin.data() + static_cast<size_t>(y) * src_w * 4;
      float* dst_row = mid.data() + static_cast<size_t>(y) * dst_w * 4;
      for (int x = 0; x < dst_w; ++x) {
        const int s0 = wx.start[static_cast<size_t>(x)];
        const int cnt = wx.count[static_cast<size_t>(x)];
        const float* w = wx.weights.data() + wx.offset[static_cast<size_t>(x)];
        float b = 0, g = 0, r = 0, a = 0;
        for (int k = 0; k < cnt; ++k) {
          const float wk = w[k];
          const float* sp = row + static_cast<size_t>(s0 + k) * 4;
          b += sp[0] * wk;
          g += sp[1] * wk;
          r += sp[2] * wk;
          a += sp[3] * wk;
        }
        a = std::clamp(a, 0.0f, 1.0f);
        dst_row[static_cast<size_t>(x) * 4 + 0] = std::clamp(b, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 1] = std::clamp(g, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 2] = std::clamp(r, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 3] = a;
      }
    }

    // 3. 垂直 Lanczos-3
    const AxisWeights wy = BuildLanczosWeights(src_h, dst_h);
    std::vector<float> res(dst_n * 4);
    for (int y = 0; y < dst_h; ++y) {
      const int s0 = wy.start[static_cast<size_t>(y)];
      const int cnt = wy.count[static_cast<size_t>(y)];
      const float* w = wy.weights.data() + wy.offset[static_cast<size_t>(y)];
      float* dst_row = res.data() + static_cast<size_t>(y) * dst_w * 4;
      for (int x = 0; x < dst_w; ++x) {
        float b = 0, g = 0, r = 0, a = 0;
        for (int k = 0; k < cnt; ++k) {
          const float wk = w[k];
          const float* sp = mid.data() + (static_cast<size_t>(s0 + k) * dst_w + x) * 4;
          b += sp[0] * wk;
          g += sp[1] * wk;
          r += sp[2] * wk;
          a += sp[3] * wk;
        }
        a = std::clamp(a, 0.0f, 1.0f);
        dst_row[static_cast<size_t>(x) * 4 + 0] = std::clamp(b, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 1] = std::clamp(g, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 2] = std::clamp(r, 0.0f, a);
        dst_row[static_cast<size_t>(x) * 4 + 3] = a;
      }
    }

    // 4. 缩小时做透明边缘安全的轻度 Unsharp Mask（按有效 Alpha 加权邻域，不碰 Alpha 通道）
    const bool downscaled = (dst_w < src_w || dst_h < src_h);
    constexpr float kSharpen = 0.30f;
    out.assign(dst_n * 4, 0);
    for (int y = 0; y < dst_h; ++y) {
      for (int x = 0; x < dst_w; ++x) {
        const size_t p = (static_cast<size_t>(y) * dst_w + x) * 4;
        const float a = res[p + 3];
        if (a <= 1e-4f) continue;
        float lb = res[p + 0] / a;
        float lg = res[p + 1] / a;
        float lr = res[p + 2] / a;
        if (downscaled && a > 0.05f) {
          float sb = 0, sg = 0, sr = 0, sa = 0;
          for (int dy = -1; dy <= 1; ++dy) {
            const int yy = std::clamp(y + dy, 0, dst_h - 1);
            const float wyk = (dy == 0) ? 2.0f : 1.0f;
            for (int dx = -1; dx <= 1; ++dx) {
              const int xx = std::clamp(x + dx, 0, dst_w - 1);
              const float k = wyk * ((dx == 0) ? 2.0f : 1.0f);
              const size_t q = (static_cast<size_t>(yy) * dst_w + xx) * 4;
              sb += res[q + 0] * k;
              sg += res[q + 1] * k;
              sr += res[q + 2] * k;
              sa += res[q + 3] * k;
            }
          }
          if (sa > 1e-4f) {
            const float inv_sa = 1.0f / sa;
            lb = std::clamp(lb + kSharpen * (lb - sb * inv_sa), 0.0f, 1.0f);
            lg = std::clamp(lg + kSharpen * (lg - sg * inv_sa), 0.0f, 1.0f);
            lr = std::clamp(lr + kSharpen * (lr - sr * inv_sa), 0.0f, 1.0f);
          }
        }
        // 5. Linear -> sRGB -> D2D 所需 sRGB 预乘 PBGRA
        const float srgb_b = LinearToSrgb(lb);
        const float srgb_g = LinearToSrgb(lg);
        const float srgb_r = LinearToSrgb(lr);
        out[p + 0] = static_cast<uint8_t>(std::lround(std::clamp(srgb_b * a, 0.0f, 1.0f) * 255.0f));
        out[p + 1] = static_cast<uint8_t>(std::lround(std::clamp(srgb_g * a, 0.0f, 1.0f) * 255.0f));
        out[p + 2] = static_cast<uint8_t>(std::lround(std::clamp(srgb_r * a, 0.0f, 1.0f) * 255.0f));
        out[p + 3] = static_cast<uint8_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
      }
    }
    return true;
  } catch (const std::bad_alloc&) {
    out.clear();
    return false;
  }
}

bool IsValidSkinName(std::string_view name) {
  if (name.empty() || name.size() > 180 || name.front() == '.' || name.find("..") != std::string_view::npos) {
    return false;
  }
  for (const char c : name) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
                    c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

std::wstring SkinsDir(const std::wstring& user_dir) {
  std::wstring dir = user_dir;
  while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
  return dir + L"\\skins";
}

}  // namespace suzu::win::skin
