#include "candidate_renderer.h"
#include "custom_marks.h"
#include "candidate_window_helpers.h"

#include <d2d1.h>
#include <dwrite.h>
#include <dwrite_1.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

#include <suzu/win/skin/skin_codec.h>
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
                                            UINT work_width,
                                            bool in_scene,
                                            bool scene_colors) {
  suzu::render::Appearance out = ap.own;
  out.orientation = ap.vertical ? suzu::render::LayoutOrientation::kVertical
                                : suzu::render::LayoutOrientation::kHorizontal;
  out.font_size = std::clamp(ap.font_size, 12.0f, 24.0f);
  out.label_font_size = std::clamp(ap.label_font_size, 9.0f, 24.0f);
  out.font_weight = std::clamp(ap.font_weight, 100, 900);
  out.label_weight = ap.LabelWeight();
  out.highlight_weight = ap.HighlightWeight();
  out.corner_radius = ap.corner_radius;
  if (in_scene) out.show_highlight = true;   // 场景里有没有选中底板由场景决定
  out.padding_x = ap.panel_padding_x;
  out.padding_y = ap.panel_padding_y;
  out.item_gap = ap.item_spacing;
  out.row_gap = ap.vertical ? ap.item_spacing : kRowGap;
  out.item_padding_x = ap.item_padding_x;
  out.item_height = ap.item_height;
  const float max_width = out.max_width > 0.0f ? out.max_width : kMaxWidth;
  out.max_width = work_width ? std::min(max_width, static_cast<float>(work_width) * 0.9f / scale) : max_width;
  out.min_width = std::min(out.min_width > 0.0f ? out.min_width : kMinWidth, out.max_width);
  out.show_preedit = ap.show_preedit;
  out.show_comment = ap.show_comment;
  out.show_comment_text = ap.show_comment_text;
  out.show_model_badge = ap.show_model_badge;
  out.show_ai_badge = ap.show_ai_badge;
  out.show_pager = ap.show_pagination;
  out.vertical_pager_inline = true;
  out.pager_prev = "\xE2\x80\xB9";  // ‹
  out.pager_next = "\xE2\x80\xBA";  // ›
  out.pager_font_size = ap.pager_font_size;
  out.pager_weight = ap.pager_font_weight;
  if (ap.pager_spacing >= 0.0f || ap.pager_gap >= 0.0f) {
    // 与 Mac 一样：每个箭头占字号的 12/14 宽，两格之间留 pager_spacing。pager_gap 见 SpacePager
    const float size = ap.pager_font_size > 0.0f ? ap.pager_font_size : out.label_font_size;
    out.pager_cell_width = size * 12.0f / 14.0f;
    out.pager_spacing = ap.pager_spacing;
  }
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
  if (ap.has_pager_color) out.palette.pager = HexToRgba(ap.pager_color);
  // 场景有自己的拼音行和标记颜色；用场景配色时，选中时的几种颜色也按场景的
  if (!in_scene && ap.has_preedit_color) out.palette.preedit = HexToRgba(ap.preedit_color);
  if (!in_scene && ap.has_marker_color) out.palette.marker = HexToRgba(ap.marker_color);
  if (in_scene && scene_colors) out.palette.hl_label = out.palette.hl_comment = out.palette.hl_marker = std::nullopt;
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

// 底色比这亮时，玻璃高光换成浅色底的画法
constexpr float kLightPanelLuma = 0.6f;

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

}  // namespace

CandidateRenderer::~CandidateRenderer() {
  Destroy();
  if (scene_canvas_ != nullptr) scene_canvas_->motion.Suspend(AnimationElapsed());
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
    if (FAILED(dwrite_->GetSystemFontCollection(&system_fonts_))) system_fonts_ = nullptr;
  }
  std::wstring family = appearance_.font_family;
  if (family.empty()) family = bundled_fonts_ != nullptr ? kBundledFamily : kFontFamily;
  IDWriteFontCollection* collection = BundledFor(family);
  const int weight = std::clamp(appearance_.font_weight, 100, 900);
  if (format_ != nullptr && format_dpi_ == dpi && format_zoom_ == zoom_ &&
      format_font_size_ == desired_font && format_family_ == family &&
      format_font_weight_ == weight) {
    return true;
  }
  SafeRelease(format_);
  ref_line_valid_ = false;
  ref_format_ = nullptr;
  scale_ = static_cast<float>(dpi) / 96.0f * zoom_;
  if (FAILED(dwrite_->CreateTextFormat(
          family.c_str(), collection, static_cast<DWRITE_FONT_WEIGHT>(weight),
          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
          desired_font * scale_, L"zh-CN", &format_))) {
    format_ = nullptr;
    return false;
  }
  format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  format_dpi_ = dpi;
  format_zoom_ = zoom_;
  format_font_size_ = desired_font;
  format_font_weight_ = weight;
  format_family_ = family;
  format_fonts_ = collection;
  return true;
}

IDWriteFontCollection* CandidateRenderer::BundledFor(const std::wstring& family) {
  if (family == kBundledFamily) return bundled_fonts_;
  if (!IsPixelFamily(family)) return nullptr;
  if (!pixel_fonts_tried_) {
    pixel_fonts_tried_ = true;
    pixel_fonts_ = LoadPixelFonts(dwrite_);
  }
  return pixel_fonts_;
}

void CandidateRenderer::ReleaseTextCache() {
  pixel_blocks_.clear();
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
    suzu::render::TextMetrics& out_metrics,
    float shrink) {
  out_metrics = {};
  if (dwrite_ == nullptr || format_ == nullptr || wide.empty()) return nullptr;
  IDWriteTextLayout* layout = nullptr;
  if (FAILED(dwrite_->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()),
                                       format_, 8192.0f, 1024.0f, &layout)) ||
      layout == nullptr) {
    return nullptr;
  }
  const DWRITE_TEXT_RANGE all{0, static_cast<UINT32>(wide.size())};
  // 这种文字单独选了字体
  IDWriteFontCollection* bundled = format_fonts_;
  if (const std::wstring& own = appearance_.role_fonts[static_cast<size_t>(role)]; !own.empty() && own != format_family_) {
    IDWriteFontCollection* want = BundledFor(own);
    if (IDWriteFontCollection* fonts = want != nullptr ? want : system_fonts_; want != bundled && fonts != nullptr) {
      layout->SetFontCollection(fonts, all);
      bundled = want;
    }
    layout->SetFontFamilyName(own.c_str(), all);
  }
  if (appearance_.role_italic[static_cast<size_t>(role)]) layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, all);
  if (const float gap = appearance_.role_letter_spacing[static_cast<size_t>(role)] * scale_ / shrink; gap != 0.0f) {
    IDWriteTextLayout1* more = nullptr;
    if (SUCCEEDED(layout->QueryInterface(__uuidof(IDWriteTextLayout1), reinterpret_cast<void**>(&more)))) {
      more->SetCharacterSpacing(gap * 0.5f, gap * 0.5f, 0.0f, all);   // 两边各一半，整段仍居中
      more->Release();
    }
  }
  ApplyEmojiFont(layout, wide, bundled != nullptr ? system_fonts_ : nullptr);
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
    // 选中文字可以单独设字号，参考行高按比例换算
    const float base = format_->GetFontSize();
    const float k = font_size_px > 0.0f && std::fabs(font_size_px - base) > 0.05f ? font_size_px / base : 1.0f;
    if (ref_line_valid_ && out_metrics.height > ref_line_height_ * k + 0.5f &&
        SUCCEEDED(layout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,
                                         ref_line_height_ * k, ref_line_baseline_ * k)) &&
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

void CandidateRenderer::LiftPager(suzu::render::Appearance& ap) {
  if (!ap.show_pager || ap.pager_font_size <= 0.0f) return;
  // 箭头的中心比行的中心低多少（像素）
  const auto drop = [&](float size, int weight) {
    suzu::render::TextMetrics m{};
    IDWriteTextLayout* layout =
        BuildDWriteLayout(L"\u203A", suzu::render::TextRole::kPager, size * scale_, weight, m);
    if (layout == nullptr) return 0.0f;
    DWRITE_OVERHANG_METRICS ink{};
    float d = 0.0f;
    if (SUCCEEDED(layout->GetOverhangMetrics(&ink))) {
      d = (layout->GetMaxHeight() + ink.bottom - ink.top - m.height) * 0.5f;
    }
    layout->Release();
    return d;
  };
  const int weight = ap.pager_weight > 0 ? ap.pager_weight : ap.label_weight;
  ap.pager_lift = (drop(ap.pager_font_size, weight) - drop(ap.label_font_size, ap.label_weight)) / scale_;
}

void CandidateRenderer::SpacePager(suzu::render::Appearance& ap) {
  const float size = ap.pager_font_size > 0.0f ? ap.pager_font_size : ap.label_font_size;
  const int weight = ap.pager_weight > 0 ? ap.pager_weight : ap.label_weight;
  struct Arrow {
    float width = 0.0f, left = 0.0f, right = 0.0f;
  };
  const auto measure = [&](const wchar_t* sign) {
    Arrow a;
    suzu::render::TextMetrics m{};
    IDWriteTextLayout* layout = BuildDWriteLayout(sign, suzu::render::TextRole::kPager, size * scale_, weight, m);
    if (layout == nullptr) return a;
    DWRITE_OVERHANG_METRICS ink{};
    if (SUCCEEDED(layout->GetOverhangMetrics(&ink))) a = {m.width / scale_, -ink.left / scale_, (layout->GetMaxWidth() + ink.right) / scale_};
    layout->Release();
    return a;
  };
  const Arrow a = measure(L"\u2039"), b = measure(L"\u203A");
  if (ap.pager_cell_width <= 0.0f) {   // 按箭头本身的宽度排，中间 6
    pager_gap_ = a.width - a.right + 6.0f + b.left;
    return;
  }
  // 两格挨着时，两个箭头看得见的边之间还空着多少
  const float inset = ap.pager_cell_width + (a.width - b.width) * 0.5f - a.right + b.left;
  if (appearance_.pager_gap >= 0.0f) ap.pager_spacing = appearance_.pager_gap - inset;
  pager_gap_ = ap.pager_spacing + inset;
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
  if (options.toast) ShowToast(options.toast);
  else Update(snapshot);
  return published_;
}

void CandidateRenderer::CurrentBackgrounds(suzu::render::Rgba& panel, suzu::render::Rgba& selected) const {
  const Palette pal = ResolvePalette(appearance_, dark_);
  panel = ToRgba(pal.bg);
  selected = ToRgba(pal.hl_bg);
}

void CandidateRenderer::Update(const protocol::SnapshotResponse& snapshot) {
  if (!EnsureCreated()) return;
  // 提示和收起之后很快又弹出，部件接着上次的状态，隔久了才重新演“出现”
  if (toast_mode_ && scene_canvas_ != nullptr) scene_canvas_->motion.Suspend(AnimationElapsed());
  toast_mode_ = false;
  ReloadAppearanceIfNeeded();
  if (!appearance_.show_preedit && snapshot.candidates.empty()) {
    if (scene_canvas_ != nullptr) scene_canvas_->motion.Suspend(AnimationElapsed());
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
      ToRenderAppearance(appearance_, pal, scale_, work_width_, scene_ != nullptr, SceneUsesOwnColors());
  ApplyScene(render_ap);
  render_ap.custom_marks = CustomMarks::Read();
  const float comment_size = render_ap.comment_font_size > 0.0f ? render_ap.comment_font_size : render_ap.font_size * 0.75f;
  render_ap.custom_mark_scale = skin::BadgeScaleAt(zoom_, comment_size, kMarkerSide, render_ap.badge_scale);
  render_ap.badge_scale = skin::BadgeScaleAt(zoom_, render_ap.font_size, kMarkerSide, render_ap.badge_scale);
  LiftPager(render_ap);
  SpacePager(render_ap);
  palette_ = render_ap.palette;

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
  suzu::render::RenderPipelineConfig pipe = ToRenderPipeline(appearance_, pal);
  if (scene_ != nullptr && scene_->has_layout_template) pipe.render_template.kind = scene_->layout_template;
  const suzu::render::DisplayList& dl =
      render_session_.Build(render_snap, render_ap, scale_, measurer, &pipe);
  width_ = dl.panel_w;
  height_ = dl.panel_h;

  UpdateCanvas();
  Render();
  UpdateAnimationTimer();
}

void CandidateRenderer::ShowToast(uint32_t kind) {
  if (!EnsureCreated()) return;
  ReloadAppearanceIfNeeded();
  RefreshDarkMode();
  SyncScene(user_dir_);
  if (!EnsureTextFormat(dpi_)) return;
  ReleaseTextCache();
  if (scene_canvas_ != nullptr) scene_canvas_->motion.Suspend(AnimationElapsed());
  toast_mode_ = true;
  toast_chinese_ = kind == 1;
  toast_voice_ = kind == 3;
  const float s = scale_;
  const std::wstring label = toast_voice_ ? L"千语" : toast_chinese_ ? L"中" : L"英";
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
  const float box_w = std::max(tm.width + pad_x * 2.0f + (toast_voice_ ? (render::kVoiceIcon + render::kVoiceWave) * s : 0.0f), 36.0f * s);
  const float box_h = std::max(tm.height + pad_y * 2.0f, 32.0f * s);
  width_ = static_cast<int>(std::ceil(box_w));
  height_ = static_cast<int>(std::ceil(box_h));
  // 只有一个字，按笔画的实际范围居中：字体在字的上下留白不等，按行高居中会偏低
  toast_x_ = (width_ - tm.width) * 0.5f;
  toast_y_ = (height_ - tm.height) * 0.5f;
  DWRITE_OVERHANG_METRICS ink{};
  if (SUCCEEDED(toast_layout_->GetOverhangMetrics(&ink))) {
    toast_x_ = (width_ - (toast_layout_->GetMaxWidth() + ink.right - ink.left)) * 0.5f;
    toast_y_ = (height_ - (toast_layout_->GetMaxHeight() + ink.bottom - ink.top)) * 0.5f;
  }
  if (toast_voice_) toast_x_ = pad_x + render::kVoiceIcon * s;
  if (scene_ != nullptr) {
    toast_list_ = {};
    toast_list_.canvas_w = toast_list_.panel_w = width_;
    toast_list_.canvas_h = toast_list_.panel_h = height_;
    suzu::render::DrawCommand panel{};
    // 没有整块面板的主题用选中框的样式
    panel.selected = !scene_->panel.enabled;
    panel.layer = panel.selected ? suzu::render::RenderLayer::kHighlight : suzu::render::RenderLayer::kPanelFill;
    panel.rect = suzu::render::RectF{0, 0, static_cast<float>(width_), static_cast<float>(height_)};
    panel.SetCorners(PanelCorners());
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
  anim_timer_ = false;
  anim_ms_ = 0;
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
  SafeRelease(pixel_fonts_);
  bundled_fonts_tried_ = pixel_fonts_tried_ = false;
  format_fonts_ = nullptr;
  ReleasePixelTarget();
  SafeRelease(dwrite_);
  SafeRelease(d2d_);
}

void CandidateRenderer::RefreshDarkMode() noexcept {
  dark_ = appearance_.theme == ThemeMode::kDark ||
          (appearance_.theme == ThemeMode::kSystem && IsSystemDarkMode());
}

float CandidateRenderer::MarkerStroke(float side) const noexcept {
  return std::min(std::max(1.0f * scale_, side / kMarkerSide * 0.075f) * appearance_.badge_stroke, side * 0.3f);
}

void CandidateRenderer::DrawMarker(ID2D1RenderTarget* rt, const suzu::render::DrawCommand& cmd,
                                   float ox, float oy,
                                   ID2D1SolidColorBrush* brush) {
  if (d2d_ == nullptr || rt == nullptr || brush == nullptr) return;
  const float side = std::min(cmd.rect.Width(), cmd.rect.Height());
  if (side <= 0.0f) return;
  const float em = side / kMarkerSide;
  const float thin = std::max(1.0f * scale_, em * 0.075f);   // 默认的线宽
  const float stroke = MarkerStroke(side);
  const float cx = (cmd.rect.left + ox) + side * 0.5f;
  const float cy = (cmd.rect.top + oy) + side * 0.5f;
  const float outer = side * 0.5f - stroke * 0.71f;   // 尖角沿对角线伸出 √2/2 倍线宽，留够才不会被裁平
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
        rt->FillGeometry(g, brush);
      } else {
        rt->DrawGeometry(g, brush, stroke);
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
  // 实心的四瓣没有线，越粗瓣间的缝越窄
  const float gap = std::max(0.5f * scale_, thin * 0.45f) / appearance_.badge_stroke;
  switch (cmd.marker_kind) {
    // 注释里的 ◇ 也画成应用图标里的 ◈，画法同 Mac 的 BadgeGlyph
    case suzu::render::MarkerKind::kHollow:
    case suzu::render::MarkerKind::kNested: {
      diamond(cx, cy, outer, false);
      // 小菱形约为外框的 0.45；线加粗时让出至少一条缝，不与外框连成一片
      const float inside = outer - stroke * 0.71f - std::max(0.5f * scale_, thin * 0.7f);
      diamond(cx, cy, std::max(0.5f, std::min(outer * 0.45f, inside)), true);
      break;
    }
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
  settling_ = false;
  if (scene_ == nullptr) return false;
  SceneCanvas& c = *scene_canvas_;
  const suzu::render::DisplayList& dl = ActiveList();
  if (!suzu::render::BuildSceneWithMotion(dl, *scene_, scale_, elapsed, c.motion, reduced_motion_,
                                          c.frame, render::kPixels) ||
      !c.renderer.Render(c.frame.scene, c.pixels)) {
    return false;
  }
  settling_ = c.frame.settling;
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

suzu::render::Corners CandidateRenderer::PanelCorners() const {
  const float half = std::min(width_, height_) * 0.5f;
  const float radius = std::min(std::clamp(appearance_.corner_radius, 0.0f, suzu::render::kMostCorner) * scale_, half);
  return suzu::render::ResolveCorners(appearance_.own.corners, radius, scale_, half);
}

suzu::render::Rgba CandidateRenderer::TextColor(const suzu::render::DrawCommand& cmd, Look look) const {
  using suzu::render::TextRole;
  const suzu::render::Palette& p = palette_;
  if (OwnDisabledPager(cmd)) return suzu::render::Rgba::FromHexRgba(appearance_.disabled_pager_color);
  if (look == Look::kShown) return cmd.color;
  const bool lit = look == Look::kWet;
  const bool minimal = render_session_.CurrentList().active_template == suzu::render::RenderTemplateKind::kMinimalInline;
  const suzu::render::Rgba on = minimal ? p.hl_bg : p.hl_fg;
  if (cmd.kind == suzu::render::DrawOpKind::kDrawMarker) {
    // 像素场景里平时只是一道刻痕，与注释同色，泡到才亮
    if (scene_ != nullptr && scene_->pixel != nullptr) return lit ? p.hl_marker.value_or(p.marker) : p.comment;
    return lit ? p.hl_marker.value_or(on) : p.marker;
  }
  suzu::render::Rgba soft = on;
  soft.a = static_cast<uint8_t>(std::lround(on.a * std::clamp(appearance_.own.secondary_opacity, 0.0f, 1.0f)));
  switch (cmd.text_role) {
    case TextRole::kCandidate: return lit ? on : p.text;
    case TextRole::kLabel: return lit ? p.hl_label.value_or(soft) : p.label;
    case TextRole::kComment: return lit ? p.hl_comment.value_or(soft) : p.comment;
    default: return cmd.color;
  }
}

bool CandidateRenderer::OwnDisabledPager(const suzu::render::DrawCommand& cmd) const {
  return appearance_.has_disabled_pager_color && cmd.dim && cmd.kind == suzu::render::DrawOpKind::kDrawText &&
         cmd.text_role == suzu::render::TextRole::kPager;
}

bool CandidateRenderer::TextKind(const suzu::render::DrawCommand& cmd, Look look, GlowText& which, bool& active) const {
  using suzu::render::TextRole;
  if (cmd.kind == suzu::render::DrawOpKind::kDrawMarker) which = GlowText::kMarker;
  else if (cmd.kind != suzu::render::DrawOpKind::kDrawText) return false;
  else if (cmd.text_role == TextRole::kCandidate) which = GlowText::kText;
  else if (cmd.text_role == TextRole::kLabel) which = GlowText::kLabel;
  else if (cmd.text_role == TextRole::kComment) which = GlowText::kComment;
  else if (cmd.text_role == TextRole::kPager) which = GlowText::kPager;
  else return false;
  active = which == GlowText::kPager ? cmd.dim : look == Look::kShown ? cmd.selected : look == Look::kWet;
  return true;
}

const TextStyle* CandidateRenderer::StyleOf(const suzu::render::DrawCommand& cmd, Look look) const {
  GlowText which{};
  bool active = false;
  if (toast_mode_ || !TextKind(cmd, look, which, active)) return nullptr;
  const TextStyle& s = appearance_.Style(which, active);
  return s.Any() ? &s : nullptr;
}

suzu::render::TextImage CandidateRenderer::FillImageOf(const std::string& name) {
  if (!::suzu::win::skin::IsValidSkinName(name)) return {};
  const std::wstring path = ::suzu::win::skin::SkinsDir(preview_dir_.empty() ? user_dir_ : preview_dir_) + L"\\" + std::wstring(name.begin(), name.end());   // 合规的名字只有 ASCII
  WIN32_FILE_ATTRIBUTE_DATA attr{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) return {};
  if (fill_images_.size() >= 20 && fill_images_.count(name) == 0) fill_images_.clear();
  FillImage& image = fill_images_[name];
  if (CompareFileTime(&image.mtime, &attr.ftLastWriteTime) != 0) {
    image = LoadFillImage(path);
    image.mtime = attr.ftLastWriteTime;
  }
  if (image.width == 0) return {};
  return {image.pixels.data(), image.width, image.height};
}

float CandidateRenderer::TextTop(const suzu::render::DrawCommand& cmd) const {
  const float lift = scene_ != nullptr ? suzu::render::SceneTextLift(*scene_, cmd, scale_) : 0.0f;
  return -static_cast<float>(render_session_.CurrentList().panel_y) - lift;
}

std::vector<uint8_t> CandidateRenderer::MakeStyled(Look look, int full_w, int full_h) {
  const suzu::render::DisplayList& dl = render_session_.CurrentList();
  std::vector<uint8_t> back, front;
  // 每种文字的每个状态画一次
  for (size_t k = 0; k < appearance_.styles.size() * 2; ++k) {
    const GlowText kind = static_cast<GlowText>(k / 2);
    const bool lit = k % 2 != 0;
    const TextStyle& style = appearance_.Style(kind, lit);
    if (toast_mode_ || !style.Any()) continue;
    ID2D1SolidColorBrush* brush = nullptr;
    if (FAILED(rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), &brush))) return {};
    std::vector<suzu::render::TextRun> runs;
    rt_->BeginDraw();
    rt_->Clear(D2D1::ColorF(0, 0, 0, 0));
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(margin_left_), static_cast<float>(margin_top_)));
    for (const suzu::render::DrawCommand& cmd : dl.commands) {
      GlowText which{};
      bool active = false;
      if (!TextKind(cmd, look, which, active) || which != kind || active != lit) continue;
      // 字淡，光也淡
      const suzu::render::Rgba color = TextColor(cmd, look);
      const float ox = -static_cast<float>(dl.panel_x), oy = TextTop(cmd);
      DrawTextCommand(cmd, ox, oy, {255, 255, 255, color.a}, brush);
      suzu::render::RectF box{cmd.rect.left + ox + margin_left_, cmd.rect.top + oy + margin_top_, cmd.rect.right + ox + margin_left_, cmd.rect.bottom + oy + margin_top_};
      if (const float spare = (box.Height() - cmd.font_size_px) * 0.5f; cmd.kind == suzu::render::DrawOpKind::kDrawText && cmd.font_size_px > 0.0f && spare > 0.0f) {
        box.top += spare, box.bottom -= spare;   // 行高里的空白不算，渐变从字的上沿铺到下沿
      }
      runs.push_back({box, color});
    }
    const HRESULT hr = rt_->EndDraw();
    SafeRelease(brush);
    if (FAILED(hr)) return {};
    if (runs.empty()) continue;
    GdiFlush();
    if (back.empty()) {
      back.assign(static_cast<size_t>(full_w) * full_h * 4, 0);
      front = back;
    }
    suzu::render::PaintText(static_cast<const uint8_t*>(bits_), full_w, full_h, runs, style, FillImageOf(appearance_.fill_images[k / 2][k % 2]), scale_, back, front);
  }
  // 所有的光和投影都在所有的字下面
  for (size_t p = 0; p < front.size(); p += 4) {
    const int rest = 255 - front[p + 3];
    if (rest == 255) std::memcpy(&front[p], &back[p], 4);
    else if (rest > 0) for (size_t i = p; i < p + 4; ++i) front[i] = static_cast<uint8_t>(std::min(255, front[i] + (back[i] * rest + 127) / 255));
  }
  return front;
}

void CandidateRenderer::DrawStyled(const std::vector<uint8_t>& pixels, int full_w, int full_h) {
  if (pixels.empty()) return;
  ID2D1Bitmap* bitmap = nullptr;
  if (FAILED(rt_->CreateBitmap(D2D1::SizeU(full_w, full_h), pixels.data(), full_w * 4,
                               D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                               &bitmap))) return;
  const float x = -static_cast<float>(margin_left_), y = -static_cast<float>(margin_top_);
  rt_->DrawBitmap(bitmap, D2D1::RectF(x, y, x + full_w, y + full_h), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
  bitmap->Release();
}

void CandidateRenderer::DrawTextCommand(const suzu::render::DrawCommand& cmd, float ox, float oy,
                                        suzu::render::Rgba color, ID2D1SolidColorBrush* brush) {
  if (DrawBlocks(cmd, ox, oy, color)) return;
  const bool marker = cmd.kind == suzu::render::DrawOpKind::kDrawMarker;
  brush->SetColor(ToD2D(color));
  if (marker && cmd.marker_kind != suzu::render::MarkerKind::kCustom) {
    DrawMarker(rt_, cmd, ox, oy, brush);
    return;
  }
  const CachedLayout* cl = FindOrCreateLayout(render_session_.CurrentList().TextOf(cmd),
                                              marker ? suzu::render::TextRole::kComment : cmd.text_role,
                                              cmd.font_size_px, cmd.font_weight);
  if (cl == nullptr || cl->layout == nullptr) return;
  brush->SetOpacity(OwnDisabledPager(cmd) ? 1.0f : cmd.opacity);
  ID2D1SolidColorBrush* dim = nullptr;
  if (!marker && !cl->dim_ranges.empty() &&
      SUCCEEDED(rt_->CreateSolidColorBrush(brush->GetColor(), D2D1::BrushProperties(0.45f), &dim))) {
    for (const DWRITE_TEXT_RANGE& range : cl->dim_ranges) cl->layout->SetDrawingEffect(dim, range);
  }
  rt_->DrawTextLayout(D2D1::Point2F(std::round(cmd.rect.left + ox), std::round(cmd.rect.top + oy)),
                      cl->layout, brush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
  if (dim != nullptr) {
    for (const DWRITE_TEXT_RANGE& range : cl->dim_ranges) cl->layout->SetDrawingEffect(nullptr, range);
    dim->Release();
  }
  brush->SetOpacity(1.0f);
}

void CandidateRenderer::HandInk(int full_w, int full_h) {
  ink_ = false;
  suzu::render::PixelInk ink;
  // 中英提示仍由平台画：它要按实际底色保证看得清
  if (!toast_mode_ && (scene_->pixel != nullptr || scene_->transitions.select.TakesText())) {
    const suzu::render::DisplayList& dl = render_session_.CurrentList();
    // 抬高的选中文字会超出候选框，四周多留一圈
    ink.margin = static_cast<int>(std::ceil(24.0f * scale_));
    ink.width = dl.canvas_w + ink.margin * 2;
    ink.height = dl.canvas_h + ink.margin * 2;
    ink.stride = ink.width * 4;
    // 借候选窗的位图画，再把候选框一带搬出来。窗口外面的文字反正看不见
    const int left = margin_left_ - dl.panel_x - ink.margin, top = margin_top_ - dl.panel_y - ink.margin;
    const int x0 = std::max(0, left), x1 = std::min(full_w, left + ink.width);
    const int y0 = std::max(0, top), y1 = std::min(full_h, top + ink.height);
    ID2D1SolidColorBrush* brush = nullptr;
    if (x0 < x1 && SUCCEEDED(rt_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), &brush))) {
      ink_ = true;
      for (const bool lit : {false, true}) {
        const Look look = lit ? Look::kWet : Look::kDry;
        const std::vector<uint8_t> styled = MakeStyled(look, full_w, full_h);
        rt_->BeginDraw();
        rt_->Clear(D2D1::ColorF(0, 0, 0, 0));
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        rt_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(margin_left_), static_cast<float>(margin_top_)));
        DrawStyled(styled, full_w, full_h);
        for (const suzu::render::DrawCommand& cmd : dl.commands) {
          if (cmd.kind != suzu::render::DrawOpKind::kDrawText && cmd.kind != suzu::render::DrawOpKind::kDrawMarker) continue;
          if (const TextStyle* s = StyleOf(cmd, look); s != nullptr && s->Replaces() && !styled.empty()) continue;
          DrawTextCommand(cmd, -static_cast<float>(dl.panel_x), TextTop(cmd), TextColor(cmd, look), brush);
        }
        if (FAILED(rt_->EndDraw())) {
          ink_ = false;
          break;
        }
        GdiFlush();
        std::vector<uint8_t>& to = lit ? ink.wet : ink.dry;
        to.resize(static_cast<size_t>(ink.stride) * ink.height);
        for (int y = y0; y < y1; ++y) {
          std::memcpy(&to[static_cast<size_t>(y - top) * ink.stride + static_cast<size_t>(x0 - left) * 4],
                      static_cast<const uint8_t*>(bits_) + (static_cast<size_t>(y) * full_w + x0) * 4,
                      static_cast<size_t>(x1 - x0) * 4);
        }
      }
    }
    SafeRelease(brush);
    if (!ink_) ink = {};
  }
  scene_canvas_->renderer.SetInk(std::move(ink));
}

namespace {

// 中英提示的字和底色太接近就换成黑或白：看不见提示，用户会以为输入法失效了。
suzu::render::Rgba ReadableOn(const suzu::render::Rgba& text, const suzu::render::Rgba& bg) {
  if (bg.a < 128) return text;  // 底色主要取决于后面的窗口，判断不了
  const auto luminance = [](const suzu::render::Rgba& c) {
    const auto linear = [](uint8_t v) {
      const float f = v / 255.0f;
      return f <= 0.04045f ? f / 12.92f : std::pow((f + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b);
  };
  const float a = text.a / 255.0f;
  const auto over = [a](uint8_t t, uint8_t b) { return static_cast<uint8_t>(t * a + b * (1.0f - a)); };
  const float lt = luminance({over(text.r, bg.r), over(text.g, bg.g), over(text.b, bg.b)});
  const float lb = luminance(bg);
  if ((std::max(lt, lb) + 0.05f) / (std::min(lt, lb) + 0.05f) >= 2.0f) return text;
  return lb > 0.18f ? suzu::render::Rgba{0x1F, 0x1F, 0x1F} : suzu::render::Rgba{0xFF, 0xFF, 0xFF};
}

// 预乘 BGRA 画面里一块区域的平均颜色
suzu::render::Rgba AverageColor(const uint8_t* px, int w, int h, int left, int top, int right, int bottom) {
  uint64_t b = 0, g = 0, r = 0, a = 0, n = 0;
  for (int y = std::max(top, 0); y < std::min(bottom, h); ++y) {
    for (int x = std::max(left, 0); x < std::min(right, w); ++x, ++n) {
      const uint8_t* p = px + (static_cast<size_t>(y) * w + x) * 4;
      b += p[0]; g += p[1]; r += p[2]; a += p[3];
    }
  }
  if (n == 0 || a == 0) return {0, 0, 0, 0};
  const auto c = [a](uint64_t v) { return static_cast<uint8_t>(std::min<uint64_t>(v * 255 / a, 255)); };
  return {c(r), c(g), c(b), static_cast<uint8_t>(a / n)};
}

}  // namespace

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
  const suzu::render::Corners round = PanelCorners();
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
  if (scene_ != nullptr) {
    ApplySceneColors(toast_colors);
    if (!scene_->panel.enabled) toast_colors.text = toast_colors.preedit = toast_colors.hl_fg;
  }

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
    if (text_dirty_) {
      text_dirty_ = false;
      ink_ = false;
      if (scene_ != nullptr) HandInk(full_w, full_h);
      styled_ = ink_ ? std::vector<uint8_t>{} : MakeStyled(Look::kShown, full_w, full_h);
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
                                    float r, float b, suzu::render::Corners corners) {
        const float sp = std::round(st.spread * s);
        for (float& c : corners) c += sp;
        skin_.DrawShadow(rt_, slot,
                         skin::RectF{std::round(l) - sp, std::round(t) - sp,
                                     std::round(r) + sp, std::round(b) + sp},
                         corners, st.radius * s, st.color, std::round(st.offset_x * s),
                         std::round(st.offset_y * s));
      };
      auto draw_system_shadow = [&] {
        for (int k = kShadowSteps; k >= 1; --k) {
          const float e = static_cast<float>(sys_shadow_) * k / kShadowSteps;
          brush->SetColor(D2D1::ColorF(0, 0, 0, 0.022f));
          suzu::render::Corners out = round;
          for (float& c : out) c += e;
          FillBox(d2d_, rt_, D2D1::RectF(-e, -e + e * 0.3f, w + e, h + e * 1.3f), out, brush);
        }
      };

      const bool scene = DrawScene(elapsed);

      if (toast_mode_) {
        if (!scene) {
          if (ap.shadow_mode == ShadowMode::kSystem) {
            draw_system_shadow();
          } else if (ap.shadow_mode == ShadowMode::kCustom) {
            draw_custom_shadow(0, ap.shadow, 0, 0, w, h, round);
          }
          brush->SetColor(pal.bg);
          FillBox(d2d_, rt_, D2D1::RectF(0, 0, w, h), round, brush);
          // 背景图和蒙版与候选框一样画：配色是照着它们选的，只画底色会出现白底白字
          const bool image = ap.decorations_enabled && skin_.HasBackground();
          if (image) {
            PanelClip clip(d2d_, rt_, w, h, round);
            skin_.DrawBackground(rt_, ap, w, h, elapsed, s);
          }
          if (!image || ap.HasBorder() || ap.shadow_mode == ShadowMode::kSystem) {
            brush->SetColor(pal.border);
            StrokeBox(d2d_, rt_, D2D1::RectF(0, 0, w, h), round, 0.5f, brush, 1.0f);
          }
        }
        if (toast_layout_ != nullptr) {
          // 当作选中卡片画时，字随卡片一起抬起
          const float lift = scene && !toast_list_.commands.empty()
                                 ? suzu::render::SceneTextLift(*scene_, toast_list_.commands.front(), s) : 0.0f;
          // 底画完先落到位图上，按实际画出来的颜色判断字看不看得清
          suzu::render::Rgba under{0, 0, 0, 0};
          if (SUCCEEDED(rt_->EndDraw())) {
            GdiFlush();
            const int x0 = margin_left_ + width_ / 4;
            const int y0 = margin_top_ + height_ / 4 - static_cast<int>(lift);
            under = AverageColor(static_cast<const uint8_t*>(bits_), full_w, full_h, x0, y0,
                                 x0 + width_ / 2, y0 + height_ / 2);
          }
          rt_->BeginDraw();
          brush->SetColor(ToD2D(ReadableOn(toast_chinese_ ? toast_colors.preedit : toast_colors.text, under)));
          rt_->DrawTextLayout(D2D1::Point2F(std::round(toast_x_), std::round(toast_y_ - lift)),
                              toast_layout_, brush,
                              D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
          if (toast_voice_) DrawVoice(brush, lift);
        }
      } else {
        // 消费 suzu::render::DisplayList 指令流
        std::vector<const suzu::render::DrawCommand*> order;
        order.reserve(dl.commands.size());
        for (const suzu::render::DrawCommand& cmd : dl.commands) order.push_back(&cmd);
        const auto is_text = [](const suzu::render::DrawCommand& c) {
          return c.kind == suzu::render::DrawOpKind::kDrawText || c.kind == suzu::render::DrawOpKind::kDrawMarker;
        };
        // 有样式的文字时先画完各候选的底板，再画光和投影，最后画字，不会被旁边的底板盖住
        if (!styled_.empty()) std::stable_partition(order.begin(), order.end(), [&](const auto* c) { return !is_text(*c); });
        bool styled_drawn = styled_.empty();
        for (const suzu::render::DrawCommand* next : order) {
          const suzu::render::DrawCommand& cmd = *next;
          if (scene && suzu::render::SceneConsumes(cmd)) continue;
          if (scene && ink_ && is_text(cmd)) continue;  // 场景已经画了
          if (!styled_drawn && is_text(cmd)) {
            DrawStyled(styled_, full_w, full_h);
            styled_drawn = true;
          }
          // 选中框被场景抬起时，框里的文字和标记一起上移
          const float cmd_oy = dl_oy - (scene ? suzu::render::SceneTextLift(*scene_, cmd, s) : 0.0f);
          switch (cmd.kind) {
            case suzu::render::DrawOpKind::kDrawShadow:
              if (cmd.layer == suzu::render::RenderLayer::kBackdrop) {
                if (ap.shadow_mode == ShadowMode::kSystem) {
                  draw_system_shadow();
                } else if (ap.shadow_mode == ShadowMode::kCustom) {
                  draw_custom_shadow(0, ap.shadow, 0, 0, w, h, round);
                }
              } else if (cmd.layer == suzu::render::RenderLayer::kHighlight &&
                         ap.highlight_shadow) {
                PanelClip clip(d2d_, rt_, w, h, round);
                const float sp = std::round(ap.hl_shadow.spread * s);
                const float ox_s = std::round(ap.hl_shadow.offset_x * s);
                const float oy_s = std::round(ap.hl_shadow.offset_y * s);
                const float hl_l = cmd.rect.left + dl_ox + sp - ox_s;
                const float hl_t = cmd.rect.top + dl_oy + sp - oy_s;
                const float hl_r = cmd.rect.right + dl_ox - sp - ox_s;
                const float hl_b = cmd.rect.bottom + dl_oy - sp - oy_s;
                // 这条指令的圆角已经加过扩展，下面还会再加
                suzu::render::Corners own = suzu::render::EvenCorners(std::max(0.0f, cmd.radius - sp));
                for (const suzu::render::DrawCommand& c : dl.commands) {
                  if (c.selected && c.kind == suzu::render::DrawOpKind::kFillRoundedRect && c.layer == suzu::render::RenderLayer::kHighlight) own = c.AllCorners();
                }
                draw_custom_shadow(1, ap.hl_shadow, hl_l, hl_t, hl_r, hl_b, own);
              }
              break;

            case suzu::render::DrawOpKind::kFillRoundedRect: {
              if (cmd.selected && !ap.own.show_highlight) break;   // 不画选中底板，描边和高光也不画
              const suzu::render::Corners corners = cmd.AllCorners();
              const D2D1_RECT_F rc_d2d = D2D1::RectF(
                  std::round(cmd.rect.left + dl_ox), std::round(cmd.rect.top + dl_oy),
                  std::round(cmd.rect.right + dl_ox), std::round(cmd.rect.bottom + dl_oy));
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
                  FillBox(d2d_, rt_, rc_d2d, corners, grad);
                  grad->Release();
                }
              } else {
                brush->SetColor(ToD2D(cmd.color));
                brush->SetOpacity(cmd.opacity);
                FillBox(d2d_, rt_, rc_d2d, corners, brush);
                brush->SetOpacity(1.0f);
              }
              if (cmd.layer == suzu::render::RenderLayer::kPanelFill) {
                if (ap.decorations_enabled && skin_.HasBackground()) {
                  PanelClip clip(d2d_, rt_, w, h, corners);
                  skin_.DrawBackground(rt_, ap, w, h, elapsed, s);
                }
                if (ap.glass_sheen) {
                  // 顶部柔和琉璃反光带 + 1px 冰晶内高光描边
                  PanelClip clip(d2d_, rt_, w, h, corners);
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
                  if (Luma(pal.bg) > kLightPanelLuma) {
                    // 浅色底上看不出白光，改为往下逐渐压暗，衬出上面的反光
                    sheen.primary_color = suzu::render::Rgba{0, 0, 0, 0};
                    sheen.secondary_color = suzu::render::Rgba{0, 0, 0, 36};
                    const D2D1_RECT_F shade_rc = D2D1::RectF(0.0f, h * 0.48f, w, h);
                    if (ID2D1LinearGradientBrush* sb =
                            CreateLinearGradientBrush(rt_, shade_rc, sheen, 1.0f)) {
                      rt_->FillRectangle(shade_rc, sb);
                      sb->Release();
                    }
                  }
                  brush->SetColor(D2D1::ColorF(0.82f, 0.92f, 1.0f, 0.28f));
                  StrokeBox(d2d_, rt_, D2D1::RectF(0, 0, w, h), corners, 1.0f, brush, 1.0f);
                }
                if (!ap.HasBorder() && ap.shadow_mode == ShadowMode::kSystem &&
                    dl.active_template != suzu::render::RenderTemplateKind::kMinimalInline) {
                  brush->SetColor(pal.border);
                  StrokeBox(d2d_, rt_, D2D1::RectF(0, 0, w, h), corners, 0.5f, brush, 1.0f);
                }
              } else if (cmd.layer == suzu::render::RenderLayer::kHighlight && cmd.selected) {
                if (ap.highlight_border.Visible()) {
                  brush->SetColor(Hex(ap.highlight_border_color));
                  FillSegmentedStroke(d2d_, rt_, brush, ap.highlight_border, rc_d2d, corners, s);
                }
                if (!ap.glass_sheen) break;
                if (Luma(pal.bg) > kLightPanelLuma && ap.render_template != "minimal_inline") {
                  // 与底板一样，选中框的上半截也有反光
                  suzu::render::MaterialSpec gloss{};
                  gloss.kind = suzu::render::MaterialKind::kLinearGradient;
                  gloss.primary_color = suzu::render::Rgba{255, 255, 255, 110};
                  gloss.secondary_color = suzu::render::Rgba{255, 255, 255, 0};
                  gloss.angle_deg = 90.0f;
                  const float mid = rc_d2d.top + (rc_d2d.bottom - rc_d2d.top) * 0.48f;
                  const D2D1_RECT_F gloss_rc = D2D1::RectF(rc_d2d.left, rc_d2d.top, rc_d2d.right, mid);
                  if (ID2D1LinearGradientBrush* gb = CreateLinearGradientBrush(rt_, gloss_rc, gloss, 1.0f)) {
                    rt_->PushAxisAlignedClip(gloss_rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    FillBox(d2d_, rt_, rc_d2d, corners, gb);
                    rt_->PopAxisAlignedClip();
                    gb->Release();
                  }
                }
                // 选中高亮胶囊顶部 1px 冰晶镜面内高光线
                brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.42f));
                StrokeBox(d2d_, rt_, rc_d2d, corners, 0.75f, brush, 1.0f);
              }
              break;
            }

            case suzu::render::DrawOpKind::kStrokeRoundedRect: {
              brush->SetColor(ToD2D(cmd.color));
              brush->SetOpacity(cmd.opacity);
              const D2D1_RECT_F rc_d2d = D2D1::RectF(
                  cmd.rect.left + dl_ox, cmd.rect.top + dl_oy,
                  cmd.rect.right + dl_ox, cmd.rect.bottom + dl_oy);
              StrokeBox(d2d_, rt_, rc_d2d, cmd.AllCorners(), 0.0f, brush, cmd.stroke_width);
              brush->SetOpacity(1.0f);
              break;
            }

            case suzu::render::DrawOpKind::kDrawText:
            case suzu::render::DrawOpKind::kDrawMarker:
              if (const TextStyle* own = StyleOf(cmd, Look::kShown); own != nullptr && own->Replaces() && !styled_.empty()) break;   // 已经画了
              DrawTextCommand(cmd, dl_ox, cmd_oy, TextColor(cmd, Look::kShown), brush);
              break;

            default:
              break;
          }
        }

        // 自上而下：面板描边（场景主题自带边缘）、九宫格边缘花边、顶层挂件
        if (!scene && ap.HasBorder()) {
          brush->SetColor(Hex(ap.border_color));
          if (ap.border_segmented) {
            FillSegmentedStroke(d2d_, rt_, brush, ap.border_segments, D2D1::RectF(0, 0, w, h), round, s);
          } else {
            DrawPanelBorder(d2d_, rt_, brush, ap, w, h, round, s);
          }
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
        render::Publish(*surface_, layout, bits_, reach_);
      }
      visible_ = published_ = true;
    }
    break;
  }
  ReleaseDC(nullptr, screen);
}

void CandidateRenderer::ApplyPreviewRequests(const suzu::render::DisplayList& dl) {
  const bool restart = std::exchange(preview_restart_, false);
  const int play = std::exchange(preview_play_, -1);
  if (scene_ == nullptr) return;
  suzu::render::SceneMotionState& motion = scene_canvas_->motion;
  motion.reactions.Hold(preview_hold_.kind, preview_hold_.source, preview_hold_.state);
  // 指定时刻的画面从“出现”已经演完的样子开始
  if (restart) suzu::render::BuildSceneWithMotion(dl, *scene_, scale_, AnimationElapsed() - 60.0, motion, false, scene_canvas_->frame, render::kPixels);
  if (play >= 0 && play <= static_cast<int>(suzu::render::kSceneEvents)) motion.reactions.Play(static_cast<suzu::render::SceneEvent>(play));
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
  zoom_ = 1.0f;
  work_width_ = 0;
  toast_mode_ = false;
  published_ = visible_ = false;

  appearance_ = ap;
  appearance_loaded_ = true;
  dark_ = (appearance_.theme == ThemeMode::kDark) ||
          (appearance_.theme == ThemeMode::kSystem && system_dark);
  skin_.BeginSync(appearance_, skin_user_dir, nullptr, 0, /*synchronous=*/true);
  SyncScene(skin_user_dir);
  if (scene_canvas_ != nullptr) scene_canvas_->frame.roomy = preview_roomy_;
  preview_dir_ = skin_user_dir;
  reduced_motion_ = false;

  if (!EnsureTextFormat(dpi_)) return false;
  ReleaseTextCache();

  const Palette pal = ResolvePalette(appearance_, dark_);
  suzu::render::Appearance render_ap =
      ToRenderAppearance(appearance_, pal, scale_, 0, scene_ != nullptr, SceneUsesOwnColors());
  ApplyScene(render_ap);
  LiftPager(render_ap);
  SpacePager(render_ap);
  palette_ = render_ap.palette;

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
  suzu::render::RenderPipelineConfig pipe = ToRenderPipeline(appearance_, pal);
  if (scene_ != nullptr && scene_->has_layout_template) pipe.render_template.kind = scene_->layout_template;
  const suzu::render::DisplayList& dl =
      render_session_.Build(render_snap, render_ap, scale_, measurer, &pipe);
  width_ = dl.panel_w;
  height_ = dl.panel_h;
  if (width_ <= 0 || height_ <= 0) return false;

  UpdateCanvas();
  ApplyPreviewRequests(dl);
  Render();
  if (!published_ || bits_ == nullptr || dib_w_ <= 0 || dib_h_ <= 0) return false;

  const size_t bytes = static_cast<size_t>(dib_w_) * static_cast<size_t>(dib_h_) * 4u;
  out.full_w = dib_w_;
  out.full_h = dib_h_;
  out.panel_x = margin_left_;
  out.panel_y = margin_top_;
  out.panel_w = width_;
  out.panel_h = height_;
  out.animated = LiveBackdrop() || settling_;
  out.scene_failed = scene_failed_;
  out.clipped = canvas_clipped_;
  out.pager_gap = pager_gap_;
  out.reach = reach_;
  out.regions = suzu::render::CollectHitRegions(dl);
  const float dx = static_cast<float>(margin_left_ - dl.panel_x);
  const float dy = static_cast<float>(margin_top_ - dl.panel_y);
  for (suzu::render::HitRegion& h : out.regions) {
    // 场景可以把选中候选整个抬高，点选范围跟着走
    suzu::render::DrawCommand probe{};
    probe.selected = h.selected;
    const float lift = scene_ != nullptr ? suzu::render::SceneTextLift(*scene_, probe, scale_) : 0.0f;
    h.rect = {h.rect.left + dx, h.rect.top + dy - lift, h.rect.right + dx, h.rect.bottom + dy - lift};
  }
  if (scene_ != nullptr) out.scene_parts = suzu::render::CollectSceneParts(dl, *scene_, scale_);
  for (suzu::render::ScenePart& p : out.scene_parts) {
    p.x += dx;
    p.y += dy;
    p.anchor = {p.anchor.left + dx, p.anchor.top + dy, p.anchor.right + dx, p.anchor.bottom + dy};
  }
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
