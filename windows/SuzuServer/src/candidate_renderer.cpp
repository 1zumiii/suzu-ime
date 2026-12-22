#include "candidate_renderer.h"
#include "candidate_window_helpers.h"
#include "celestial_orrery.h"

#include <d2d1.h>
#include <dwrite.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>

#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

constexpr wchar_t kCandidateWndClass[] = L"SuzuWinCandidateRenderer";
constexpr wchar_t kFontFamily[] = L"Microsoft YaHei UI";
// 内置候选字体：安装目录 share\fonts\LXGWNeoXiHei.ttf（霞鹜新晰黑，IPA 字体许可）
constexpr wchar_t kBundledFamily[] = L"LXGW Neo XiHei";
constexpr float kRowGap = 6.0f;
// AI 标记正方形的边长，按字号的比例。
constexpr float kMarkerSide = 0.74f;
constexpr int kShadowSteps = 6;
constexpr float kMinWidth = 140.0f;
constexpr float kMaxWidth = 960.0f;

bool EnsureWindowClassRegistered() {
  static const ATOM atom = [] {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &CandidateRenderer::WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kCandidateWndClass;
    return RegisterClassExW(&wc);
  }();
  return atom != 0;
}

std::string WideToUtf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                    nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      out.data(), n, nullptr, nullptr);
  return out;
}

suzu::render::Rgba ToRgba(const D2D1_COLOR_F& c) noexcept {
  auto clamp_u8 = [](float v) noexcept -> uint8_t {
    return static_cast<uint8_t>(std::clamp(std::lround(v * 255.0f), 0L, 255L));
  };
  return suzu::render::Rgba{clamp_u8(c.r), clamp_u8(c.g), clamp_u8(c.b), clamp_u8(c.a)};
}

D2D1_COLOR_F ToD2D(suzu::render::Rgba c) noexcept {
  return D2D1::ColorF(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f);
}

suzu::render::Rgba HexToRgba(uint32_t rgba) noexcept {
  return suzu::render::Rgba::FromHexRgba(rgba);
}

Palette ResolvePalette(const AppearanceConfig& ap, bool dark) noexcept {
  Palette p = (ap.theme != ThemeMode::kCustom) ? BuiltinPalette(dark) : [&] {
    Palette c{};
    c.bg = Hex(ap.panel_bg);
    c.hl_bg = Hex(ap.highlight_bg);
    c.text = Hex(ap.text);
    c.hl_fg = Hex(ap.highlight_text);
    c.label = Hex(ap.label);
    c.comment = Hex(ap.comment);
    c.preedit = c.text;
    c.marker = c.comment;
    c.border = Mix(c.bg, c.text, 0.16f);
    // AI 标志用高亮色；高亮背景太接近面板底色（浅色高亮块）时改用高亮文字色。
    c.badge = std::fabs(Luma(c.hl_bg) - Luma(c.bg)) >=
                      std::fabs(Luma(c.hl_fg) - Luma(c.bg))
                  ? c.hl_bg
                  : c.hl_fg;
    return c;
  }();
  if (ap.has_ai_badge_color) {
    p.badge = Hex(ap.ai_badge_color);
  }
  return p;
}

suzu::render::Appearance ToRenderAppearance(const AppearanceConfig& ap,
                                            const Palette& pal,
                                            float scale,
                                            UINT work_width) {
  suzu::render::Appearance out{};
  out.orientation = ap.vertical ? suzu::render::LayoutOrientation::kVertical
                                : suzu::render::LayoutOrientation::kHorizontal;
  out.font_size = std::clamp(ap.font_size, 12.0f, 24.0f);
  out.label_font_size = std::clamp(ap.label_font_size, 9.0f, 24.0f);
  out.font_weight = std::clamp(ap.font_weight, 100, 900);
  out.label_weight = ap.LabelWeight();
  out.highlight_weight = ap.HighlightWeight();
  out.corner_radius = ap.corner_radius;
  out.padding_x = ap.panel_padding_x;
  out.padding_y = ap.panel_padding_y;
  out.item_gap = ap.item_spacing;
  out.row_gap = ap.vertical ? ap.item_spacing : kRowGap;
  out.item_padding_x = ap.item_padding_x;
  out.item_height = ap.item_height;
  out.label_gap = 4.0f;
  out.min_width = kMinWidth;
  out.max_width = work_width
                      ? std::min(kMaxWidth, static_cast<float>(work_width) * 0.9f / scale)
                      : kMaxWidth;
  out.show_preedit = ap.show_preedit;
  out.show_comment = ap.show_comment;
  out.show_comment_text = ap.show_comment_text;
  out.show_model_badge = ap.show_model_badge;
  out.show_ai_badge = ap.show_ai_badge;
  out.show_pager = ap.show_pagination;
  out.vertical_pager_inline = true;
  out.pager_prev = "\xE2\x80\xB9";  // ‹
  out.pager_next = "\xE2\x80\xBA";  // ›
  out.badge_scale = ap.badge_scale;
  out.badge_offset_x = ap.badge_offset_x;
  out.badge_offset_y = ap.badge_offset_y;
  out.shadow_mode = (ap.shadow_mode == ShadowMode::kNone)
                        ? suzu::render::ShadowMode::kNone
                        : (ap.shadow_mode == ShadowMode::kCustom
                               ? suzu::render::ShadowMode::kCustom
                               : suzu::render::ShadowMode::kSystem);
  out.shadow = suzu::render::ShadowStyle{ap.shadow.radius, ap.shadow.spread,
                                         ap.shadow.offset_x, ap.shadow.offset_y,
                                         HexToRgba(ap.shadow.color)};
  out.highlight_shadow = ap.highlight_shadow;
  out.hl_shadow = suzu::render::ShadowStyle{ap.hl_shadow.radius, ap.hl_shadow.spread,
                                            ap.hl_shadow.offset_x, ap.hl_shadow.offset_y,
                                            HexToRgba(ap.hl_shadow.color)};
  out.border_width = 0.0f;  // 面板四边描边与九宫格花边由薄后端 DrawPanelBorder / CandidateSkin 绘制
  out.decorations_enabled = false;
  out.palette.bg = ToRgba(pal.bg);
  out.palette.border = ToRgba(pal.border);
  out.palette.text = ToRgba(pal.text);
  out.palette.preedit = ToRgba(pal.preedit);
  out.palette.label = ToRgba(pal.label);
  out.palette.comment = ToRgba(pal.comment);
  out.palette.hl_bg = ToRgba(pal.hl_bg);
  out.palette.hl_fg = ToRgba(pal.hl_fg);
  out.palette.marker = ToRgba(pal.marker);
  out.palette.badge = ToRgba(pal.badge);
  return out;
}

suzu::render::RenderPipelineConfig ToRenderPipeline(const AppearanceConfig& ap,
                                                    const Palette& pal) {
  suzu::render::RenderPipelineConfig pipe{};
  if (ap.render_template == "pill") {
    pipe.render_template.kind = suzu::render::RenderTemplateKind::kFloatingPill;
  } else if (ap.render_template == "card_grid") {
    pipe.render_template.kind = suzu::render::RenderTemplateKind::kCardGrid;
  } else if (ap.render_template == "minimal_inline") {
    pipe.render_template.kind = suzu::render::RenderTemplateKind::kMinimalInline;
  }
  if (ap.has_panel_gradient) {
    suzu::render::MaterialSpec m{};
    m.id = 1;
    m.kind = suzu::render::MaterialKind::kLinearGradient;
    m.primary_color = ToRgba(pal.bg);
    m.secondary_color = HexToRgba(ap.panel_gradient_end);
    m.angle_deg = ap.panel_gradient_angle;
    pipe.materials.push_back(m);
  }
  if (ap.has_highlight_gradient) {
    suzu::render::MaterialSpec m{};
    m.id = 2;
    m.kind = suzu::render::MaterialKind::kLinearGradient;
    m.primary_color = ToRgba(pal.hl_bg);
    m.secondary_color = HexToRgba(ap.highlight_gradient_end);
    m.angle_deg = ap.highlight_gradient_angle;
    pipe.materials.push_back(m);
  }
  return pipe;
}

ID2D1LinearGradientBrush* CreateLinearGradientBrush(
    ID2D1RenderTarget* rt,
    const D2D1_RECT_F& rect,
    const suzu::render::MaterialSpec& mat,
    float opacity) {
  if (rt == nullptr) return nullptr;
  D2D1_GRADIENT_STOP stops[2] = {
      {0.0f, ToD2D(mat.primary_color)},
      {1.0f, ToD2D(mat.secondary_color)},
  };
  ID2D1GradientStopCollection* col = nullptr;
  if (FAILED(rt->CreateGradientStopCollection(stops, 2, &col)) || col == nullptr) {
    return nullptr;
  }
  const float rad = mat.angle_deg * 3.14159265f / 180.0f;
  const float cx = (rect.left + rect.right) * 0.5f;
  const float cy = (rect.top + rect.bottom) * 0.5f;
  const float hw = (rect.right - rect.left) * 0.5f;
  const float hh = (rect.bottom - rect.top) * 0.5f;
  const float dx = std::cos(rad) * hw;
  const float dy = std::sin(rad) * hh;
  ID2D1LinearGradientBrush* grad = nullptr;
  const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props =
      D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - dx, cy - dy),
                                          D2D1::Point2F(cx + dx, cy + dy));
  if (SUCCEEDED(rt->CreateLinearGradientBrush(props, col, &grad)) && grad != nullptr) {
    grad->SetOpacity(opacity);
  }
  col->Release();
  return grad;
}

// 纯实时 Direct2D 液态棱镜光场（零静态贴图）：3 团呼吸极光径向渐变 + 精密微点阵 + 液态玻璃折射弧
void DrawLiquidPrismBackdrop(ID2D1Factory* d2d,
                             ID2D1RenderTarget* rt,
                             ID2D1SolidColorBrush* brush,
                             float w, float h, float radius,
                             double elapsed_s, float scale) {
  if (d2d == nullptr || rt == nullptr || brush == nullptr || w <= 0.0f || h <= 0.0f) return;
  PanelClip clip(d2d, rt, w, h, radius);

  const float t = static_cast<float>(elapsed_s);
  auto draw_orb = [&](float cx, float cy, float rx, float ry, D2D1_COLOR_F center_c) {
    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, center_c},
        {1.0f, D2D1::ColorF(center_c.r, center_c.g, center_c.b, 0.0f)},
    };
    ID2D1GradientStopCollection* col = nullptr;
    if (FAILED(rt->CreateGradientStopCollection(stops, 2, &col)) || col == nullptr) return;
    ID2D1RadialGradientBrush* rad = nullptr;
    const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props =
        D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), rx, ry);
    if (SUCCEEDED(rt->CreateRadialGradientBrush(props, col, &rad)) && rad != nullptr) {
      rt->FillRectangle(D2D1::RectF(0, 0, w, h), rad);
      rad->Release();
    }
    col->Release();
  };

  // 三团交错缓慢漂移的极光径向光球：冰晶青 / 电光紫 / 柔粉霓虹
  const float orb1_x = w * (0.22f + 0.18f * std::sin(t * 0.75f));
  const float orb1_y = h * (0.28f + 0.22f * std::cos(t * 0.55f));
  draw_orb(orb1_x, orb1_y, w * 0.48f, h * 1.15f, D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.28f));

  const float orb2_x = w * (0.76f + 0.16f * std::cos(t * 0.62f));
  const float orb2_y = h * (0.74f + 0.20f * std::sin(t * 0.80f));
  draw_orb(orb2_x, orb2_y, w * 0.46f, h * 1.10f, D2D1::ColorF(0.66f, 0.33f, 0.97f, 0.26f));

  const float orb3_x = w * (0.50f + 0.28f * std::sin(t * 0.45f + 2.0f));
  const float orb3_y = h * (0.15f + 0.18f * std::cos(t * 0.70f + 1.0f));
  draw_orb(orb3_x, orb3_y, w * 0.34f, h * 0.85f, D2D1::ColorF(0.96f, 0.45f, 0.71f, 0.14f));

  // 极细精密科技点阵（12dp 步长，低透明度不喧宾夺主）
  const float step = std::max(8.0f, std::round(12.0f * scale));
  const float dot_r = std::max(0.6f, 0.75f * scale);
  brush->SetColor(D2D1::ColorF(0.85f, 0.93f, 1.0f, 0.08f));
  for (float y = step * 0.5f; y < h; y += step) {
    for (float x = step * 0.5f; x < w; x += step) {
      rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), dot_r, dot_r), brush);
    }
  }
}

// 随时间流转的冰晶青 → 柔白高光 → 幻紫实时流光边框
void DrawLiquidPrismBorder(ID2D1RenderTarget* rt,
                           float w, float h, float radius,
                           double elapsed_s, float scale) {
  if (rt == nullptr || w <= 2.0f || h <= 2.0f) return;
  const float t = static_cast<float>(elapsed_s) * 0.9f;
  const float cx = w * 0.5f, cy = h * 0.5f;
  const float dx = std::cos(t) * cx * 1.15f;
  const float dy = std::sin(t) * cy * 1.15f;
  D2D1_GRADIENT_STOP stops[3] = {
      {0.0f, D2D1::ColorF(0.22f, 0.74f, 0.97f, 0.85f)},
      {0.5f, D2D1::ColorF(0.95f, 0.98f, 1.00f, 0.65f)},
      {1.0f, D2D1::ColorF(0.66f, 0.33f, 0.97f, 0.85f)},
  };
  ID2D1GradientStopCollection* col = nullptr;
  if (FAILED(rt->CreateGradientStopCollection(stops, 3, &col)) || col == nullptr) return;
  ID2D1LinearGradientBrush* grad = nullptr;
  const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props =
      D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - dx, cy - dy),
                                          D2D1::Point2F(cx + dx, cy + dy));
  if (SUCCEEDED(rt->CreateLinearGradientBrush(props, col, &grad)) && grad != nullptr) {
    const float sw = std::max(1.0f, std::round(1.25f * scale));
    const float inset = sw * 0.5f;
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(inset, inset, w - inset, h - inset),
                          std::max(0.0f, radius - inset),
                          std::max(0.0f, radius - inset)),
        grad, sw);
    grad->Release();
  }
  col->Release();
}

}  // namespace

CandidateRenderer::~CandidateRenderer() {
  Destroy();
  shared_->scenes.Return(std::move(scene_canvas_));
}

bool CandidateRenderer::EnsureCreated() {
  if (d2d_ == nullptr) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_))) {
      d2d_ = nullptr;
      return false;
    }
  }
  if (dwrite_ == nullptr) {
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&dwrite_)))) {
      dwrite_ = nullptr;
      return false;
    }
  }
  if (hwnd_ != nullptr) {
    return true;
  }
  if (!EnsureWindowClassRegistered()) {
    return false;
  }
  hwnd_ = CreateWindowExW(0, kCandidateWndClass, L"", 0, 0, 0, 0, 0,
                          HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), this);
  return hwnd_ != nullptr;
}

bool CandidateRenderer::EnsureTextFormat(UINT dpi) {
  const float desired_font = std::clamp(appearance_.font_size, 12.0f, 24.0f);
  if (!bundled_fonts_tried_) {
    bundled_fonts_tried_ = true;
    bundled_fonts_ = LoadBundledFonts(dwrite_);
    if (bundled_fonts_ != nullptr && FAILED(dwrite_->GetSystemFontCollection(&system_fonts_))) {
      system_fonts_ = nullptr;
    }
  }
  std::wstring family = appearance_.font_family;
  if (family.empty()) family = bundled_fonts_ != nullptr ? kBundledFamily : kFontFamily;
  IDWriteFontCollection* collection = family == kBundledFamily ? bundled_fonts_ : nullptr;
  const int weight = std::clamp(appearance_.font_weight, 100, 900);
  if (format_ != nullptr && format_dpi_ == dpi &&
      format_font_size_ == desired_font && format_family_ == family &&
      format_font_weight_ == weight) {
    return true;
  }
  SafeRelease(format_);
  ref_line_valid_ = false;
  ref_format_ = nullptr;
  scale_ = static_cast<float>(dpi) / 96.0f;
  if (FAILED(dwrite_->CreateTextFormat(
          family.c_str(), collection, static_cast<DWRITE_FONT_WEIGHT>(weight),
          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
          desired_font * scale_, L"zh-CN", &format_))) {
    format_ = nullptr;
    return false;
  }
  format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  format_dpi_ = dpi;
  format_font_size_ = desired_font;
  format_font_weight_ = weight;
  format_family_ = family;
  format_bundled_ = collection != nullptr;
  return true;
}

void CandidateRenderer::ReleaseTextCache() {
  for (auto& e : text_cache_) {
    SafeRelease(e.layout);
  }
  text_cache_.clear();
  SafeRelease(toast_layout_);
}

void CandidateRenderer::EnsureRefLineMetrics() {
  if (ref_line_valid_ && ref_format_ == format_ && ref_scale_ == scale_ &&
      ref_font_size_ == format_font_size_ && ref_font_weight_ == format_font_weight_) {
    return;
  }
  ref_line_valid_ = false;
  ref_format_ = format_;
  ref_scale_ = scale_;
  ref_font_size_ = format_font_size_;
  ref_font_weight_ = format_font_weight_;
  if (dwrite_ == nullptr || format_ == nullptr) return;
  const wchar_t sample[] = L"\u5B57";
  IDWriteTextLayout* ref = nullptr;
  if (SUCCEEDED(dwrite_->CreateTextLayout(sample, 1, format_, 8192.0f, 1024.0f, &ref)) &&
      ref != nullptr) {
    DWRITE_LINE_METRICS lm{};
    UINT32 count = 0;
    if (SUCCEEDED(ref->GetLineMetrics(&lm, 1, &count)) && count > 0) {
      ref_line_height_ = lm.height;
      ref_line_baseline_ = lm.baseline;
      ref_line_valid_ = true;
    }
    ref->Release();
  }
}

IDWriteTextLayout* CandidateRenderer::BuildDWriteLayout(
    const std::wstring& wide,
    suzu::render::TextRole role,
    float font_size_px,
    int font_weight,
    suzu::render::TextMetrics& out_metrics) {
  out_metrics = {};
  if (dwrite_ == nullptr || format_ == nullptr || wide.empty()) return nullptr;
  IDWriteTextLayout* layout = nullptr;
  if (FAILED(dwrite_->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()),
                                       format_, 8192.0f, 1024.0f, &layout)) ||
      layout == nullptr) {
    return nullptr;
  }
  ApplyEmojiFont(layout, wide, format_bundled_ ? system_fonts_ : nullptr);
  const DWRITE_TEXT_RANGE all{0, static_cast<UINT32>(wide.size())};
  if (font_size_px > 0.0f && std::fabs(font_size_px - format_->GetFontSize()) > 0.05f) {
    layout->SetFontSize(font_size_px, all);
  }
  const int clamped_weight = std::clamp(font_weight, 100, 900);
  if (clamped_weight != format_font_weight_) {
    layout->SetFontWeight(static_cast<DWRITE_FONT_WEIGHT>(clamped_weight), all);
  }

  DWRITE_TEXT_METRICS m{};
  if (SUCCEEDED(layout->GetMetrics(&m))) {
    out_metrics.width = m.widthIncludingTrailingWhitespace;
    out_metrics.height = m.height;
  }
  // 候选字含 Emoji（Segoe UI Emoji）或回退字体时行高偏大，压齐到主字体参考行高，
  // 再把真实基线交回 core/render 做整行统一基线对齐。
  if (role == suzu::render::TextRole::kCandidate) {
    EnsureRefLineMetrics();
    if (ref_line_valid_ && out_metrics.height > ref_line_height_ + 0.5f &&
        SUCCEEDED(layout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,
                                         ref_line_height_, ref_line_baseline_)) &&
        SUCCEEDED(layout->GetMetrics(&m))) {
      out_metrics.width = m.widthIncludingTrailingWhitespace;
      out_metrics.height = m.height;
    }
  }
  DWRITE_LINE_METRICS lm{};
  UINT32 count = 0;
  if (SUCCEEDED(layout->GetLineMetrics(&lm, 1, &count)) && count > 0) {
    out_metrics.baseline = lm.baseline;
  }
  return layout;
}

suzu::render::TextMetrics CandidateRenderer::MeasureText(std::string_view utf8,
                                                         suzu::render::TextRole role,
                                                         float font_size_px,
                                                         int font_weight) {
  suzu::render::TextMetrics metrics{};
  if (utf8.empty()) return metrics;
  std::wstring wide;
  transport::Utf8ToWide(std::string(utf8), wide);
  IDWriteTextLayout* layout = BuildDWriteLayout(wide, role, font_size_px, font_weight, metrics);
  if (layout != nullptr) {
    CachedLayout entry{};
    entry.utf8.assign(utf8.data(), utf8.size());
    entry.role = role;
    entry.font_size_px = font_size_px;
    entry.font_weight = font_weight;
    entry.layout = layout;
    if (role == suzu::render::TextRole::kComment) {
      entry.dim_ranges = FindDimMarkers(wide);
    }
    text_cache_.push_back(std::move(entry));
  }
  return metrics;
}

const CandidateRenderer::CachedLayout* CandidateRenderer::FindOrCreateLayout(
    std::string_view utf8,
    suzu::render::TextRole role,
    float font_size_px,
    int font_weight) {
  for (const CachedLayout& e : text_cache_) {
    if (e.role == role && e.font_weight == font_weight &&
        std::fabs(e.font_size_px - font_size_px) < 0.05f && e.utf8 == utf8) {
      return &e;
    }
  }
  MeasureText(utf8, role, font_size_px, font_weight);
  return text_cache_.empty() ? nullptr : &text_cache_.back();
}

bool CandidateRenderer::Draw(render::Surface& surface, uint32_t request,
                             render::Request options,
                             const protocol::SnapshotResponse& snapshot) {
  surface_ = &surface;
  request_ = request;
  dpi_ = options.dpi;
  work_width_ = options.work_width;
  published_ = visible_ = false;
  if (options.toast) ShowModeToast(options.toast == 2);
  else Update(snapshot);
  return published_;
}

void CandidateRenderer::Update(const protocol::SnapshotResponse& snapshot) {
  if (!EnsureCreated()) return;
  toast_mode_ = false;
  ReloadAppearanceIfNeeded();
  if (!appearance_.show_preedit && snapshot.candidates.empty()) {
    render::Publish(*surface_, {request_}, nullptr);
    published_ = true;
    return;
  }
  RefreshDarkMode();
  SyncScene(user_dir_);
  if (!EnsureTextFormat(dpi_)) return;
  ReleaseTextCache();

  const Palette pal = ResolvePalette(appearance_, dark_);
  suzu::render::Appearance render_ap =
      ToRenderAppearance(appearance_, pal, scale_, work_width_);
  ApplyScene(render_ap);

  suzu::render::CandidateSnapshot render_snap{};
  render_snap.highlighted = snapshot.highlighted;
  render_snap.page_no = snapshot.page_no;
  render_snap.is_last_page = snapshot.is_last_page;
  render_snap.dark_mode = dark_;
  render_snap.elapsed_s = AnimationElapsed();

  if (appearance_.show_preedit && !snapshot.preedit.empty()) {
    std::wstring preedit_w;
    transport::Utf8ToWide(snapshot.preedit, preedit_w);
    preedit_w = Ellipsize(preedit_w, kMaxPreeditUnits, /*keep_tail=*/true);
    render_snap.preedit = WideToUtf8(preedit_w);
    if (appearance_.show_ai_badge) {
      render_snap.ai_badge = WideToUtf8(BuildAiBadgeText(snapshot.ai_state));
    }
  }

  render_snap.candidates.reserve(snapshot.candidates.size());
  for (const auto& c : snapshot.candidates) {
    std::wstring text_w;
    transport::Utf8ToWide(c.text, text_w);
    text_w = Ellipsize(text_w, kMaxCandidateUnits, /*keep_tail=*/false);
    render_snap.candidates.push_back(
        suzu::render::CandidateItem{c.label, WideToUtf8(text_w), c.comment});
  }
  has_rows_ = !render_snap.candidates.empty();

  auto measurer = [this](std::string_view utf8, suzu::render::TextRole role,
                         float font_size_px, int font_weight) {
    return MeasureText(utf8, role, font_size_px, font_weight);
  };
  const suzu::render::RenderPipelineConfig pipe = ToRenderPipeline(appearance_, pal);
  const suzu::render::DisplayList& dl =
      render_session_.Build(render_snap, render_ap, scale_, measurer, &pipe);
  width_ = dl.panel_w;
  height_ = dl.panel_h;

  UpdateCanvas();
  Render();
  UpdateAnimationTimer();
}

void CandidateRenderer::ShowModeToast(bool ascii_mode) {
  if (!EnsureCreated()) return;
  ReloadAppearanceIfNeeded();
  RefreshDarkMode();
  SyncScene(user_dir_);
  if (!EnsureTextFormat(dpi_)) return;
  ReleaseTextCache();
  toast_mode_ = true;
  toast_chinese_ = !ascii_mode;
  const float s = scale_;
  const std::wstring label = ascii_mode ? L"英" : L"中";
  suzu::render::TextMetrics tm{};
  toast_layout_ = BuildDWriteLayout(label, suzu::render::TextRole::kPreedit,
                                    format_->GetFontSize(), format_font_weight_, tm);
  if (toast_layout_ == nullptr) {
    toast_mode_ = false;
    return;
  }
  const float pad_x = 12.0f * s;
  const float pad_y = 6.0f * s;
  has_rows_ = false;
  const float box_w = std::max(tm.width + pad_x * 2.0f, 36.0f * s);
  const float box_h = std::max(tm.height + pad_y * 2.0f, 32.0f * s);
  toast_x_ = (box_w - tm.width) * 0.5f;
  toast_y_ = (box_h - tm.height) * 0.5f;
  width_ = static_cast<int>(std::ceil(box_w));
  height_ = static_cast<int>(std::ceil(box_h));
  if (scene_ != nullptr) {
    toast_list_ = {};
    toast_list_.canvas_w = toast_list_.panel_w = width_;
    toast_list_.canvas_h = toast_list_.panel_h = height_;
    suzu::render::DrawCommand panel{};
    panel.layer = suzu::render::RenderLayer::kPanelFill;
    panel.rect = suzu::render::RectF{0, 0, static_cast<float>(width_), static_cast<float>(height_)};
    panel.radius = std::min(std::clamp(appearance_.corner_radius, 0.0f, 16.0f) * s,
                            std::min(panel.rect.right, panel.rect.bottom) * 0.5f);
    toast_list_.commands.push_back(panel);
  }

  UpdateCanvas();
  Render();
  UpdateAnimationTimer();
}

void CandidateRenderer::Destroy() {
  skin_.CancelAsync();
  if (hwnd_ != nullptr) {
    HWND hwnd = hwnd_;
    hwnd_ = nullptr;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    if (GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId()) {
      DestroyWindow(hwnd);
    } else {
      PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
  }
  ReleaseTextCache();
  anim_timer_ = anim_live_ = false;
  skin_.ReleaseDeviceResources();
  SafeRelease(rt_);
  ReleaseDib();
  SafeRelease(format_);
  ref_line_valid_ = false;
  ref_format_ = nullptr;
  format_dpi_ = 0;
  format_font_size_ = 0.0f;
  SafeRelease(bundled_fonts_);
  SafeRelease(system_fonts_);
  bundled_fonts_tried_ = false;
  format_bundled_ = false;
  SafeRelease(dwrite_);
  SafeRelease(d2d_);
}

void CandidateRenderer::RefreshDarkMode() noexcept {
  dark_ = appearance_.theme == ThemeMode::kDark ||
          (appearance_.theme == ThemeMode::kSystem && IsSystemDarkMode());
}

void CandidateRenderer::DrawMarker(const suzu::render::DrawCommand& cmd,
                                   float ox, float oy,
                                   ID2D1SolidColorBrush* brush) {
  if (d2d_ == nullptr || rt_ == nullptr || brush == nullptr) return;
  const float side = std::min(cmd.rect.Width(), cmd.rect.Height());
  if (side <= 0.0f) return;
  const float em = side / kMarkerSide;
  const float stroke = std::max(1.0f * scale_, em * 0.075f);
  const float cx = (cmd.rect.left + ox) + side * 0.5f;
  const float cy = (cmd.rect.top + oy) + side * 0.5f;
  const float outer = side * 0.5f - stroke * 0.5f;
  const float old_opacity = brush->GetOpacity();
  brush->SetOpacity(cmd.opacity);

  auto diamond = [&](float x, float y, float rad, bool fill) {
    ID2D1PathGeometry* g = nullptr;
    if (FAILED(d2d_->CreatePathGeometry(&g)) || g == nullptr) return;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(g->Open(&sink)) && sink != nullptr) {
      sink->BeginFigure(D2D1::Point2F(x, y - rad),
                        fill ? D2D1_FIGURE_BEGIN_FILLED
                             : D2D1_FIGURE_BEGIN_HOLLOW);
      const D2D1_POINT_2F pts[] = {D2D1::Point2F(x + rad, y),
                                   D2D1::Point2F(x, y + rad),
                                   D2D1::Point2F(x - rad, y)};
      sink->AddLines(pts, 3);
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      sink->Release();
      if (fill) {
        rt_->FillGeometry(g, brush);
      } else {
        rt_->DrawGeometry(g, brush, stroke);
      }
    }
    g->Release();
  };
  auto petals = [&](float off, float rad) {
    diamond(cx + off, cy, rad, true);
    diamond(cx - off, cy, rad, true);
    diamond(cx, cy + off, rad, true);
    diamond(cx, cy - off, rad, true);
  };
  const float gap = std::max(0.5f * scale_, stroke * 0.45f);
  switch (cmd.marker_kind) {
    case suzu::render::MarkerKind::kHollow:
      diamond(cx, cy, outer, false);
      break;
    case suzu::render::MarkerKind::kNested:
      diamond(cx, cy, outer, false);
      diamond(cx, cy, outer * 0.45f, true);
      break;
    case suzu::render::MarkerKind::kPetals: {
      const float full = side * 0.5f;
      const float off = full * 0.5f;
      petals(off, std::max(0.5f, off - gap * 0.5f));
      break;
    }
    case suzu::render::MarkerKind::kCombo: {
      diamond(cx, cy, outer, false);
      const float off = outer * 0.5f / 2.0f;
      petals(off, std::max(0.5f, off - gap * 0.5f));
      break;
    }
    case suzu::render::MarkerKind::kCustom:
      break;
  }
  brush->SetOpacity(old_opacity);
}

bool CandidateRenderer::EnsureDib(HDC screen, int full_w, int full_h) {
  if (dib_dc_ != nullptr && dib_bmp_ != nullptr && dib_w_ == full_w && dib_h_ == full_h) {
    return true;
  }
  ReleaseDib();
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = full_w;
  bi.bmiHeader.biHeight = -full_h;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  HDC mem = CreateCompatibleDC(screen);
  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (mem == nullptr || bmp == nullptr) {
    if (bmp != nullptr) DeleteObject(bmp);
    if (mem != nullptr) DeleteDC(mem);
    return false;
  }
  bits_ = bits;
  dib_dc_ = mem;
  dib_bmp_ = bmp;
  dib_old_bmp_ = SelectObject(dib_dc_, dib_bmp_);
  dib_w_ = full_w;
  dib_h_ = full_h;
  return true;
}

void CandidateRenderer::ReleaseDib() noexcept {
  if (dib_dc_ != nullptr) {
    if (dib_old_bmp_ != nullptr) {
      SelectObject(dib_dc_, dib_old_bmp_);
      dib_old_bmp_ = nullptr;
    }
    DeleteDC(dib_dc_);
    dib_dc_ = nullptr;
  }
  if (dib_bmp_ != nullptr) {
    DeleteObject(dib_bmp_);
    dib_bmp_ = nullptr;
  }
  dib_w_ = 0;
  dib_h_ = 0;
}

bool CandidateRenderer::DrawScene(double elapsed) {
  if (scene_ == nullptr) return false;
  SceneCanvas& c = *scene_canvas_;
  const suzu::render::DisplayList& dl = ActiveList();
  if (!suzu::render::BuildScene(dl, *scene_, scale_, elapsed, c.frame) ||
      !c.renderer.Render(c.frame.scene, c.pixels)) {
    return false;
  }
  const UINT w = static_cast<UINT>(c.frame.scene.width);
  const UINT h = static_cast<UINT>(c.frame.scene.height);
  ID2D1Bitmap* bitmap = nullptr;
  if (FAILED(rt_->CreateBitmap(D2D1::SizeU(w, h), c.pixels.data(), w * 4,
                               D2D1::BitmapProperties(D2D1::PixelFormat(
                                   DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                               &bitmap))) {
    return false;
  }
  const float x = -static_cast<float>(c.frame.origin_x + dl.panel_x);
  const float y = -static_cast<float>(c.frame.origin_y + dl.panel_y);
  rt_->DrawBitmap(bitmap, D2D1::RectF(x, y, x + w, y + h), 1.0f,
                  D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
  bitmap->Release();
  return true;
}

void CandidateRenderer::Render() {
  if (hwnd_ == nullptr || d2d_ == nullptr || width_ <= 0 || height_ <= 0) {
    return;
  }
  const int full_w = width_ + margin_left_ + margin_right_;
  const int full_h = height_ + margin_top_ + margin_bottom_;

  render::Layout layout{request_, UINT(full_w), UINT(full_h), UINT(margin_left_),
                        UINT(margin_top_), UINT(margin_right_), UINT(margin_bottom_)};
  if (!layout.Valid()) return;
  HDC screen = GetDC(nullptr);
  if (!EnsureDib(screen, full_w, full_h)) {
    ReleaseDC(nullptr, screen);
    return;
  }
  HDC mem = dib_dc_;

  const Palette pal = ResolvePalette(appearance_, dark_);
  const float s = scale_;
  const float w = static_cast<float>(width_);
  const float h = static_cast<float>(height_);
  const float radius =
      std::min(std::clamp(appearance_.corner_radius, 0.0f, 16.0f) * s,
               std::min(w, h) * 0.5f);
  const AppearanceConfig& ap = appearance_;
  const double elapsed = AnimationElapsed();
  last_scroll_px_ = skin_.ScrollPixelOffset(ap, w, h, elapsed, s);
  last_widget_frame_ = (has_rows_ && !toast_mode_ && skin_.HasWidget())
                           ? skin_.WidgetFrameIndex(elapsed)
                           : 0;

  // 提示框的文字颜色；场景主题指定了就用它的
  suzu::render::Palette toast_colors{};
  toast_colors.text = ToRgba(pal.text);
  toast_colors.preedit = ToRgba(pal.preedit);
  if (scene_ != nullptr) scene_->ApplyTextColors(toast_colors);

  const suzu::render::DisplayList& dl = render_session_.CurrentList();
  const float dl_ox = -static_cast<float>(dl.panel_x);
  const float dl_oy = -static_cast<float>(dl.panel_y);

  for (int attempt = 0; attempt < 2; ++attempt) {
    if (rt_ == nullptr) {
      const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
          D2D1_RENDER_TARGET_TYPE_SOFTWARE,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                            D2D1_ALPHA_MODE_PREMULTIPLIED),
          96.0f, 96.0f);
      if (FAILED(d2d_->CreateDCRenderTarget(&props, &rt_))) {
        rt_ = nullptr;
        break;
      }
      IDWriteRenderingParams* def_params = nullptr;
      if (dwrite_ != nullptr && SUCCEEDED(dwrite_->CreateRenderingParams(&def_params)) &&
          def_params != nullptr) {
        IDWriteRenderingParams* crisp_params = nullptr;
        const float gamma = std::min(def_params->GetGamma(), 1.45f);
        const float contrast = std::max(def_params->GetEnhancedContrast(), 1.0f);
        if (SUCCEEDED(dwrite_->CreateCustomRenderingParams(
                gamma, contrast, def_params->GetClearTypeLevel(),
                def_params->GetPixelGeometry(), DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
                &crisp_params)) &&
            crisp_params != nullptr) {
          rt_->SetTextRenderingParams(crisp_params);
          crisp_params->Release();
        } else {
          rt_->SetTextRenderingParams(def_params);
        }
        def_params->Release();
      }
    }
    const RECT rc{0, 0, full_w, full_h};
    if (FAILED(rt_->BindDC(mem, &rc))) {
      break;
    }
    ID2D1SolidColorBrush* brush = nullptr;
    rt_->BeginDraw();
    rt_->Clear(D2D1::ColorF(0, 0, 0, 0));
    const bool opaque = scene_ != nullptr ? scene_->panel.enabled && scene_->panel.material.opacity >= 1.0f
                        : toast_mode_     ? pal.bg.a >= 1.0f
                                          : dl.allow_cleartype;
    const bool allow_ct = opaque && SystemClearType();
    rt_->SetTextAntialiasMode(allow_ct ? D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE
                                       : D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(margin_left_),
                                                    static_cast<float>(margin_top_)));
    if (SUCCEEDED(rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), &brush))) {
      auto draw_custom_shadow = [&](int slot, const ShadowStyle& st, float l, float t,
                                    float r, float b, float corner) {
        const float sp = std::round(st.spread * s);
        skin_.DrawShadow(rt_, slot,
                         skin::RectF{std::round(l) - sp, std::round(t) - sp,
                                     std::round(r) + sp, std::round(b) + sp},
                         corner + sp, st.radius * s, st.color, std::round(st.offset_x * s),
                         std::round(st.offset_y * s));
      };
      auto draw_system_shadow = [&] {
        for (int k = kShadowSteps; k >= 1; --k) {
          const float e = static_cast<float>(sys_shadow_) * k / kShadowSteps;
          brush->SetColor(D2D1::ColorF(0, 0, 0, 0.022f));
          rt_->FillRoundedRectangle(
              D2D1::RoundedRect(D2D1::RectF(-e, -e + e * 0.3f, w + e, h + e * 1.3f),
                                radius + e, radius + e),
              brush);
        }
      };

      const bool scene = DrawScene(elapsed);

      if (toast_mode_) {
        if (!scene) {
          if (ap.shadow_mode == ShadowMode::kSystem) {
            draw_system_shadow();
          } else if (ap.shadow_mode == ShadowMode::kCustom) {
            draw_custom_shadow(0, ap.shadow, 0, 0, w, h, radius);
          }
          brush->SetColor(pal.bg);
          rt_->FillRoundedRectangle(
              D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), radius, radius), brush);
          brush->SetColor(pal.border);
          rt_->DrawRoundedRectangle(
              D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f),
                                std::max(0.0f, radius - 0.5f),
                                std::max(0.0f, radius - 0.5f)),
              brush, 1.0f);
        }
        if (toast_layout_ != nullptr) {
          brush->SetColor(ToD2D(toast_chinese_ ? toast_colors.preedit : toast_colors.text));
          rt_->DrawTextLayout(D2D1::Point2F(std::round(toast_x_), std::round(toast_y_)),
                              toast_layout_, brush,
                              D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        }
      } else if (!scene && ap.experimental_shader == "celestial_orrery") {
        // 「天界仪轨 · Celestial Orrery」空间深度分层管线：
        // 1) 后景星雾 + 旋转双星环后半段 + 36 道香槟金刻度 + Syzygy 后半流光
        DrawOrreryBackLayer(d2d_, rt_, brush, w, h, elapsed, s);

        // 2) 提取候选晶片槽位与顶部预编辑横梁精确上下边界（保证文字像素级垂直居中）
        const std::vector<OrreryCrystalSlot> slots = CollectOrrerySlots(dl, dl_ox, dl_oy, s);
        float header_top = 1e9f;
        float header_bottom = -1e9f;
        for (const suzu::render::DrawCommand& cmd : dl.commands) {
          if (cmd.kind == suzu::render::DrawOpKind::kDrawText &&
              (cmd.text_role == suzu::render::TextRole::kPreedit ||
               cmd.text_role == suzu::render::TextRole::kAiBadge)) {
            header_top = std::min(header_top, cmd.rect.top + dl_oy);
            header_bottom = std::max(header_bottom, cmd.rect.bottom + dl_oy);
          }
        }
        if (header_bottom > header_top) {
          DrawOrreryHeaderRail(d2d_, rt_, brush, w, header_top, header_bottom, s);
        }

        // 3) 独立悬浮八角切面晶质薄片（选中上浮 + 内部香槟金点亮 + 邻近晶片漫射光）
        DrawOrreryCrystalCards(d2d_, rt_, brush, slots, elapsed, s);

        // 4) 文本与推理标识（选中项随晶片同步上浮）
        const float sel_lift = std::round(3.5f * s);
        for (const suzu::render::DrawCommand& cmd : dl.commands) {
          if (cmd.kind == suzu::render::DrawOpKind::kDrawText) {
            const std::string_view text = dl.TextOf(cmd);
            const CachedLayout* cl =
                FindOrCreateLayout(text, cmd.text_role, cmd.font_size_px, cmd.font_weight);
            if (cl == nullptr || cl->layout == nullptr) continue;
            const float lift = cmd.selected ? sel_lift : 0.0f;
            brush->SetColor(ToD2D(cmd.color));
            brush->SetOpacity(cmd.opacity);
            rt_->DrawTextLayout(
                D2D1::Point2F(std::round(cmd.rect.left + dl_ox),
                              std::round(cmd.rect.top + dl_oy - lift)),
                cl->layout, brush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            brush->SetOpacity(1.0f);
          } else if (cmd.kind == suzu::render::DrawOpKind::kDrawMarker) {
            brush->SetColor(ToD2D(cmd.color));
            const float lift = cmd.selected ? sel_lift : 0.0f;
            if (cmd.marker_kind != suzu::render::MarkerKind::kCustom) {
              DrawMarker(cmd, dl_ox, dl_oy - lift, brush);
            }
          }
        }

        // 5) 前景层：星环前半段真实遮挡 + 中央悬浮 3D 旋转八面体晶体
        DrawOrreryFrontLayer(d2d_, rt_, brush, w, h, elapsed, s);
      } else {
        // 消费 suzu::render::DisplayList 指令流
        for (const suzu::render::DrawCommand& cmd : dl.commands) {
          if (scene && suzu::render::SceneConsumes(cmd)) continue;
          switch (cmd.kind) {
            case suzu::render::DrawOpKind::kDrawShadow:
              if (cmd.layer == suzu::render::RenderLayer::kBackdrop) {
                if (ap.shadow_mode == ShadowMode::kSystem) {
                  draw_system_shadow();
                } else if (ap.shadow_mode == ShadowMode::kCustom) {
                  draw_custom_shadow(0, ap.shadow, 0, 0, w, h, radius);
                }
              } else if (cmd.layer == suzu::render::RenderLayer::kHighlight &&
                         ap.highlight_shadow) {
                PanelClip clip(d2d_, rt_, w, h, radius);
                const float sp = std::round(ap.hl_shadow.spread * s);
                const float ox_s = std::round(ap.hl_shadow.offset_x * s);
                const float oy_s = std::round(ap.hl_shadow.offset_y * s);
                const float hl_l = cmd.rect.left + dl_ox + sp - ox_s;
                const float hl_t = cmd.rect.top + dl_oy + sp - oy_s;
                const float hl_r = cmd.rect.right + dl_ox - sp - ox_s;
                const float hl_b = cmd.rect.bottom + dl_oy - sp - oy_s;
                draw_custom_shadow(1, ap.hl_shadow, hl_l, hl_t, hl_r, hl_b,
                                   std::max(0.0f, cmd.radius - sp));
              }
              break;

            case suzu::render::DrawOpKind::kFillRoundedRect: {
              const D2D1_RECT_F rc_d2d = D2D1::RectF(
                  std::round(cmd.rect.left + dl_ox), std::round(cmd.rect.top + dl_oy),
                  std::round(cmd.rect.right + dl_ox), std::round(cmd.rect.bottom + dl_oy));
              const D2D1_ROUNDED_RECT rrect = D2D1::RoundedRect(rc_d2d, cmd.radius, cmd.radius);
              const suzu::render::MaterialSpec* mat = nullptr;
              if (cmd.material_id != 0) {
                for (const suzu::render::MaterialSpec& m : dl.materials) {
                  if (m.id == cmd.material_id) {
                    mat = &m;
                    break;
                  }
                }
              }
              if (mat != nullptr && mat->kind == suzu::render::MaterialKind::kLinearGradient) {
                if (ID2D1LinearGradientBrush* grad =
                        CreateLinearGradientBrush(rt_, rc_d2d, *mat, cmd.opacity)) {
                  rt_->FillRoundedRectangle(rrect, grad);
                  grad->Release();
                }
              } else {
                brush->SetColor(ToD2D(cmd.color));
                brush->SetOpacity(cmd.opacity);
                rt_->FillRoundedRectangle(rrect, brush);
                brush->SetOpacity(1.0f);
              }
              if (cmd.layer == suzu::render::RenderLayer::kPanelFill) {
                if (ap.experimental_shader == "liquid_prism") {
                  DrawLiquidPrismBackdrop(d2d_, rt_, brush, w, h, cmd.radius, elapsed, s);
                }
                if (ap.decorations_enabled && skin_.HasBackground()) {
                  PanelClip clip(d2d_, rt_, w, h, cmd.radius);
                  skin_.DrawBackground(rt_, ap, w, h, elapsed, s);
                }
                if (ap.glass_sheen) {
                  // 顶部柔和琉璃反光带 + 1px 冰晶内高光描边
                  PanelClip clip(d2d_, rt_, w, h, cmd.radius);
                  suzu::render::MaterialSpec sheen{};
                  sheen.kind = suzu::render::MaterialKind::kLinearGradient;
                  sheen.primary_color = suzu::render::Rgba{255, 255, 255, 52};
                  sheen.secondary_color = suzu::render::Rgba{255, 255, 255, 0};
                  sheen.angle_deg = 90.0f;
                  const D2D1_RECT_F sheen_rc = D2D1::RectF(0.0f, 0.0f, w, h * 0.48f);
                  if (ID2D1LinearGradientBrush* sb =
                          CreateLinearGradientBrush(rt_, sheen_rc, sheen, 1.0f)) {
                    rt_->FillRectangle(sheen_rc, sb);
                    sb->Release();
                  }
                  brush->SetColor(D2D1::ColorF(0.82f, 0.92f, 1.0f, 0.28f));
                  rt_->DrawRoundedRectangle(
                      D2D1::RoundedRect(D2D1::RectF(1.0f, 1.0f, w - 1.0f, h - 1.0f),
                                        std::max(0.0f, cmd.radius - 1.0f),
                                        std::max(0.0f, cmd.radius - 1.0f)),
                      brush, 1.0f);
                }
                if (!ap.HasBorder() && ap.shadow_mode == ShadowMode::kSystem &&
                    dl.active_template != suzu::render::RenderTemplateKind::kMinimalInline) {
                  brush->SetColor(pal.border);
                  rt_->DrawRoundedRectangle(
                      D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f),
                                        std::max(0.0f, cmd.radius - 0.5f),
                                        std::max(0.0f, cmd.radius - 0.5f)),
                      brush, 1.0f);
                }
              } else if (cmd.layer == suzu::render::RenderLayer::kHighlight &&
                         cmd.selected && ap.glass_sheen) {
                // 选中高亮胶囊顶部 1px 冰晶镜面内高光线
                brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f));
                rt_->DrawRoundedRectangle(
                    D2D1::RoundedRect(
                        D2D1::RectF(rc_d2d.left + 0.75f, rc_d2d.top + 0.75f,
                                    rc_d2d.right - 0.75f, rc_d2d.bottom - 0.75f),
                        std::max(0.0f, cmd.radius - 0.75f),
                        std::max(0.0f, cmd.radius - 0.75f)),
                    brush, 1.0f);
              }
              break;
            }

            case suzu::render::DrawOpKind::kStrokeRoundedRect: {
              brush->SetColor(ToD2D(cmd.color));
              brush->SetOpacity(cmd.opacity);
              const D2D1_RECT_F rc_d2d = D2D1::RectF(
                  cmd.rect.left + dl_ox, cmd.rect.top + dl_oy,
                  cmd.rect.right + dl_ox, cmd.rect.bottom + dl_oy);
              rt_->DrawRoundedRectangle(
                  D2D1::RoundedRect(rc_d2d, cmd.radius, cmd.radius), brush, cmd.stroke_width);
              brush->SetOpacity(1.0f);
              break;
            }

            case suzu::render::DrawOpKind::kDrawText: {
              const std::string_view text = dl.TextOf(cmd);
              const CachedLayout* cl =
                  FindOrCreateLayout(text, cmd.text_role, cmd.font_size_px, cmd.font_weight);
              if (cl == nullptr || cl->layout == nullptr) break;
              brush->SetColor(ToD2D(cmd.color));
              brush->SetOpacity(cmd.opacity);
              ID2D1SolidColorBrush* dim = nullptr;
              if (!cl->dim_ranges.empty() &&
                  SUCCEEDED(rt_->CreateSolidColorBrush(
                      brush->GetColor(), D2D1::BrushProperties(0.45f), &dim))) {
                for (const DWRITE_TEXT_RANGE& range : cl->dim_ranges) {
                  cl->layout->SetDrawingEffect(dim, range);
                }
              }
              rt_->DrawTextLayout(
                  D2D1::Point2F(std::round(cmd.rect.left + dl_ox),
                                std::round(cmd.rect.top + dl_oy)),
                  cl->layout, brush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
              if (dim != nullptr) {
                for (const DWRITE_TEXT_RANGE& range : cl->dim_ranges) {
                  cl->layout->SetDrawingEffect(nullptr, range);
                }
                dim->Release();
              }
              brush->SetOpacity(1.0f);
              break;
            }

            case suzu::render::DrawOpKind::kDrawMarker:
              brush->SetColor(ToD2D(cmd.color));
              if (cmd.marker_kind != suzu::render::MarkerKind::kCustom) {
                DrawMarker(cmd, dl_ox, dl_oy, brush);
              } else {
                const std::string_view text = dl.TextOf(cmd);
                const CachedLayout* cl = FindOrCreateLayout(
                    text, suzu::render::TextRole::kComment, cmd.font_size_px,
                    appearance_.font_weight);
                if (cl != nullptr && cl->layout != nullptr) {
                  brush->SetOpacity(cmd.opacity);
                  rt_->DrawTextLayout(
                      D2D1::Point2F(std::round(cmd.rect.left + dl_ox),
                                    std::round(cmd.rect.top + dl_oy)),
                      cl->layout, brush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                  brush->SetOpacity(1.0f);
                }
              }
              break;

            default:
              break;
          }
        }

        // 自上而下：面板描边（或实时流光霓虹边）、九宫格边缘花边、顶层挂件
        if (scene) {
          // 边缘由场景的倒角和受光表现，不再描边
        } else if (ap.experimental_shader == "liquid_prism") {
          DrawLiquidPrismBorder(rt_, w, h, radius, elapsed, s);
        } else if (ap.HasBorder()) {
          brush->SetColor(Hex(ap.border_color));
          DrawPanelBorder(d2d_, rt_, brush, ap, w, h, radius, s);
        }
        if (ap.decorations_enabled && skin_.HasFrame()) skin_.DrawFrame(rt_, ap, w, h, s);
        skin::RectF widget{};
        if (ap.decorations_enabled && has_rows_ && skin_.WidgetRect(ap, w, s, widget)) {
          skin_.DrawWidget(rt_, ap, widget, elapsed);
        }
      }
    }
    SafeRelease(brush);
    const HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
      skin_.ReleaseDeviceResources();
      SafeRelease(rt_);
      continue;
    }
    if (SUCCEEDED(hr)) {
      GdiFlush();
      if (surface_ != nullptr) {
        render::Publish(*surface_, layout, bits_);
      }
      visible_ = published_ = true;
    }
    break;
  }
  ReleaseDC(nullptr, screen);
}

bool CandidateRenderer::RenderPreview(const AppearanceConfig& ap,
                                      const std::wstring& skin_user_dir,
                                      UINT dpi,
                                      bool system_dark,
                                      const protocol::SnapshotResponse& snapshot,
                                      PreviewOutput& out) {
  out = {};
  if (!EnsureCreated()) return false;
  surface_ = nullptr;
  request_ = 0;
  dpi_ = dpi >= 72 ? dpi : 96;
  work_width_ = 0;
  toast_mode_ = false;
  published_ = visible_ = false;

  appearance_ = ap;
  appearance_loaded_ = true;
  dark_ = (appearance_.theme == ThemeMode::kDark) ||
          (appearance_.theme == ThemeMode::kSystem && system_dark);
  skin_.BeginSync(appearance_, skin_user_dir, nullptr, 0, /*synchronous=*/true);
  SyncScene(skin_user_dir);

  if (!EnsureTextFormat(dpi_)) return false;
  ReleaseTextCache();

  const Palette pal = ResolvePalette(appearance_, dark_);
  suzu::render::Appearance render_ap =
      ToRenderAppearance(appearance_, pal, scale_, 0);
  ApplyScene(render_ap);

  suzu::render::CandidateSnapshot render_snap{};
  render_snap.highlighted = snapshot.highlighted;
  render_snap.page_no = snapshot.page_no;
  render_snap.is_last_page = snapshot.is_last_page;
  render_snap.dark_mode = dark_;
  render_snap.elapsed_s = 0.0;
  if (appearance_.show_preedit && !snapshot.preedit.empty()) {
    std::wstring preedit_w;
    transport::Utf8ToWide(snapshot.preedit, preedit_w);
    preedit_w = Ellipsize(preedit_w, kMaxPreeditUnits, /*keep_tail=*/true);
    render_snap.preedit = WideToUtf8(preedit_w);
    if (appearance_.show_ai_badge) {
      render_snap.ai_badge = WideToUtf8(BuildAiBadgeText(snapshot.ai_state));
    }
  }
  render_snap.candidates.reserve(snapshot.candidates.size());
  for (const auto& c : snapshot.candidates) {
    std::wstring text_w;
    transport::Utf8ToWide(c.text, text_w);
    text_w = Ellipsize(text_w, kMaxCandidateUnits, /*keep_tail=*/false);
    render_snap.candidates.push_back(
        suzu::render::CandidateItem{c.label, WideToUtf8(text_w), c.comment});
  }
  has_rows_ = !render_snap.candidates.empty();

  auto measurer = [this](std::string_view utf8, suzu::render::TextRole role,
                         float font_size_px, int font_weight) {
    return MeasureText(utf8, role, font_size_px, font_weight);
  };
  const suzu::render::RenderPipelineConfig pipe = ToRenderPipeline(appearance_, pal);
  const suzu::render::DisplayList& dl =
      render_session_.Build(render_snap, render_ap, scale_, measurer, &pipe);
  width_ = dl.panel_w;
  height_ = dl.panel_h;
  if (width_ <= 0 || height_ <= 0) return false;

  UpdateCanvas();
  Render();
  if (!published_ || bits_ == nullptr || dib_w_ <= 0 || dib_h_ <= 0) return false;

  const size_t bytes = static_cast<size_t>(dib_w_) * static_cast<size_t>(dib_h_) * 4u;
  out.full_w = dib_w_;
  out.full_h = dib_h_;
  out.panel_x = margin_left_;
  out.panel_y = margin_top_;
  out.panel_w = width_;
  out.panel_h = height_;
  out.animated = LiveBackdrop();
  out.scene_failed = scene_failed_;
  out.pbgra.resize(bytes);
  std::memcpy(out.pbgra.data(), bits_, bytes);
  return true;
}

LRESULT CALLBACK CandidateRenderer::WndProc(HWND hwnd,
                                            UINT msg,
                                            WPARAM wparam,
                                            LPARAM lparam) {
  auto* self =
      reinterpret_cast<CandidateRenderer*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
    self = static_cast<CandidateRenderer*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    return TRUE;
  }
  if (self) {
    LRESULT result = 0;
    if (self->HandleSkinMessage(hwnd, msg, wparam, lparam, result)) return result;
  }
  return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace suzu::win::tip
