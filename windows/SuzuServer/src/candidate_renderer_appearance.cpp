#include "candidate_renderer.h"
#include "english_state.h"

// 候选窗的外观读取、窗口范围（阴影、装饰、挂件）和装饰动画。绘制见 candidate_renderer.cpp。

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>

namespace suzu::win::tip {

namespace {

constexpr ULONGLONG kAppearanceCheckIntervalMs = 250;
// 外观文件没变时，隔这么久查一次装饰图片有没有被覆盖
constexpr ULONGLONG kSkinCheckIntervalMs = 2000;
constexpr DWORD kMaxAppearanceBytes = 256 * 1024;

// 面板四周的阴影宽度（96 DPI 像素）。窗口比面板大这么一圈，阴影画在这一圈里。
constexpr float kShadowSize = 8.0f;

bool ReadText(const std::wstring& path, DWORD size, std::string& text) {
  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  text.assign(size, '\0');
  DWORD total = 0;
  while (total < size) {
    DWORD got = 0;
    if (!ReadFile(f, &text[total], size - total, &got, nullptr) || got == 0) break;
    total += got;
  }
  CloseHandle(f);
  text.resize(total);
  return true;
}

}  // namespace

void CandidateRenderer::ReloadWindowScale() {
  if (prefs_path_.empty()) return;
  WIN32_FILE_ATTRIBUTE_DATA attr{};
  if (!GetFileAttributesExW(prefs_path_.c_str(), GetFileExInfoStandard, &attr)) {
    zoom_ = 1.0f;
    prefs_mtime_ = {};
    return;
  }
  if (CompareFileTime(&attr.ftLastWriteTime, &prefs_mtime_) == 0) return;
  std::string json;
  if (attr.nFileSizeHigh != 0 || attr.nFileSizeLow > kMaxAppearanceBytes ||
      !ReadText(prefs_path_, attr.nFileSizeLow, json)) return;
  zoom_ = server::ParseWindowScale(json);
  prefs_mtime_ = attr.ftLastWriteTime;
}

void CandidateRenderer::ReloadAppearanceIfNeeded() {
  const ULONGLONG now = GetTickCount64();
  // 文件不存在时（新装默认如此）也按间隔节流，不再每个键都查一次磁盘。
  if (last_appearance_check_ms_ != 0 &&
      now - last_appearance_check_ms_ < kAppearanceCheckIntervalMs) {
    return;
  }
  last_appearance_check_ms_ = now;
  ReloadWindowScale();

  const std::wstring path = user_dir_ + L"\\suzu_appearance.json";

  WIN32_FILE_ATTRIBUTE_DATA attr{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) {
    return;
  }
  if (appearance_loaded_ &&
      CompareFileTime(&attr.ftLastWriteTime, &appearance_mtime_) == 0) {
    // 设置程序可能用同一个文件名覆盖了图片，隔一会儿查一次修改时间
    if (now - last_skin_check_ms_ >= kSkinCheckIntervalMs) {
      last_skin_check_ms_ = now;
      skin_.BeginSync(appearance_, user_dir_, hwnd_, kMsgSkinReady);
    }
    return;
  }
  if (attr.nFileSizeHigh != 0 || attr.nFileSizeLow == 0 ||
      attr.nFileSizeLow > kMaxAppearanceBytes) {
    return;
  }

  std::string json;
  if (!ReadText(path, attr.nFileSizeLow, json)) return;

  // 读到写了一半的文件时解析失败，保留原来的外观，下次再读
  AppearanceConfig cfg{};
  if (!ParseAppearanceJson(json, cfg)) {
    return;
  }
  appearance_ = cfg;
  appearance_mtime_ = attr.ftLastWriteTime;
  appearance_loaded_ = true;
  last_skin_check_ms_ = now;
  skin_.BeginSync(appearance_, user_dir_, hwnd_, kMsgSkinReady);
}

namespace {

// 用户在绘境里选了“根据系统状态减少动画”，并且系统关了“动画效果”或正在节电。默认不跟随，免得以为主题坏了；
// 开关是用户目录里的一个标记文件，与 Mac 相同，换主题不受影响。
bool HoldsStill(const std::wstring& user_dir) {
  if (user_dir.empty() || GetFileAttributesW((user_dir + L"\\motion_follow_system.enabled").c_str()) == INVALID_FILE_ATTRIBUTES) return false;
  BOOL animate = TRUE;
  if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0) && !animate) return true;
  SYSTEM_POWER_STATUS power{};
  return GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1;
}

}  // namespace

void CandidateRenderer::SyncScene(const std::wstring& user_dir) {
  const SceneLibrary::Result r = shared_->scenes.Load(user_dir, appearance_.scene_theme);
  scene_failed_ = r.failed;
  suzu::render::SceneAdjust adjust;
  adjust.light = appearance_.scene_light;
  adjust.shadow = appearance_.scene_shadow;
  adjust.speed = appearance_.scene_speed;
  adjust.recolor = !SceneUsesOwnColors();
  adjust.panel = suzu::render::Rgba::FromHexRgba(appearance_.panel_bg);
  adjust.selected = suzu::render::Rgba::FromHexRgba(appearance_.highlight_bg);
  if (r.theme != nullptr && r.theme->user_colors) {
    adjust.recolor = true;
    CurrentBackgrounds(adjust.panel, adjust.selected);
  }
  if (r.theme == nullptr || adjust == suzu::render::SceneAdjust{}) {
    scene_ = r.theme;
  } else if (scene_ == nullptr || scene_source_ != r.theme || !(scene_adjust_ == adjust)) {
    auto theme = std::make_shared<suzu::render::SceneTheme>(*r.theme);
    theme->Adjust(adjust);
    scene_ = std::move(theme);
  }
  // 同一个主题改了内容（在绘境里编辑）时接着演，不从“出现”重来
  if (scene_canvas_ != nullptr && scene_id_ != appearance_.scene_theme) scene_canvas_->motion.Reset();
  scene_id_ = appearance_.scene_theme;
  scene_source_ = r.theme;
  scene_adjust_ = adjust;
  if (scene_ != nullptr && scene_canvas_ == nullptr) {
    scene_canvas_ = shared_->scenes.Borrow();
    if (preview_time_ >= 0.0) scene_canvas_->motion.Reset();  // 预览的时刻由调用方给，接不上别处留下的状态
  }
  if (scene_ == nullptr) scene_canvas_.reset();
  reduced_motion_ = HoldsStill(user_dir);
}

void CandidateRenderer::ApplyScene(suzu::render::Appearance& ap) const {
  if (scene_ == nullptr) return;
  scene_->ApplyLayout(ap);
  ApplySceneColors(ap.palette);
  // 极简模板拿高亮底色写选中文字；普通皮肤的这个颜色在场景底板上不保证看得清
  ap.palette.hl_bg = ap.palette.text;
  ap.shadow_mode = suzu::render::ShadowMode::kNone;
  ap.highlight_shadow = false;
}

void CandidateRenderer::ApplySceneColors(suzu::render::Palette& palette) const {
  if (SceneUsesOwnColors() && palette.pager) {
    // 场景没有单独的箭头颜色，用它的序号颜色；场景没指定序号颜色时仍用外观里的
    suzu::render::Palette arrows = palette;
    arrows.label = *palette.pager;
    scene_->ApplyTextColors(arrows);
    palette.pager = arrows.label;
  }
  scene_->ApplyTextColors(palette);
  if (SceneUsesOwnColors()) return;
  // 设置页里能改的几种以用户的为准；拼音行没有单独的设置，仍用场景的
  const suzu::render::Rgba scene_comment = palette.comment;
  const auto user = [](uint32_t hex) { return suzu::render::Rgba::FromHexRgba(hex); };
  palette.text = user(appearance_.text);
  palette.hl_fg = user(appearance_.highlight_text);
  palette.label = user(appearance_.label);
  palette.comment = user(appearance_.comment);
  const suzu::render::Rgba& c = palette.comment;
  if (c.r != scene_comment.r || c.g != scene_comment.g || c.b != scene_comment.b || c.a != scene_comment.a) {
    palette.marker = c;
  }
  if (appearance_.has_ai_badge_color) palette.badge = user(appearance_.ai_badge_color);
}

void CandidateRenderer::UpdateCanvas() {
  const AppearanceConfig& ap = appearance_;
  const float s = scale_;
  const float w = static_cast<float>(width_);
  const float h = static_cast<float>(height_);
  const skin::RectF panel{0, 0, w, h};
  skin::RectF canvas = panel;
  const bool scene = scene_ != nullptr;
  canvas_clipped_ = false;
  text_dirty_ = true;
  suzu::render::RectF solid{};
  sys_shadow_ = !scene && ap.shadow_mode == ShadowMode::kSystem
                    ? static_cast<int>(std::ceil(kShadowSize * s))
                    : 0;
  const float e = static_cast<float>(sys_shadow_);
  canvas = skin::Union(canvas, skin::RectF{-e, -e, w + e, h + e});
  if (scene) {
    // 投影和模型的外扩由场景按几何算出，不随动画变化
    suzu::render::SceneFrame& f = scene_canvas_->frame;
    const suzu::render::DisplayList& dl = ActiveList();
    if (suzu::render::BuildScene(dl, *scene_, s, 0.0, f, render::kPixels)) {
      canvas_clipped_ = f.clipped;
      suzu::render::MeasureClearance(dl, *scene_, s, scene_canvas_->motion, f);
      const float l = -static_cast<float>(f.origin_x + dl.panel_x);
      const float t = -static_cast<float>(f.origin_y + dl.panel_y);
      canvas = skin::Union(canvas, skin::RectF{l, t, l + f.scene.width, t + f.scene.height});
      solid = f.scene.pixel != nullptr ? f.scene.pixel->solid : f.solid;
      if (!solid.Empty()) {
        const float px = static_cast<float>(dl.panel_x), py = static_cast<float>(dl.panel_y);
        solid = {solid.left - px, solid.top - py, solid.right - px, solid.bottom - py};
      }
    }
  } else if (ap.shadow_mode == ShadowMode::kCustom && (ap.shadow.color & 0xFF) != 0) {
    canvas = skin::Union(canvas, skin::ShadowExtent(panel, ap.shadow.radius * s,
                                                    ap.shadow.spread * s,
                                                    ap.shadow.offset_x * s,
                                                    ap.shadow.offset_y * s));
  }
  if (ap.decorations_enabled && !toast_mode_) {
    if (skin_.HasFrame()) canvas = skin::Union(canvas, skin_.FrameCanvas(ap, w, h, s));
    skin::RectF widget{};
    if (has_rows_ && skin_.WidgetRect(ap, w, s, widget)) canvas = skin::Union(canvas, widget);
  }
  auto margin = [](float v) { return static_cast<int>(std::ceil(std::max(0.0f, v))); };
  suzu::render::CanvasMargins m{margin(-canvas.left), margin(-canvas.top), margin(canvas.right - w), margin(canvas.bottom - h)};
  // 共享画面放不下时裁掉外圈：光影缺一点，总比整个候选窗画不出来好
  canvas_clipped_ |= suzu::render::FitMargins(width_, height_, render::kPixels, m);
  margin_left_ = m.left;
  margin_top_ = m.top;
  margin_right_ = m.right;
  margin_bottom_ = m.bottom;
  reach_ = {};
  if (!solid.Empty()) {
    reach_ = {std::min(margin(-solid.left), m.left), std::min(margin(-solid.top), m.top),
              std::min(margin(solid.right - w), m.right), std::min(margin(solid.bottom - h), m.bottom)};
  }
}

void CandidateRenderer::SetPreviewTime(double seconds, bool restart) {
  preview_time_ = seconds;
  preview_restart_ = restart;
  if (restart && scene_canvas_ != nullptr) scene_canvas_ = std::make_unique<SceneCanvas>();
}

double CandidateRenderer::AnimationElapsed() const noexcept {
  if (preview_time_ >= 0.0) return preview_time_;
  if (reduced_motion_) return 0.0;
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - anim_epoch_).count();
}

void CandidateRenderer::UpdateAnimationTimer() {
  if (hwnd_ == nullptr) return;
  UINT ms = 0;
  const bool voice = toast_mode_ && toast_voice_;
  if (visible_ && (settling_ || voice || LiveBackdrop())) {
    // 会动的场景约 32 fps，换选时约 60 fps，隐藏即停。系统定时器按 15.6 ms 取整，取两格或一格；
    // 已在走就不重设：每帧画完再重新计时会多等一格，掉到 20 fps
    const UINT every = settling_ || voice ? 15 : 30;
    if (anim_ms_ == every) return;
    SetTimer(hwnd_, kAnimTimerId, every, nullptr);
    anim_timer_ = true;
    anim_ms_ = every;
    return;
  }
  anim_ms_ = 0;
  if (appearance_.decorations_enabled && visible_ && !reduced_motion_) {
    const bool widget = has_rows_ && !toast_mode_ && skin_.HasWidget();
    ms = skin_.NextFrameDelayMs(appearance_, widget, AnimationElapsed(), scale_);
  }
  if (ms == 0) {
    if (anim_timer_) KillTimer(hwnd_, kAnimTimerId);
    anim_timer_ = false;
    return;
  }
  // 连接线程等待下一条绘制请求时也分发动画消息。
  SetTimer(hwnd_, kAnimTimerId, ms, nullptr);
  anim_timer_ = true;
}

bool CandidateRenderer::HandleSkinMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                        LRESULT& result) {
  if (msg == kMsgSkinReady) {
    if (skin_.ApplyAsyncResults(appearance_)) {
      if (visible_ && width_ > 0 && height_ > 0) {
        UpdateCanvas();
        Render();
        UpdateAnimationTimer();
      }
    }
    result = 0;
    return true;
  }
  if (msg == WM_TIMER && wparam == kAnimTimerId) {
    if (visible_) {
      const double elapsed = AnimationElapsed();
      const bool live_backdrop = LiveBackdrop() || settling_ || (toast_mode_ && toast_voice_);
      const int cur_scroll =
          skin_.ScrollPixelOffset(appearance_, static_cast<float>(width_),
                                  static_cast<float>(height_), elapsed, scale_);
      const bool widget = has_rows_ && !toast_mode_ && skin_.HasWidget();
      const size_t cur_frame = widget ? skin_.WidgetFrameIndex(elapsed) : 0;
      // 滚动取整后像素位置没变且挂件帧号没变时跳过整窗重画（W4）；会动的场景每帧重绘
      if (live_backdrop || cur_scroll != last_scroll_px_ || cur_frame != last_widget_frame_) {
        Render();
      }
      UpdateAnimationTimer();
    } else {
      KillTimer(hwnd, kAnimTimerId);
      anim_timer_ = false;
      anim_ms_ = 0;
    }
    result = 0;
    return true;
  }
  (void)lparam;
  return false;
}

}  // namespace suzu::win::tip
