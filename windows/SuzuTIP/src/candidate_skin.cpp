#include "candidate_skin.h"

#include <algorithm>
#include <cmath>

#include <suzu/win/skin/skin_codec.h>
#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

constexpr size_t kMaxWidgetFrames = 240;
// 背景自动滚动的重画间隔（约 40 帧每秒）
constexpr UINT kScrollFrameMs = 25;
// 动图帧间隔太短时不追，至少隔这么久重画一次
constexpr UINT kMinFrameMs = 10;

template <typename T>
void SafeRelease(T*& p) noexcept {
  if (p != nullptr) {
    p->Release();
    p = nullptr;
  }
}

D2D1_COLOR_F ColorFromRgba(uint32_t rgba, float alpha_override = -1.0f) noexcept {
  const float a = alpha_override >= 0 ? alpha_override : (rgba & 0xFF) / 255.0f;
  return D2D1::ColorF(((rgba >> 24) & 0xFF) / 255.0f, ((rgba >> 16) & 0xFF) / 255.0f,
                      ((rgba >> 8) & 0xFF) / 255.0f, a);
}

// 取整到像素，相邻的图片段首尾相接，不留缝
D2D1_RECT_F Snap(float l, float t, float r, float b) noexcept {
  return D2D1::RectF(std::round(l), std::round(t), std::round(r), std::round(b));
}

D2D1_BITMAP_INTERPOLATION_MODE Interp(bool pixelated) noexcept {
  return pixelated ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                   : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
}

uint8_t Premul(uint8_t c, uint8_t a) noexcept {
  return static_cast<uint8_t>((static_cast<unsigned>(c) * a + 127) / 255);
}

}  // namespace

CandidateSkin::~CandidateSkin() {
  ReleaseDeviceResources();
}

void CandidateSkin::Reset(Image& img) noexcept {
  SafeRelease(img.bitmap);
  img.path.clear();
  img.mtime = FILETIME{};
  img.w = 0;
  img.h = 0;
  img.frames.clear();
  img.delays.clear();
  img.bitmap_frame = 0;
}

bool CandidateSkin::Load(Image& img, const std::wstring& path, size_t max_frames) {
  const bool had = !img.frames.empty();
  if (path.empty()) {
    Reset(img);
    return had;
  }
  WIN32_FILE_ATTRIBUTE_DATA attr{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) {
    Reset(img);
    return had;
  }
  if (img.path == path && CompareFileTime(&img.mtime, &attr.ftLastWriteTime) == 0) {
    return false;   // 同一张图（解码失败的也不反复重试）
  }
  Reset(img);
  img.path = path;
  img.mtime = attr.ftLastWriteTime;
  ::suzu::win::skin::Animation anim;
  if (!::suzu::win::skin::DecodeFile(path, anim, max_frames) || anim.width <= 0 ||
      anim.height <= 0) {
    return had;
  }
  const size_t bytes = static_cast<size_t>(anim.width) * anim.height * 4;
  for (size_t i = 0; i < anim.frames.size(); ++i) {
    const std::vector<uint8_t>& src = anim.frames[i];
    if (src.size() < bytes) break;
    // RGBA 直通透明度 → D2D 要的 BGRA 预乘
    std::vector<uint8_t> dst(bytes);
    for (size_t p = 0; p < bytes; p += 4) {
      const uint8_t a = src[p + 3];
      dst[p] = Premul(src[p + 2], a);
      dst[p + 1] = Premul(src[p + 1], a);
      dst[p + 2] = Premul(src[p], a);
      dst[p + 3] = a;
    }
    img.frames.push_back(std::move(dst));
    img.delays.push_back(i < anim.delays.size() ? anim.delays[i] : 0.1);
  }
  if (img.frames.empty()) return had;
  img.w = anim.width;
  img.h = anim.height;
  return true;
}

bool CandidateSkin::Sync(const AppearanceConfig& cfg, const std::wstring& user_dir) {
  if (!cfg.decorations_enabled || user_dir.empty()) {
    const bool had = HasBackground() || HasWidget() || HasFrame();
    Reset(background_);
    Reset(widget_);
    Reset(frame_source_);
    for (Image& p : pieces_) Reset(p);
    sliced_ = false;
    slice_ = {-1, -1, -1, -1};
    return had;
  }
  const std::wstring dir = ::suzu::win::skin::SkinsDir(user_dir);
  // 外观里只记文件名；带路径或不合规的名字一律不认，防止指到 skins 以外
  auto path_for = [&](const std::string& name) -> std::wstring {
    std::wstring w;
    if (name.empty() || !::suzu::win::skin::IsValidSkinName(name) ||
        !transport::Utf8ToWide(name, w) || w.empty()) {
      return {};
    }
    return dir + L"\\" + w;
  };
  bool changed = Load(background_, path_for(cfg.background_image), 1);
  changed = Load(widget_, path_for(cfg.widget_image), kMaxWidgetFrames) || changed;
  if (cfg.frame_pieces_mode) {
    if (sliced_) {
      Reset(frame_source_);
      for (Image& p : pieces_) Reset(p);
      sliced_ = false;
      slice_ = {-1, -1, -1, -1};
      changed = true;
    }
    for (int i = 0; i < kFramePieceCount; ++i) {
      changed = Load(pieces_[i], path_for(cfg.frame_pieces[i]), 1) || changed;
    }
  } else {
    const bool src = Load(frame_source_, path_for(cfg.frame_image), 1);
    const std::array<int, 4> slice{cfg.frame_slice_top, cfg.frame_slice_right,
                                   cfg.frame_slice_bottom, cfg.frame_slice_left};
    if (src || !sliced_ || slice != slice_) {
      slice_ = slice;
      SliceFrame(cfg);
      sliced_ = true;
      changed = true;
    }
  }
  return changed;
}

void CandidateSkin::SliceFrame(const AppearanceConfig& cfg) {
  for (Image& p : pieces_) Reset(p);
  if (frame_source_.frames.empty()) return;
  const int w = frame_source_.w;
  const int h = frame_source_.h;
  const auto rects = skin::SliceRects(w, h, cfg.frame_slice_top, cfg.frame_slice_right,
                                      cfg.frame_slice_bottom, cfg.frame_slice_left);
  const std::vector<uint8_t>& src = frame_source_.frames[0];
  for (int i = 0; i < kFramePieceCount; ++i) {
    const skin::PixelRect& r = rects[i];
    if (r.w <= 0 || r.h <= 0) continue;
    std::vector<uint8_t> dst(static_cast<size_t>(r.w) * r.h * 4);
    for (int y = 0; y < r.h; ++y) {
      const size_t from = (static_cast<size_t>(r.y + y) * w + r.x) * 4;
      std::copy_n(src.begin() + static_cast<ptrdiff_t>(from), static_cast<size_t>(r.w) * 4,
                  dst.begin() + static_cast<ptrdiff_t>(static_cast<size_t>(y) * r.w * 4));
    }
    Image& piece = pieces_[i];
    piece.w = r.w;
    piece.h = r.h;
    piece.frames.push_back(std::move(dst));
    piece.delays.push_back(0.1);
  }
}

void CandidateSkin::ReleaseDeviceResources() noexcept {
  SafeRelease(background_.bitmap);
  SafeRelease(widget_.bitmap);
  SafeRelease(frame_source_.bitmap);
  for (Image& p : pieces_) SafeRelease(p.bitmap);
  for (ShadowCache& c : shadows_) SafeRelease(c.bitmap);
  owner_ = nullptr;
}

void CandidateSkin::EnsureOwner(ID2D1RenderTarget* rt) noexcept {
  if (rt != owner_) {
    ReleaseDeviceResources();
    owner_ = rt;
  }
}

ID2D1Bitmap* CandidateSkin::BitmapFor(ID2D1RenderTarget* rt, Image& img, size_t frame) {
  EnsureOwner(rt);
  if (frame >= img.frames.size() || img.w <= 0 || img.h <= 0) return nullptr;
  const std::vector<uint8_t>& data = img.frames[frame];
  const UINT32 pitch = static_cast<UINT32>(img.w) * 4;
  if (img.bitmap == nullptr) {
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(img.w),
                                            static_cast<UINT32>(img.h)),
                                data.data(), pitch, &props, &img.bitmap))) {
      img.bitmap = nullptr;
      return nullptr;
    }
    img.bitmap_frame = frame;
  } else if (img.bitmap_frame != frame) {
    // 动图只留一张位图，换帧时把像素拷进去
    if (SUCCEEDED(img.bitmap->CopyFromMemory(nullptr, data.data(), pitch))) {
      img.bitmap_frame = frame;
    }
  }
  return img.bitmap;
}

bool CandidateSkin::HasFrame() const noexcept {
  for (const Image& p : pieces_) {
    if (!p.frames.empty()) return true;
  }
  return false;
}

bool CandidateSkin::BackgroundScrolls(const AppearanceConfig& cfg) const noexcept {
  return HasBackground() && cfg.background_fit == SkinFit::kHeight && cfg.background_scroll &&
         cfg.background_scroll_speed > 0;
}

skin::RectF CandidateSkin::FrameCanvas(const AppearanceConfig& cfg, float box_w, float box_h,
                                       float scale) const {
  skin::RectF canvas{0, 0, box_w, box_h};
  for (int i = 0; i < kFramePieceCount; ++i) {
    const Image& img = pieces_[i];
    if (img.frames.empty()) continue;
    canvas = skin::Union(
        canvas, skin::FramePieceRect(static_cast<FramePiece>(i), static_cast<float>(img.w),
                                     static_cast<float>(img.h), cfg.frame_parts[i], box_w,
                                     box_h, scale));
  }
  return skin::RectF{std::floor(canvas.left), std::floor(canvas.top), std::ceil(canvas.right),
                     std::ceil(canvas.bottom)};
}

bool CandidateSkin::WidgetRect(const AppearanceConfig& cfg, float box_w, float scale,
                               skin::RectF& out) const {
  if (!HasWidget()) return false;
  const float h = std::round(cfg.widget_size * scale);
  const float w = std::round(skin::WidgetWidth(widget_.w, widget_.h, cfg.widget_size) * scale);
  if (w <= 0 || h <= 0) return false;
  const skin::RectF r = skin::WidgetRect(box_w, w, h, cfg.widget_anchor, cfg.widget_x * scale,
                                         cfg.widget_y * scale);
  const float left = std::round(r.left);
  const float top = std::round(r.top);
  out = skin::RectF{left, top, left + w, top + h};
  return true;
}

void CandidateSkin::DrawBackground(ID2D1RenderTarget* rt, const AppearanceConfig& cfg,
                                   float box_w, float box_h, double elapsed_s, float scale) {
  ID2D1Bitmap* bmp = BitmapFor(rt, background_, 0);
  if (bmp == nullptr) return;
  const D2D1_BITMAP_INTERPOLATION_MODE mode = Interp(cfg.background_pixelated);
  const float iw = static_cast<float>(background_.w);
  const float ih = static_cast<float>(background_.h);
  switch (cfg.background_fit) {
    case SkinFit::kFill:
    case SkinFit::kFit: {
      const skin::RectF r =
          skin::AspectRect(box_w, box_h, iw, ih, cfg.background_fit == SkinFit::kFill);
      const D2D1_RECT_F dst = Snap(r.left, r.top, r.right, r.bottom);
      rt->DrawBitmap(bmp, &dst, 1.0f, mode, nullptr);
      break;
    }
    case SkinFit::kTile: {
      // 平铺：图片按原始像素大小从候选框左上角铺起
      const D2D1_BITMAP_BRUSH_PROPERTIES bbp =
          D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, mode);
      ID2D1BitmapBrush* brush = nullptr;
      if (SUCCEEDED(rt->CreateBitmapBrush(bmp, &bbp, nullptr, &brush)) && brush != nullptr) {
        const D2D1_RECT_F all = D2D1::RectF(0, 0, box_w, box_h);
        rt->FillRectangle(&all, brush);
        brush->Release();
      }
      break;
    }
    case SkinFit::kHeight: {
      skin::Strip st;
      const bool scroll = BackgroundScrolls(cfg);
      if (!skin::BackgroundStrip(box_w, box_h, iw, ih, cfg.background_pixelated,
                                 cfg.background_align, cfg.background_repeat, scroll, st)) {
        break;
      }
      float shift = scroll ? skin::ScrollOffset(elapsed_s, cfg.background_scroll_speed * scale,
                                                st.tile_w)
                           : 0.0f;
      if (cfg.background_pixelated) shift = std::round(shift);
      for (int i = 0; i < st.count; ++i) {
        const float x0 = st.first_x - shift + st.tile_w * static_cast<float>(i);
        const D2D1_RECT_F dst = Snap(x0, st.y, x0 + st.tile_w, st.y + st.tile_h);
        rt->DrawBitmap(bmp, &dst, 1.0f, mode, nullptr);
      }
      break;
    }
  }
  if (cfg.background_mask_opacity > 0) {
    // 蒙版盖在图片上面，压暗或提亮
    ID2D1SolidColorBrush* mask = nullptr;
    if (SUCCEEDED(rt->CreateSolidColorBrush(
            ColorFromRgba(cfg.background_mask_color, cfg.background_mask_opacity), &mask))) {
      const D2D1_RECT_F all = D2D1::RectF(0, 0, box_w, box_h);
      rt->FillRectangle(&all, mask);
      mask->Release();
    }
  }
}

void CandidateSkin::DrawFrame(ID2D1RenderTarget* rt, const AppearanceConfig& cfg, float box_w,
                              float box_h, float scale) {
  // 先画四边，再画四角盖住接缝，与 Mac 相同
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < kFramePieceCount; ++i) {
      const FramePiece piece = static_cast<FramePiece>(i);
      if (IsCornerPiece(piece) != (pass == 1)) continue;
      Image& img = pieces_[i];
      ID2D1Bitmap* bmp = BitmapFor(rt, img, 0);
      if (bmp == nullptr) continue;
      const FramePart& part = cfg.frame_parts[i];
      const D2D1_BITMAP_INTERPOLATION_MODE mode = Interp(part.pixelated);
      const skin::RectF r =
          skin::FramePieceRect(piece, static_cast<float>(img.w), static_cast<float>(img.h), part,
                               box_w, box_h, scale);
      const D2D1_RECT_F span = Snap(r.left, r.top, r.right, r.bottom);
      if (pass == 1) {
        rt->DrawBitmap(bmp, &span, 1.0f, mode, nullptr);
        continue;
      }
      const bool horizontal = piece == FramePiece::kTop || piece == FramePiece::kBottom;
      const float length =
          static_cast<float>(horizontal ? img.w : img.h) * part.scale * scale;
      const float along = horizontal ? span.right - span.left : span.bottom - span.top;
      rt->PushAxisAlignedClip(&span, D2D1_ANTIALIAS_MODE_ALIASED);
      for (const skin::EdgeRun& run : skin::FrameRuns(along, length, part.edge, part.pixelated)) {
        const D2D1_RECT_F dst =
            horizontal ? Snap(span.left + run.start, span.top, span.left + run.start + run.length,
                              span.bottom)
                       : Snap(span.left, span.top + run.start, span.right,
                              span.top + run.start + run.length);
        rt->DrawBitmap(bmp, &dst, 1.0f, mode, nullptr);
      }
      rt->PopAxisAlignedClip();
    }
  }
}

void CandidateSkin::DrawWidget(ID2D1RenderTarget* rt, const AppearanceConfig& cfg,
                               const skin::RectF& rect, double elapsed_s) {
  double next = 0;
  const size_t frame = skin::AnimationFrameAt(widget_.delays, elapsed_s, next);
  ID2D1Bitmap* bmp = BitmapFor(rt, widget_, frame);
  if (bmp == nullptr) return;
  const D2D1_RECT_F dst = D2D1::RectF(rect.left, rect.top, rect.right, rect.bottom);
  rt->DrawBitmap(bmp, &dst, 1.0f, Interp(cfg.widget_pixelated), nullptr);
}

void CandidateSkin::DrawShadow(ID2D1RenderTarget* rt, int slot, const skin::RectF& shape,
                               float corner, float sigma, uint32_t color, float dx, float dy) {
  if (slot < 0 || slot >= static_cast<int>(shadows_.size()) || (color & 0xFF) == 0) return;
  const int sw = static_cast<int>(std::lround(shape.Width()));
  const int sh = static_cast<int>(std::lround(shape.Height()));
  if (sw <= 0 || sh <= 0) return;
  EnsureOwner(rt);
  ShadowCache& c = shadows_[slot];
  const std::array<int, 3> radii = skin::BoxBlurRadii(sigma);
  const int pad = radii[0] + radii[1] + radii[2] + 1;
  const float rc = std::clamp(corner, 0.0f, std::min(sw, sh) * 0.5f);
  // 蒙版只生成够用的大小，宽高变了（每次按键都可能变）多半不用重算
  const int mw = skin::ShadowMaskSpan(sw, rc, pad);
  const int mh = skin::ShadowMaskSpan(sh, rc, pad);
  if (c.shape_w != mw || c.shape_h != mh || c.corner != rc || c.sigma != sigma ||
      c.color != color) {
    SafeRelease(c.bitmap);
    int mask_pad = 0;
    const std::vector<uint8_t> mask = skin::BlurredRoundedRectMask(mw, mh, rc, sigma, mask_pad);
    c.shape_w = mw;
    c.shape_h = mh;
    c.corner = rc;
    c.sigma = sigma;
    c.color = color;
    c.pad = mask_pad;
    c.mask_w = mw + 2 * mask_pad;
    c.mask_h = mh + 2 * mask_pad;
    c.bgra.assign(mask.size() * 4, 0);
    const unsigned ca = color & 0xFF;
    const uint8_t cr = static_cast<uint8_t>(color >> 24);
    const uint8_t cg = static_cast<uint8_t>(color >> 16);
    const uint8_t cb = static_cast<uint8_t>(color >> 8);
    for (size_t i = 0; i < mask.size(); ++i) {
      const uint8_t a = static_cast<uint8_t>((mask[i] * ca + 127) / 255);
      c.bgra[i * 4] = Premul(cb, a);
      c.bgra[i * 4 + 1] = Premul(cg, a);
      c.bgra[i * 4 + 2] = Premul(cr, a);
      c.bgra[i * 4 + 3] = a;
    }
  }
  if (c.mask_w <= 0 || c.mask_h <= 0) return;
  if (c.bitmap == nullptr) {
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(rt->CreateBitmap(
            D2D1::SizeU(static_cast<UINT32>(c.mask_w), static_cast<UINT32>(c.mask_h)),
            c.bgra.data(), static_cast<UINT32>(c.mask_w) * 4, &props, &c.bitmap))) {
      c.bitmap = nullptr;
      return;
    }
  }
  // 九宫格贴图：中间一列（行）拉伸到实际宽（高）
  struct Seg {
    float src0, src1, dst0, dst1;
  };
  auto segments = [](int mask, int extra, Seg* out) -> int {
    if (extra <= 0) {
      out[0] = Seg{0, static_cast<float>(mask), 0, static_cast<float>(mask)};
      return 1;
    }
    const float m = static_cast<float>(mask);
    const float cx = static_cast<float>(mask / 2);
    const float e = static_cast<float>(extra);
    out[0] = Seg{0, cx, 0, cx};
    out[1] = Seg{cx, cx + 1, cx, cx + 1 + e};
    out[2] = Seg{cx + 1, m, cx + 1 + e, m + e};
    return 3;
  };
  Seg cols[3];
  Seg rows[3];
  const int nc = segments(c.mask_w, sw - c.shape_w, cols);
  const int nr = segments(c.mask_h, sh - c.shape_h, rows);
  const float x0 = std::round(shape.left + dx) - static_cast<float>(c.pad);
  const float y0 = std::round(shape.top + dy) - static_cast<float>(c.pad);
  for (int ri = 0; ri < nr; ++ri) {
    for (int ci = 0; ci < nc; ++ci) {
      const D2D1_RECT_F src = D2D1::RectF(cols[ci].src0, rows[ri].src0, cols[ci].src1,
                                          rows[ri].src1);
      const D2D1_RECT_F dst = D2D1::RectF(x0 + cols[ci].dst0, y0 + rows[ri].dst0,
                                          x0 + cols[ci].dst1, y0 + rows[ri].dst1);
      rt->DrawBitmap(c.bitmap, &dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                     &src);
    }
  }
}

UINT CandidateSkin::NextFrameDelayMs(bool scrolling, bool widget_shown,
                                     double elapsed_s) const {
  UINT ms = scrolling ? kScrollFrameMs : 0;
  if (widget_shown && widget_.frames.size() > 1) {
    double next = 0;
    skin::AnimationFrameAt(widget_.delays, elapsed_s, next);
    if (next > 0) {
      const UINT w = std::max(kMinFrameMs, static_cast<UINT>(std::ceil(next * 1000.0)));
      ms = ms == 0 ? w : std::min(ms, w);
    }
  }
  return ms;
}

void DrawPanelBorder(ID2D1Factory* factory, ID2D1RenderTarget* rt, ID2D1Brush* brush,
                     const AppearanceConfig& cfg, float w, float h, float radius, float scale) {
  float t = 0, r = 0, b = 0, l = 0;
  cfg.BorderInsets(t, r, b, l);
  t *= scale;
  r *= scale;
  b *= scale;
  l *= scale;
  const float widest = std::max(std::max(t, r), std::max(b, l));
  if (factory == nullptr || !(widest > 0) || w <= 0 || h <= 0) return;
  const float outer_r = std::min(radius, std::min(w, h) * 0.5f);
  ID2D1RoundedRectangleGeometry* outer = nullptr;
  ID2D1RoundedRectangleGeometry* inner = nullptr;
  const D2D1_ROUNDED_RECT outer_rect =
      D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), outer_r, outer_r);
  if (FAILED(factory->CreateRoundedRectangleGeometry(&outer_rect, &outer))) return;
  const float iw = w - l - r;
  const float ih = h - t - b;
  if (iw > 0 && ih > 0) {
    const float ir = std::max(0.0f, std::min(outer_r - widest, std::min(iw, ih) * 0.5f));
    const D2D1_ROUNDED_RECT inner_rect = D2D1::RoundedRect(D2D1::RectF(l, t, w - r, h - b), ir, ir);
    if (FAILED(factory->CreateRoundedRectangleGeometry(&inner_rect, &inner))) inner = nullptr;
  }
  ID2D1Geometry* parts[2] = {outer, inner};
  ID2D1GeometryGroup* group = nullptr;
  if (SUCCEEDED(factory->CreateGeometryGroup(D2D1_FILL_MODE_ALTERNATE, parts,
                                             inner != nullptr ? 2u : 1u, &group))) {
    rt->FillGeometry(group, brush, nullptr);
    group->Release();
  }
  SafeRelease(inner);
  SafeRelease(outer);
}

PanelClip::PanelClip(ID2D1Factory* factory, ID2D1RenderTarget* rt, float w, float h,
                     float radius)
    : rt_(rt) {
  if (factory == nullptr || rt == nullptr) return;
  const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), radius, radius);
  if (FAILED(factory->CreateRoundedRectangleGeometry(&rr, &geometry_))) {
    geometry_ = nullptr;
    return;
  }
  if (FAILED(rt->CreateLayer(nullptr, &layer_))) {
    layer_ = nullptr;
    return;
  }
  const D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters(D2D1::InfiniteRect(), geometry_);
  rt->PushLayer(&params, layer_);
}

PanelClip::~PanelClip() {
  if (layer_ != nullptr) {
    rt_->PopLayer();
    layer_->Release();
  }
  SafeRelease(geometry_);
}

}  // namespace suzu::win::tip
