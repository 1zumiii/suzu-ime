#include "candidate_renderer.h"

// 场景要求像素化文字时，候选窗里的字和标记怎么画。规则见 suzu/render/pixel_text.h。

#include <dwrite_1.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <vector>

#include <suzu/win/transport/pipe_endpoint.h>

#include "candidate_window_helpers.h"

namespace suzu::win::tip {

namespace {

constexpr int kPad = 3;  // 小画布四周多留的格数

// 每个字都从整格开始，同一个字母在哪里都一样
void AlignToCells(IDWriteTextLayout* layout, UINT32 length, float gap) {
  std::vector<DWRITE_CLUSTER_METRICS> all(length);
  UINT32 count = 0;
  IDWriteTextLayout1* more = nullptr;
  if (length < 2 || FAILED(layout->GetClusterMetrics(all.data(), length, &count)) ||
      FAILED(layout->QueryInterface(__uuidof(IDWriteTextLayout1), reinterpret_cast<void**>(&more)))) return;
  float want = 0.0f, at = 0.0f;  // 原来的位置，和挪到整格以后的位置
  UINT32 from = 0;
  for (UINT32 i = 0; i < count; ++i) {
    const float lead = std::round(want + gap * 0.5f) - at, own = all[i].width - gap;
    more->SetCharacterSpacing(lead, 0.0f, 0.0f, {from, all[i].length});
    at += lead + own;
    want += all[i].width;
    from += all[i].length;
  }
  more->Release();
}

}  // namespace

const std::wstring& CandidateRenderer::FamilyOf(suzu::render::TextRole role) const {
  const std::wstring& own = appearance_.role_fonts[static_cast<size_t>(role)];
  return own.empty() ? format_family_ : own;
}

float CandidateRenderer::GridOf(suzu::render::TextRole role) {
  const std::wstring& family = FamilyOf(role);
  std::string name;
  transport::WideToUtf8(family, name);
  const float own = pixel::OwnGrid(name);
  if (own <= 0.0f || BundledFor(family) != nullptr) return own;
  UINT32 index = 0;
  BOOL exists = FALSE;   // 这台电脑上没有这款字体时，写出来的是别的字体
  return system_fonts_ != nullptr && SUCCEEDED(system_fonts_->FindFamilyName(family.c_str(), &index, &exists)) && exists ? own : 0.0f;
}

bool CandidateRenderer::EnsurePixelTarget(int w, int h) {
  if (pixel_bits_ != nullptr && w <= pixel_w_ && h <= pixel_h_) return true;
  const int wide = std::max({w, pixel_w_, 256}), high = std::max({h, pixel_h_, 64});
  ReleasePixelTarget();
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = wide;
  bi.bmiHeader.biHeight = -high;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  pixel_dc_ = CreateCompatibleDC(nullptr);
  pixel_bmp_ = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &pixel_bits_, nullptr, 0);
  const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
  if (pixel_dc_ == nullptr || pixel_bmp_ == nullptr || FAILED(d2d_->CreateDCRenderTarget(&props, &pixel_rt_))) {
    ReleasePixelTarget();
    return false;
  }
  pixel_old_ = SelectObject(pixel_dc_, pixel_bmp_);
  pixel_w_ = wide;
  pixel_h_ = high;
  // 按轮廓算每格盖住多少，不要字体微调和对比度
  IDWriteRenderingParams* params = nullptr;
  if (SUCCEEDED(dwrite_->CreateCustomRenderingParams(1.0f, 0.0f, 0.0f, DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_OUTLINE, &params))) {
    pixel_rt_->SetTextRenderingParams(params);
    params->Release();
  }
  pixel_rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  return true;
}

void CandidateRenderer::ReleasePixelTarget() noexcept {
  SafeRelease(pixel_rt_);
  if (pixel_dc_ != nullptr) {
    if (pixel_old_ != nullptr) SelectObject(pixel_dc_, pixel_old_);
    DeleteDC(pixel_dc_);
  }
  if (pixel_bmp_ != nullptr) DeleteObject(pixel_bmp_);
  pixel_dc_ = nullptr;
  pixel_bmp_ = nullptr;
  pixel_old_ = nullptr;
  pixel_bits_ = nullptr;
  pixel_w_ = pixel_h_ = 0;
}

bool CandidateRenderer::MakeBlocks(const suzu::render::DrawCommand& cmd, suzu::render::Rgba color, PixelBlock& out) {
  using suzu::render::TextRole;
  const bool drawn_marker = cmd.kind == suzu::render::DrawOpKind::kDrawMarker && cmd.marker_kind != suzu::render::MarkerKind::kCustom;
  const TextRole role = cmd.kind == suzu::render::DrawOpKind::kDrawMarker ? TextRole::kComment : cmd.text_role;
  const bool arrow = !drawn_marker && role == TextRole::kPager;
  // 箭头只有几笔、标记是图形，与候选文字用一样大的格子
  TextRole body = role;
  float body_px = cmd.font_size_px;
  if (arrow || drawn_marker) {
    for (const suzu::render::DrawCommand& c : render_session_.CurrentList().commands) {
      if (c.kind != suzu::render::DrawOpKind::kDrawText || c.text_role != TextRole::kCandidate) continue;
      body = TextRole::kCandidate;
      body_px = c.font_size_px;
      break;
    }
  }
  const float own = GridOf(body);
  const float unit = body_px / (own > 0.0f ? own : scene_->pixel_text);
  const float cell = pixel::CellSize(unit);
  if (cell <= 0.0f) return false;

  IDWriteTextLayout* layout = nullptr;
  float ox = kPad, oy = kPad;  // 排版的左上角在小画布里的位置
  int w = 0, h = 0;
  if (drawn_marker) {
    w = kPad * 2 + static_cast<int>(std::ceil(cmd.rect.Width() / unit));
    h = kPad * 2 + static_cast<int>(std::ceil(cmd.rect.Height() / unit));
    out.x = out.y = -static_cast<int>(std::lround(kPad * cell));
  } else {
    const CachedLayout* big = FindOrCreateLayout(render_session_.CurrentList().TextOf(cmd), role, cmd.font_size_px, cmd.font_weight);
    DWRITE_LINE_METRICS line{};
    UINT32 lines = 0;
    if (big == nullptr || big->layout == nullptr || FAILED(big->layout->GetLineMetrics(&line, 1, &lines)) || lines == 0) return false;
    std::wstring wide;
    transport::Utf8ToWide(std::string(render_session_.CurrentList().TextOf(cmd)), wide);
    suzu::render::TextMetrics m{};
    layout = BuildDWriteLayout(wide, role, cmd.font_size_px / unit, cmd.font_weight, m, unit);
    if (layout == nullptr) return false;
    if (!arrow) AlignToCells(layout, static_cast<UINT32>(wide.size()), appearance_.role_letter_spacing[static_cast<size_t>(role)] * scale_ / unit);
    DWRITE_TEXT_METRICS tm{};
    DWRITE_OVERHANG_METRICS ink{};
    if (FAILED(layout->GetMetrics(&tm)) || FAILED(layout->GetOverhangMetrics(&ink))) {
      layout->Release();
      return false;
    }
    const float left = -ink.left, right = layout->GetMaxWidth() + ink.right;
    const float top = -ink.top, bottom = layout->GetMaxHeight() + ink.bottom;
    const int base = kPad + static_cast<int>(std::ceil(std::max(0.0f, m.baseline - top)));  // 基线落在第几行
    ox = static_cast<float>(kPad) + std::ceil(std::max(0.0f, -left));
    w = static_cast<int>(ox) + kPad + static_cast<int>(std::ceil(std::max({0.0f, right, tm.width})));
    h = base + kPad + static_cast<int>(std::ceil(std::max(0.0f, bottom - m.baseline)));
    oy = static_cast<float>(base) - m.baseline;
    // 小图的基线对着原来的基线
    out.x = -static_cast<int>(std::lround(ox * cell));
    out.y = static_cast<int>(std::lround(line.baseline) - std::lround(static_cast<float>(base) * cell));
    if (arrow) {  // 尖和上下正中都落在格子上，左右两个才对称
      const float tip = wide == L"\u2039" ? left : right, mid = m.baseline - (top + bottom) * 0.5f;
      ox += std::round(tip) - tip;
      oy -= std::floor(mid) + 0.5f - mid;
    }
  }

  // 每格画成 n×n 个像素
  const auto draw = [&](int n, pixel::Block& to) {
    const int wide = w * n, high = h * n;
    if (wide > 4096 || high > 1024 || !EnsurePixelTarget(wide, high)) return false;
    const RECT rc{0, 0, wide, high};
    ID2D1SolidColorBrush* brush = nullptr;
    if (FAILED(pixel_rt_->BindDC(pixel_dc_, &rc)) ||
        FAILED(pixel_rt_->CreateSolidColorBrush(D2D1::ColorF(color.r / 255.0f, color.g / 255.0f, color.b / 255.0f), &brush))) return false;
    const D2D1::Matrix3x2F finer = D2D1::Matrix3x2F::Scale(static_cast<float>(n), static_cast<float>(n));
    pixel_rt_->BeginDraw();
    pixel_rt_->Clear(D2D1::ColorF(0, 0, 0, 0));
    if (drawn_marker) {
      pixel_rt_->SetTransform(D2D1::Matrix3x2F::Scale(1.0f / unit, 1.0f / unit) * D2D1::Matrix3x2F::Translation(ox, oy) * finer);
      suzu::render::DrawCommand solid = cmd;
      solid.opacity = 1.0f;
      DrawMarker(pixel_rt_, solid, -cmd.rect.left, -cmd.rect.top, brush);
    } else {
      pixel_rt_->SetTransform(finer);
      pixel_rt_->DrawTextLayout(D2D1::Point2F(ox, oy), layout, brush,
                                static_cast<D2D1_DRAW_TEXT_OPTIONS>(D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP));
    }
    const bool drawn = SUCCEEDED(pixel_rt_->EndDraw());
    GdiFlush();
    brush->Release();
    if (!drawn) return false;
    to = {wide, high, std::vector<uint8_t>(static_cast<size_t>(wide) * high * 4)};
    for (int y = 0; y < high; ++y) {
      std::copy_n(static_cast<const uint8_t*>(pixel_bits_) + static_cast<size_t>(y) * pixel_w_ * 4, static_cast<size_t>(wide) * 4,
                  to.pixels.begin() + static_cast<ptrdiff_t>(y) * wide * 4);
    }
    return true;
  };
  constexpr int kFine = 8;
  const pixel::Ink ink{color.b, color.g, color.r};
  pixel::Block cells, fine;
  const bool ok = draw(1, cells);
  if (ok && !drawn_marker && pixel::HasColor(cells, ink)) draw(kFine, fine);
  SafeRelease(layout);
  if (!ok) {
    ReleasePixelTarget();
    return false;
  }
  pixel::Harden(cells, !drawn_marker && GridOf(role) <= 0.0f, ink);
  if (!fine.pixels.empty()) pixel::Refine(cells, fine, kFine, ink);
  out.image = pixel::Enlarge(cells, cell);
  return true;
}

bool CandidateRenderer::DrawBlocks(const suzu::render::DrawCommand& cmd, float ox, float oy, suzu::render::Rgba color) {
  if (scene_ == nullptr || toast_mode_ || scene_->pixel_text <= 0.0f) return false;
  const std::string_view text = render_session_.CurrentList().TextOf(cmd);
  const auto same = [&](const PixelBlock& b) {
    return b.kind == cmd.kind && b.marker == cmd.marker_kind && b.role == cmd.text_role && b.weight == cmd.font_weight &&
           std::fabs(b.size - cmd.font_size_px) < 0.05f && std::fabs(b.width - cmd.rect.Width()) < 0.05f &&
           b.color.r == color.r && b.color.g == color.g && b.color.b == color.b && b.text == text;
  };
  auto found = std::find_if(pixel_blocks_.begin(), pixel_blocks_.end(), same);
  if (found == pixel_blocks_.end()) {
    PixelBlock b{};
    b.kind = cmd.kind;
    b.marker = cmd.marker_kind;
    b.role = cmd.text_role;
    b.weight = cmd.font_weight;
    b.size = cmd.font_size_px;
    b.width = cmd.rect.Width();
    b.color = color;
    b.text = text;
    b.drawn = MakeBlocks(cmd, color, b);
    pixel_blocks_.push_back(std::move(b));
    found = std::prev(pixel_blocks_.end());
  }
  if (!found->drawn) return false;
  const UINT w = static_cast<UINT>(found->image.width), h = static_cast<UINT>(found->image.height);
  ID2D1Bitmap* bitmap = nullptr;
  if (FAILED(rt_->CreateBitmap(D2D1::SizeU(w, h), found->image.pixels.data(), w * 4,
                               D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &bitmap))) return false;
  const float x = std::round(cmd.rect.left + ox) + static_cast<float>(found->x), y = std::round(cmd.rect.top + oy) + static_cast<float>(found->y);
  const float opacity = color.a / 255.0f * (OwnDisabledPager(cmd) ? 1.0f : cmd.opacity);
  rt_->DrawBitmap(bitmap, D2D1::RectF(x, y, x + w, y + h), opacity, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
  bitmap->Release();
  return true;
}

}  // namespace suzu::win::tip
