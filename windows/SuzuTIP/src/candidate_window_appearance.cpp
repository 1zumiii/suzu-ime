#include "candidate_window.h"

// 候选窗的外观读取、窗口范围（阴影、装饰、挂件）和装饰动画。绘制见 candidate_window.cpp。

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

// 用户目录（外观文件和 skins\ 所在的目录）
std::wstring GetUserDir() {
  wchar_t buf[MAX_PATH * 4]{};
  const DWORD n = GetEnvironmentVariableW(
      L"LOCALAPPDATA", buf, static_cast<DWORD>(std::size(buf)));
  if (n == 0 || n >= std::size(buf)) {
    return {};
  }
  return std::wstring(buf, n) + L"\\Suzu\\rime";
}

std::wstring GetAppearanceFilePath() {
  const std::wstring dir = GetUserDir();
  return dir.empty() ? dir : dir + L"\\suzu_appearance.json";
}

// 面板四周的阴影宽度（96 DPI 像素）。窗口比面板大这么一圈，阴影画在这一圈里。
constexpr float kShadowSize = 8.0f;

}  // namespace

void CandidateWindow::ReloadAppearanceIfNeeded() {
  const ULONGLONG now = GetTickCount64();
  // 文件不存在时（新装默认如此）也按间隔节流，不再每个键都查一次磁盘。
  if (last_appearance_check_ms_ != 0 &&
      now - last_appearance_check_ms_ < kAppearanceCheckIntervalMs) {
    return;
  }
  last_appearance_check_ms_ = now;

  const std::wstring path = GetAppearanceFilePath();
  if (path.empty()) return;

  WIN32_FILE_ATTRIBUTE_DATA attr{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) {
    return;
  }
  if (appearance_loaded_ &&
      CompareFileTime(&attr.ftLastWriteTime, &appearance_mtime_) == 0) {
    // 设置程序可能用同一个文件名覆盖了图片，隔一会儿查一次修改时间
    if (now - last_skin_check_ms_ >= kSkinCheckIntervalMs) {
      last_skin_check_ms_ = now;
      if (skin_.Sync(appearance_, GetUserDir())) anim_epoch_ms_ = now;
    }
    return;
  }
  if (attr.nFileSizeHigh != 0 || attr.nFileSizeLow == 0 ||
      attr.nFileSizeLow > kMaxAppearanceBytes) {
    return;
  }

  HANDLE f = CreateFileW(path.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) {
    return;
  }
  std::string json(attr.nFileSizeLow, '\0');
  DWORD total = 0;
  while (total < attr.nFileSizeLow) {
    DWORD got = 0;
    if (!ReadFile(f, &json[total], attr.nFileSizeLow - total, &got, nullptr) || got == 0) {
      break;
    }
    total += got;
  }
  CloseHandle(f);
  json.resize(total);

  // 读到写了一半的文件时解析失败，保留原来的外观，下次再读
  AppearanceConfig cfg{};
  if (!ParseAppearanceJson(json, cfg)) {
    return;
  }
  appearance_ = cfg;
  appearance_mtime_ = attr.ftLastWriteTime;
  appearance_loaded_ = true;
  last_skin_check_ms_ = now;
  if (skin_.Sync(appearance_, GetUserDir())) anim_epoch_ms_ = now;
}

void CandidateWindow::UpdateCanvas() {
  const AppearanceConfig& ap = appearance_;
  const float s = scale_;
  const float w = static_cast<float>(width_);
  const float h = static_cast<float>(height_);
  const skin::RectF panel{0, 0, w, h};
  skin::RectF canvas = panel;
  sys_shadow_ = ap.shadow_mode == ShadowMode::kSystem
                    ? static_cast<int>(std::ceil(kShadowSize * s))
                    : 0;
  const float e = static_cast<float>(sys_shadow_);
  canvas = skin::Union(canvas, skin::RectF{-e, -e, w + e, h + e});
  if (ap.shadow_mode == ShadowMode::kCustom && (ap.shadow.color & 0xFF) != 0) {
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
  margin_left_ = static_cast<int>(std::ceil(std::max(0.0f, -canvas.left)));
  margin_top_ = static_cast<int>(std::ceil(std::max(0.0f, -canvas.top)));
  margin_right_ = static_cast<int>(std::ceil(std::max(0.0f, canvas.right - w)));
  margin_bottom_ = static_cast<int>(std::ceil(std::max(0.0f, canvas.bottom - h)));
}

double CandidateWindow::AnimationElapsed() const noexcept {
  return static_cast<double>(GetTickCount64() - anim_epoch_ms_) / 1000.0;
}

void CandidateWindow::UpdateAnimationTimer() {
  if (hwnd_ == nullptr) return;
  UINT ms = 0;
  if (appearance_.decorations_enabled && IsWindowVisible(hwnd_) != FALSE) {
    const bool widget = has_rows_ && !toast_mode_ && skin_.HasWidget();
    ms = skin_.NextFrameDelayMs(skin_.BackgroundScrolls(appearance_), widget,
                                AnimationElapsed());
  }
  if (ms == 0) {
    if (anim_timer_) KillTimer(hwnd_, kAnimTimerId);
    anim_timer_ = false;
    return;
  }
  // 定时器消息优先级最低，只在没有按键等消息时才来，不会挡住按键处理
  SetTimer(hwnd_, kAnimTimerId, ms, nullptr);
  anim_timer_ = true;
}

bool CandidateWindow::HandleSkinMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                        LRESULT& result) {
  if (msg == WM_TIMER && wparam == kAnimTimerId) {
    if (IsWindowVisible(hwnd) != FALSE) {
      Render();
      UpdateAnimationTimer();
    } else {
      KillTimer(hwnd, kAnimTimerId);
      anim_timer_ = false;
    }
    result = 0;
    return true;
  }
  if (msg == WM_NCHITTEST) {
    // 面板以外（阴影、装饰、挂件）点击穿透到下面的窗口
    RECT wr{};
    GetWindowRect(hwnd, &wr);
    const LONG px = static_cast<short>(LOWORD(lparam));
    const LONG py = static_cast<short>(HIWORD(lparam));
    const LONG left = wr.left + margin_left_;
    const LONG top = wr.top + margin_top_;
    if (px < left || py < top || px >= left + width_ || py >= top + height_) {
      result = HTTRANSPARENT;
      return true;
    }
  }
  return false;
}

}  // namespace suzu::win::tip
