#include "candidate_skin.h"

#include <algorithm>
#include <cmath>
#include <new>

#include <suzu/win/skin/skin_codec.h>
#include <suzu/win/transport/pipe_endpoint.h>

namespace suzu::win::tip {

namespace {

constexpr size_t kMaxWidgetFrames = 240;
// 背景自动滚动的最大等待间隔（慢速滚动也保持定时器响应）
constexpr UINT kMaxScrollFrameMs = 100;
// 动图帧间隔太短时不追，至少隔这么久重画一次
constexpr UINT kMinFrameMs = 10;

// 按用途限制解码尺寸和像素预算（W2）：避免恶意或未缩放的外观包把宿主进程内存撑爆
constexpr ::suzu::win::skin::DecodeLimits kBgLimits{8192, 400, 8192ULL * 400};
constexpr ::suzu::win::skin::DecodeLimits kWidgetLimits{512, 512, 8'388'608};  // 帧数据合计约 32 MB
constexpr ::suzu::win::skin::DecodeLimits kFrameLimits{512, 512, 512ULL * 512};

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

CandidateSkin::CandidateSkin(std::shared_ptr<Cache> cache)
    : cache_(std::move(cache)), async_state_(std::make_shared<AsyncState>()) {}

CandidateSkin::~CandidateSkin() {
  StopAsync();
  ReleaseDeviceResources();
}

void CandidateSkin::StopAsync() noexcept {
  if (async_state_) {
    std::lock_guard<std::mutex> lock(async_state_->mu);
    async_state_->alive = false;
    async_state_->completed.clear();
  }
}

void CandidateSkin::CancelAsync() noexcept {
  StopAsync();
  // 旧状态已判死，在途批次结束时不再投递结果。换一份新状态，否则同一对象再次激活后
  // 每个解码批次一进线程就退出，槽位永远停在“解码中”，背景与挂件再也画不出来。
  try {
    async_state_ = std::make_shared<AsyncState>();
  } catch (...) {
    async_state_.reset();   // 分配失败：BeginSync 按无异步处理，不会卡住
  }
  DropAllPending();
}

// 撤掉一次没有结果的解码：保留已有图片，下次 BeginSync 会重新提交；递增 gen 让迟到的结果作废
void CandidateSkin::DropPending(Image& img) noexcept {
  if (!img.loading) return;
  img.loading = false;
  img.pending_path.clear();
  img.pending_mtime = FILETIME{};
  ++img.gen;
}

void CandidateSkin::DropAllPending() noexcept {
  DropPending(background_);
  DropPending(widget_);
  DropPending(frame_source_);
  for (Image& p : pieces_) DropPending(p);
}

void CandidateSkin::ClearScaledBg() noexcept {
  SafeRelease(bg_scaled_.bitmap);
  bg_scaled_.dst_w = 0;
  bg_scaled_.dst_h = 0;
  bg_scaled_.pbgra.clear();
}

void CandidateSkin::Reset(Image& img) noexcept {
  SafeRelease(img.bitmap);
  img.path.clear();
  img.mtime = FILETIME{};
  img.pending_path.clear();
  img.pending_mtime = FILETIME{};
  img.loading = false;
  ++img.gen;
  img.w = 0;
  img.h = 0;
  img.frames.clear();
  img.delays.clear();
  img.bitmap_frame = 0;
}

bool CandidateSkin::BeginSync(const AppearanceConfig& cfg, const std::wstring& user_dir,
                              HWND notify_hwnd, UINT notify_msg, bool synchronous) {
  if (!cfg.decorations_enabled || user_dir.empty()) {
    if (cache_) {
      std::lock_guard<std::mutex> lock(cache_->mu);
      cache_->entries = {};
    }
    const bool had = HasBackground() || HasWidget() || HasFrame();
    Reset(background_);
    ClearScaledBg();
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

  struct DecodeJob {
    SlotKind kind;
    int piece_index;
    uint64_t gen;
    std::wstring path;
    FILETIME mtime;
    std::shared_ptr<Entry> entry;
    size_t max_frames;
    ::suzu::win::skin::DecodeLimits limits;
  };
  std::vector<DecodeJob> jobs;
  bool changed = false;

  auto schedule = [&](Image& img, SlotKind kind, int piece_idx, const std::wstring& path,
                      size_t max_frames, const ::suzu::win::skin::DecodeLimits& limits) -> bool {
    const bool had = !img.frames.empty();
    const size_t index = static_cast<size_t>(kind) + piece_idx;
    auto forget = [&] {
      if (!cache_) return;
      std::lock_guard<std::mutex> lock(cache_->mu);
      cache_->entries[index].reset();
    };
    if (path.empty()) {
      forget();
      if (had || img.loading || !img.path.empty()) {
        Reset(img);
        if (kind == SlotKind::kBackground) ClearScaledBg();
        return had;
      }
      return false;
    }
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) {
      forget();
      if (had || img.loading || !img.path.empty()) {
        Reset(img);
        if (kind == SlotKind::kBackground) ClearScaledBg();
        return had;
      }
      return false;
    }
    if (img.path == path && CompareFileTime(&img.mtime, &attr.ftLastWriteTime) == 0) {
      return false;   // 同一张图（解码失败的也不反复重试）
    }
    if (img.loading && img.pending_path == path &&
        CompareFileTime(&img.pending_mtime, &attr.ftLastWriteTime) == 0) {
      return false;   // 已在后台解码中
    }
    // 先清掉旧图（解码完成前按无装饰画），递增 gen 使在途旧结果作废
    Reset(img);
    if (kind == SlotKind::kBackground) ClearScaledBg();
    std::shared_ptr<Entry> entry;
    if (cache_) {
      std::lock_guard<std::mutex> lock(cache_->mu);
      auto& current = cache_->entries[index];
      if (!current || current->path != path ||
          CompareFileTime(&current->mtime, &attr.ftLastWriteTime) != 0) {
        // 旧任务持有旧 Entry，晚到也不能覆盖新文件。
        current = std::make_shared<Entry>();
        current->path = path;
        current->mtime = attr.ftLastWriteTime;
      }
      entry = current;
    }
    if (entry && entry->ready.load(std::memory_order_acquire)) {
      const auto& result = entry->result;
      img.path = path;
      img.mtime = attr.ftLastWriteTime;
      img.w = result.w;
      img.h = result.h;
      img.frames = result.frames;
      img.delays = result.delays;
      return true;
    }
    img.pending_path = path;
    img.pending_mtime = attr.ftLastWriteTime;
    img.loading = true;
    jobs.push_back(DecodeJob{kind, piece_idx, img.gen, path, attr.ftLastWriteTime, entry, max_frames, limits});
    return had;
  };

  changed = schedule(background_, SlotKind::kBackground, 0, path_for(cfg.background_image), 1,
                     kBgLimits) ||
            changed;
  changed = schedule(widget_, SlotKind::kWidget, 0, path_for(cfg.widget_image), kMaxWidgetFrames,
                     kWidgetLimits) ||
            changed;
  if (cfg.frame_pieces_mode) {
    if (sliced_ || frame_source_.loading || !frame_source_.path.empty()) {
      Reset(frame_source_);
      for (Image& p : pieces_) Reset(p);
      sliced_ = false;
      slice_ = {-1, -1, -1, -1};
      changed = true;
    }
    for (int i = 0; i < kFramePieceCount; ++i) {
      changed = schedule(pieces_[i], SlotKind::kPiece, i, path_for(cfg.frame_pieces[i]), 1,
                         kFrameLimits) ||
                changed;
    }
  } else {
    const bool src_cleared = schedule(frame_source_, SlotKind::kFrameSource, 0,
                                      path_for(cfg.frame_image), 1, kFrameLimits);
    const std::array<int, 4> slice{cfg.frame_slice_top, cfg.frame_slice_right,
                                   cfg.frame_slice_bottom, cfg.frame_slice_left};
    if (src_cleared || !sliced_ || slice != slice_) {
      slice_ = slice;
      SliceFrame(cfg);
      sliced_ = true;
      changed = true;
    }
  }

  if (!jobs.empty() && synchronous) {
    // 同步解码路径：供设置页实时预览首帧即出皮肤图，不依赖异步窗口消息
    auto decode_one = [](const DecodeJob& job) -> CompletedSlot {
      std::unique_lock<std::mutex> decode;
      if (job.entry) {
        decode = std::unique_lock<std::mutex>(job.entry->decode);
        if (job.entry->ready.load(std::memory_order_acquire)) {
          CompletedSlot hit = job.entry->result;
          hit.gen = job.gen;
          return hit;
        }
      }
      CompletedSlot out;
      out.kind = job.kind;
      out.piece_index = job.piece_index;
      out.gen = job.gen;
      out.path = job.path;
      out.mtime = job.mtime;
      try {
        ::suzu::win::skin::Animation anim;
        if (::suzu::win::skin::DecodeFile(job.path, anim, job.max_frames, job.limits) &&
            anim.width > 0 && anim.height > 0) {
          const size_t bytes = static_cast<size_t>(anim.width) * anim.height * 4;
          for (size_t i = 0; i < anim.frames.size(); ++i) {
            std::vector<uint8_t>& buf = anim.frames[i];
            if (buf.size() < bytes) break;
            for (size_t p = 0; p < bytes; p += 4) {
              const uint8_t r = buf[p];
              const uint8_t g = buf[p + 1];
              const uint8_t bl = buf[p + 2];
              const uint8_t a = buf[p + 3];
              buf[p] = Premul(bl, a);
              buf[p + 1] = Premul(g, a);
              buf[p + 2] = Premul(r, a);
              buf[p + 3] = a;
            }
            out.frames.push_back(std::make_shared<const std::vector<uint8_t>>(std::move(buf)));
            out.delays.push_back(i < anim.delays.size() ? anim.delays[i] : 0.1);
          }
          if (!out.frames.empty()) {
            out.w = anim.width;
            out.h = anim.height;
          }
        }
      } catch (...) {
        out.frames.clear();
        out.delays.clear();
        out.w = 0;
        out.h = 0;
      }
      if (job.entry && !out.frames.empty()) {
        job.entry->result = out;
        job.entry->ready.store(true, std::memory_order_release);
      }
      return out;
    };
    if (async_state_) {
      std::vector<CompletedSlot> results;
      results.reserve(jobs.size());
      for (const DecodeJob& job : jobs) results.push_back(decode_one(job));
      {
        std::lock_guard<std::mutex> lock(async_state_->mu);
        for (auto& r : results) async_state_->completed.push_back(std::move(r));
      }
      changed = ApplyAsyncResults(cfg) || changed;
    } else {
      DropAllPending();
    }
    return changed;
  }

  if (!jobs.empty() && (notify_hwnd || cache_) && async_state_) {
    struct AsyncBatch {
      std::shared_ptr<AsyncState> state;
      HWND hwnd;
      UINT msg;
      std::vector<DecodeJob> jobs;
    };
    auto* batch = new (std::nothrow) AsyncBatch{async_state_, notify_hwnd, notify_msg, std::move(jobs)};
    if (batch != nullptr) {
      const BOOL ok = TrySubmitThreadpoolCallback(
          [](PTP_CALLBACK_INSTANCE, PVOID ctx) {
            std::unique_ptr<AsyncBatch> b(static_cast<AsyncBatch*>(ctx));
            std::vector<CompletedSlot> results;
            results.reserve(b->jobs.size());
            for (const DecodeJob& job : b->jobs) {
              // 仅后台解码任务可等待同一文件；绘制线程只检查 ready。
              std::unique_lock<std::mutex> decode;
              if (job.entry) {
                decode = std::unique_lock<std::mutex>(job.entry->decode);
                if (job.entry->ready.load(std::memory_order_acquire)) {
                  results.push_back(job.entry->result);
                  results.back().gen = job.gen;
                  continue;
                }
              } else {
                std::lock_guard<std::mutex> lock(b->state->mu);
                if (!b->state->alive) return;
              }
              CompletedSlot out;
              out.kind = job.kind;
              out.piece_index = job.piece_index;
              out.gen = job.gen;
              out.path = job.path;
              out.mtime = job.mtime;
              try {
                ::suzu::win::skin::Animation anim;
                if (::suzu::win::skin::DecodeFile(job.path, anim, job.max_frames, job.limits) &&
                    anim.width > 0 && anim.height > 0) {
                  const size_t bytes = static_cast<size_t>(anim.width) * anim.height * 4;
                  for (size_t i = 0; i < anim.frames.size(); ++i) {
                    std::vector<uint8_t>& buf = anim.frames[i];
                    if (buf.size() < bytes) break;
                    // 原地 RGBA 直通透明度 → D2D 要的 BGRA 预乘，不再分配第二份副本（W2）
                    for (size_t p = 0; p < bytes; p += 4) {
                      const uint8_t r = buf[p];
                      const uint8_t g = buf[p + 1];
                      const uint8_t bl = buf[p + 2];
                      const uint8_t a = buf[p + 3];
                      buf[p] = Premul(bl, a);
                      buf[p + 1] = Premul(g, a);
                      buf[p + 2] = Premul(r, a);
                      buf[p + 3] = a;
                    }
                    out.frames.push_back(std::make_shared<const std::vector<uint8_t>>(std::move(buf)));
                    out.delays.push_back(i < anim.delays.size() ? anim.delays[i] : 0.1);
                  }
                  if (!out.frames.empty()) {
                    out.w = anim.width;
                    out.h = anim.height;
                  }
                }
              } catch (...) {
                // bad_alloc 或其他异常：按无装饰处理，不让宿主进程崩溃
                out.frames.clear();
                out.delays.clear();
                out.w = 0;
                out.h = 0;
              }
              if (job.entry && !out.frames.empty()) {
                job.entry->result = out;
                job.entry->ready.store(true, std::memory_order_release);
              }
              results.push_back(std::move(out));
            }
            std::lock_guard<std::mutex> lock(b->state->mu);
            if (b->hwnd && b->state->alive) {
              for (auto& r : results) b->state->completed.push_back(std::move(r));
              PostMessageW(b->hwnd, b->msg, 0, 0);
            }
          },
          batch, nullptr);
      if (!ok) {
        delete batch;
        DropAllPending();   // 提交线程池失败：撤掉解码中标记，下次检查时重试
      }
    } else {
      DropAllPending();
    }
  } else if (!jobs.empty()) {
    // 没有可投递的窗口或异步状态：撤掉解码中标记，否则后续 BeginSync 会一直误判为“解码中”
    DropAllPending();
  }
  return changed;
}

bool CandidateSkin::ApplyAsyncResults(const AppearanceConfig& cfg) {
  if (!async_state_) return false;
  std::vector<CompletedSlot> batch;
  {
    std::lock_guard<std::mutex> lock(async_state_->mu);
    batch.swap(async_state_->completed);
  }
  if (batch.empty()) return false;

  bool changed = false;
  bool frame_source_updated = false;
  auto apply = [&](Image& img, CompletedSlot& slot, bool is_bg) {
    if (slot.gen != img.gen) return;
    SafeRelease(img.bitmap);
    img.path = std::move(slot.path);
    img.mtime = slot.mtime;
    img.pending_path.clear();
    img.pending_mtime = FILETIME{};
    img.loading = false;
    img.w = slot.w;
    img.h = slot.h;
    img.frames = std::move(slot.frames);
    img.delays = std::move(slot.delays);
    img.bitmap_frame = 0;
    if (is_bg) ClearScaledBg();
    if (!img.frames.empty()) changed = true;
  };

  for (CompletedSlot& slot : batch) {
    switch (slot.kind) {
      case SlotKind::kBackground:
        apply(background_, slot, true);
        break;
      case SlotKind::kWidget:
        apply(widget_, slot, false);
        break;
      case SlotKind::kFrameSource: {
        const bool match = slot.gen == frame_source_.gen;
        apply(frame_source_, slot, false);
        if (match && !cfg.frame_pieces_mode) frame_source_updated = true;
        break;
      }
      case SlotKind::kPiece:
        if (slot.piece_index >= 0 && slot.piece_index < kFramePieceCount) {
          apply(pieces_[slot.piece_index], slot, false);
        }
        break;
    }
  }

  if (frame_source_updated) {
    slice_ = {cfg.frame_slice_top, cfg.frame_slice_right, cfg.frame_slice_bottom,
              cfg.frame_slice_left};
    SliceFrame(cfg);
    sliced_ = true;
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
  const std::vector<uint8_t>& src = *frame_source_.frames[0];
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
    piece.frames.push_back(std::make_shared<const std::vector<uint8_t>>(std::move(dst)));
    piece.delays.push_back(0.1);
  }
}

void CandidateSkin::ReleaseDeviceResources() noexcept {
  SafeRelease(background_.bitmap);
  SafeRelease(bg_scaled_.bitmap);
  SafeRelease(widget_.bitmap);
  SafeRelease(widget_scaled_.bitmap);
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
  const std::vector<uint8_t>& data = *img.frames[frame];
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

ID2D1Bitmap* CandidateSkin::ScaledBackgroundBitmap(ID2D1RenderTarget* rt, int dst_w, int dst_h) {
  EnsureOwner(rt);
  if (background_.frames.empty() || dst_w <= 0 || dst_h <= 0) return nullptr;
  // 非像素画且尺寸与原图不同时，用 WIC HighQualityCubic 预缩并缓存，避免 D2D 双线性发糊
  if (background_.w == dst_w && background_.h == dst_h) return nullptr;
  if (bg_scaled_.dst_w != dst_w || bg_scaled_.dst_h != dst_h || bg_scaled_.pbgra.empty()) {
    SafeRelease(bg_scaled_.bitmap);
    bg_scaled_.dst_w = 0;
    bg_scaled_.dst_h = 0;
    if (!::suzu::win::skin::ResizePbgra(background_.frames[0]->data(), background_.w, background_.h,
                                        dst_w, dst_h, bg_scaled_.pbgra)) {
      return nullptr;
    }
    bg_scaled_.dst_w = dst_w;
    bg_scaled_.dst_h = dst_h;
  }
  if (bg_scaled_.bitmap == nullptr) {
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(dst_w), static_cast<UINT32>(dst_h)),
                                bg_scaled_.pbgra.data(), static_cast<UINT32>(dst_w) * 4, &props,
                                &bg_scaled_.bitmap))) {
      bg_scaled_.bitmap = nullptr;
      return nullptr;
    }
  }
  return bg_scaled_.bitmap;
}

ID2D1Bitmap* CandidateSkin::ScaledWidgetBitmap(ID2D1RenderTarget* rt, size_t frame, int dst_w,
                                               int dst_h) {
  EnsureOwner(rt);
  if (frame >= widget_.frames.size() || dst_w <= 0 || dst_h <= 0) return nullptr;
  // 非像素画且尺寸与原图不同时，用 WIC HighQualityCubic 预缩并缓存，避免 D2D 双线性发糊与锯齿
  if (widget_.w == dst_w && widget_.h == dst_h) return nullptr;
  ScaledWidgetCache& c = widget_scaled_;
  if (c.gen != widget_.gen || c.dst_w != dst_w || c.dst_h != dst_h ||
      c.frames.size() != widget_.frames.size()) {
    SafeRelease(c.bitmap);
    c.gen = widget_.gen;
    c.dst_w = dst_w;
    c.dst_h = dst_h;
    c.frames.assign(widget_.frames.size(), {});
    c.bitmap_frame = 0;
  }
  std::vector<uint8_t>& px = c.frames[frame];
  if (px.empty() && !::suzu::win::skin::ResizePbgra(widget_.frames[frame]->data(), widget_.w,
                                                    widget_.h, dst_w, dst_h, px)) {
    return nullptr;
  }
  const UINT32 pitch = static_cast<UINT32>(dst_w) * 4;
  if (c.bitmap == nullptr) {
    const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(rt->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(dst_w), static_cast<UINT32>(dst_h)),
                                px.data(), pitch, &props, &c.bitmap))) {
      c.bitmap = nullptr;
      return nullptr;
    }
    c.bitmap_frame = frame;
  } else if (c.bitmap_frame != frame) {
    if (FAILED(c.bitmap->CopyFromMemory(nullptr, px.data(), pitch))) return nullptr;
    c.bitmap_frame = frame;
  }
  return c.bitmap;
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
      ID2D1Bitmap* draw_bmp = bmp;
      if (!cfg.background_pixelated) {
        const int dw = static_cast<int>(std::lround(dst.right - dst.left));
        const int dh = static_cast<int>(std::lround(dst.bottom - dst.top));
        if (ID2D1Bitmap* scaled = ScaledBackgroundBitmap(rt, dw, dh)) draw_bmp = scaled;
      }
      rt->DrawBitmap(draw_bmp, &dst, 1.0f, mode, nullptr);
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
      ID2D1Bitmap* draw_bmp = bmp;
      if (!cfg.background_pixelated) {
        const int dw = static_cast<int>(std::lround(st.tile_w));
        const int dh = static_cast<int>(std::lround(st.tile_h));
        if (ID2D1Bitmap* scaled = ScaledBackgroundBitmap(rt, dw, dh)) draw_bmp = scaled;
      }
      float shift = scroll ? skin::ScrollOffset(elapsed_s, cfg.background_scroll_speed * scale,
                                                st.tile_w)
                           : 0.0f;
      if (cfg.background_pixelated) shift = std::round(shift);
      for (int i = 0; i < st.count; ++i) {
        const float x0 = st.first_x - shift + st.tile_w * static_cast<float>(i);
        const D2D1_RECT_F dst = Snap(x0, st.y, x0 + st.tile_w, st.y + st.tile_h);
        rt->DrawBitmap(draw_bmp, &dst, 1.0f, mode, nullptr);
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
  const int dw = static_cast<int>(std::lround(rect.right - rect.left));
  const int dh = static_cast<int>(std::lround(rect.bottom - rect.top));
  if (dw <= 0 || dh <= 0) return;
  ID2D1Bitmap* scaled_bmp = nullptr;
  if (!cfg.widget_pixelated) {
    scaled_bmp = ScaledWidgetBitmap(rt, frame, dw, dh);
  }
  ID2D1Bitmap* bmp = scaled_bmp != nullptr ? scaled_bmp : BitmapFor(rt, widget_, frame);
  if (bmp == nullptr) return;
  // 严格对齐整数物理像素，避免已高质量预缩的挂件再被 D2D 浮点坐标二次双线性糊掉
  const float x0 = std::round(rect.left);
  const float y0 = std::round(rect.top);
  const D2D1_RECT_F dst =
      D2D1::RectF(x0, y0, x0 + static_cast<float>(dw), y0 + static_cast<float>(dh));
  const D2D1_BITMAP_INTERPOLATION_MODE mode =
      (scaled_bmp != nullptr || cfg.widget_pixelated || (widget_.w == dw && widget_.h == dh))
          ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
          : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
  if (cfg.widget_flipped) {
    D2D1_MATRIX_3X2_F prev;
    rt->GetTransform(&prev);
    const float cx = x0 + static_cast<float>(dw) * 0.5f;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(-1.0f, 1.0f, D2D1::Point2F(cx, 0.0f)) * prev);
    rt->DrawBitmap(bmp, &dst, 1.0f, mode, nullptr);
    rt->SetTransform(prev);
    return;
  }
  rt->DrawBitmap(bmp, &dst, 1.0f, mode, nullptr);
}

void CandidateSkin::DrawShadow(ID2D1RenderTarget* rt, int slot, const skin::RectF& shape,
                               const suzu::render::Corners& corners, float sigma, uint32_t color, float dx, float dy) {
  if (slot < 0 || slot >= static_cast<int>(shadows_.size()) || (color & 0xFF) == 0) return;
  const int sw = static_cast<int>(std::lround(shape.Width()));
  const int sh = static_cast<int>(std::lround(shape.Height()));
  if (sw <= 0 || sh <= 0) return;
  EnsureOwner(rt);
  ShadowCache& c = shadows_[slot];
  const std::array<int, 3> radii = skin::BoxBlurRadii(sigma);
  const int pad = radii[0] + radii[1] + radii[2] + 1;
  suzu::render::Corners rc = corners;
  for (float& c : rc) c = std::clamp(c, 0.0f, std::min(sw, sh) * 0.5f);
  const float most = suzu::render::Largest(rc);
  // 蒙版只生成够用的大小，宽高变了（每次按键都可能变）多半不用重算
  const int mw = skin::ShadowMaskSpan(sw, most, pad);
  const int mh = skin::ShadowMaskSpan(sh, most, pad);
  if (c.shape_w != mw || c.shape_h != mh || c.corners != rc || c.sigma != sigma ||
      c.color != color) {
    SafeRelease(c.bitmap);
    int mask_pad = 0;
    const std::vector<uint8_t> mask = skin::BlurredRoundedRectMask(mw, mh, rc, sigma, mask_pad);
    c.shape_w = mw;
    c.shape_h = mh;
    c.corners = rc;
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

UINT CandidateSkin::NextFrameDelayMs(const AppearanceConfig& cfg, bool widget_shown,
                                     double elapsed_s, float scale) const {
  UINT ms = 0;
  if (BackgroundScrolls(cfg)) {
    const double speed_px = static_cast<double>(cfg.background_scroll_speed) * scale;
    const UINT step_ms = speed_px > 0.0
                             ? std::clamp<UINT>(static_cast<UINT>(std::floor(1000.0 / speed_px)),
                                                kMinFrameMs, kMaxScrollFrameMs)
                             : kMaxScrollFrameMs;
    ms = step_ms;
  }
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

int CandidateSkin::ScrollPixelOffset(const AppearanceConfig& cfg, float box_w, float box_h,
                                     double elapsed_s, float scale) const {
  if (!BackgroundScrolls(cfg)) return -1;
  skin::Strip st;
  if (!skin::BackgroundStrip(box_w, box_h, static_cast<float>(background_.w),
                             static_cast<float>(background_.h), cfg.background_pixelated,
                             cfg.background_align, cfg.background_repeat, true, st)) {
    return -1;
  }
  const float shift = skin::ScrollOffset(elapsed_s, cfg.background_scroll_speed * scale, st.tile_w);
  return static_cast<int>(std::lround(shift));
}

size_t CandidateSkin::WidgetFrameIndex(double elapsed_s) const {
  if (widget_.frames.size() <= 1) return 0;
  double next = 0;
  return skin::AnimationFrameAt(widget_.delays, elapsed_s, next);
}

namespace {

// 四个角各有横、竖两个半径的圆角矩形，角的顺序为左上、右上、右下、左下
void AddRoundedFigure(ID2D1GeometrySink* sink, const D2D1_RECT_F& rc, const D2D1_SIZE_F (&c)[4]) {
  const auto arc = [sink](float x, float y, const D2D1_SIZE_F& size) {
    sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(x, y), size, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                  D2D1_ARC_SIZE_SMALL));
  };
  sink->BeginFigure(D2D1::Point2F(rc.left + c[0].width, rc.top), D2D1_FIGURE_BEGIN_FILLED);
  sink->AddLine(D2D1::Point2F(rc.right - c[1].width, rc.top));
  arc(rc.right, rc.top + c[1].height, c[1]);
  sink->AddLine(D2D1::Point2F(rc.right, rc.bottom - c[2].height));
  arc(rc.right - c[2].width, rc.bottom, c[2]);
  sink->AddLine(D2D1::Point2F(rc.left + c[3].width, rc.bottom));
  arc(rc.left, rc.bottom - c[3].height, c[3]);
  sink->AddLine(D2D1::Point2F(rc.left, rc.top + c[0].height));
  arc(rc.left + c[0].width, rc.top, c[0]);
  sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

D2D1_SIZE_F Round(float r) { return D2D1::SizeF(r, r); }

// 四角相同时是普通的圆角矩形，画出来与以前一样
ID2D1Geometry* BoxGeometry(ID2D1Factory* factory, const D2D1_RECT_F& rc, const suzu::render::Corners& corners) {
  if (!suzu::render::Uneven(corners)) {
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, corners[0], corners[0]);
    ID2D1RoundedRectangleGeometry* even = nullptr;
    return SUCCEEDED(factory->CreateRoundedRectangleGeometry(&rr, &even)) ? even : nullptr;
  }
  ID2D1PathGeometry* path = nullptr;
  ID2D1GeometrySink* sink = nullptr;
  bool ok = SUCCEEDED(factory->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink));
  if (ok) {
    AddRoundedFigure(sink, rc, {Round(corners[0]), Round(corners[1]), Round(corners[2]), Round(corners[3])});
    ok = SUCCEEDED(sink->Close());
  }
  SafeRelease(sink);
  if (!ok) SafeRelease(path);
  return path;
}

}  // namespace

FillImage LoadFillImage(const std::wstring& path) {
  FillImage out;
  ::suzu::win::skin::Animation anim;
  if (!::suzu::win::skin::DecodeFile(path, anim, 1, kFrameLimits) || anim.width <= 0 || anim.height <= 0 || anim.frames.empty() ||
      anim.frames[0].size() < static_cast<size_t>(anim.width) * anim.height * 4) return out;
  out.width = anim.width, out.height = anim.height;
  out.pixels = std::move(anim.frames[0]);
  for (size_t p = 0; p + 3 < out.pixels.size(); p += 4) {
    const uint8_t r = out.pixels[p], g = out.pixels[p + 1], b = out.pixels[p + 2], a = out.pixels[p + 3];
    out.pixels[p] = Premul(b, a), out.pixels[p + 1] = Premul(g, a), out.pixels[p + 2] = Premul(r, a);
  }
  return out;
}

void FillBox(ID2D1Factory* factory, ID2D1RenderTarget* rt, const D2D1_RECT_F& rc, const suzu::render::Corners& corners, ID2D1Brush* brush) {
  if (!suzu::render::Uneven(corners)) {
    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, corners[0], corners[0]), brush);
  } else if (ID2D1Geometry* box = BoxGeometry(factory, rc, corners)) {
    rt->FillGeometry(box, brush);
    box->Release();
  }
}

void StrokeBox(ID2D1Factory* factory, ID2D1RenderTarget* rt, const D2D1_RECT_F& rc, const suzu::render::Corners& corners, float inset,
               ID2D1Brush* brush, float width) {
  const D2D1_RECT_F in = D2D1::RectF(rc.left + inset, rc.top + inset, rc.right - inset, rc.bottom - inset);
  suzu::render::Corners c = corners;
  for (float& r : c) r = std::max(0.0f, r - inset);
  if (!suzu::render::Uneven(c)) {
    rt->DrawRoundedRectangle(D2D1::RoundedRect(in, c[0], c[0]), brush, width);
  } else if (ID2D1Geometry* box = BoxGeometry(factory, in, c)) {
    rt->DrawGeometry(box, brush, width);
    box->Release();
  }
}

void DrawPanelBorder(ID2D1Factory* factory, ID2D1RenderTarget* rt, ID2D1Brush* brush,
                     const AppearanceConfig& cfg, float w, float h, const suzu::render::Corners& corners, float scale) {
  float t = 0, r = 0, b = 0, l = 0;
  cfg.BorderInsets(t, r, b, l);
  t *= scale;
  r *= scale;
  b *= scale;
  l *= scale;
  const float widest = std::max(std::max(t, r), std::max(b, l));
  if (factory == nullptr || !(widest > 0) || w <= 0 || h <= 0) return;
  suzu::render::Corners outer = corners;
  for (float& c : outer) c = std::clamp(c, 0.0f, std::min(w, h) * 0.5f);
  const float iw = w - l - r;
  const float ih = h - t - b;

  // 内侧每个角按相邻两条边各自的粗细收窄。两边都是 0 时与外框重合，不画出东西；
  // 四边一样粗时就是普通的圆角描边
  const auto corner = [&outer](size_t i, float side_x, float side_y) {
    const D2D1_SIZE_F c = D2D1::SizeF(outer[i] - side_x, outer[i] - side_y);
    return c.width > 0 && c.height > 0 ? c : D2D1::SizeF(0, 0);
  };
  D2D1_SIZE_F inner[4] = {corner(0, l, t), corner(1, r, t), corner(2, r, b), corner(3, l, b)};
  const auto fit = [](float room, float used) { return used > room ? room / used : 1.0f; };
  const float shrink = std::min(std::min(fit(iw, inner[0].width + inner[1].width),
                                         fit(iw, inner[3].width + inner[2].width)),
                                std::min(fit(ih, inner[0].height + inner[3].height),
                                         fit(ih, inner[1].height + inner[2].height)));

  ID2D1PathGeometry* path = nullptr;
  ID2D1GeometrySink* sink = nullptr;
  if (SUCCEEDED(factory->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
    sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
    AddRoundedFigure(sink, D2D1::RectF(0, 0, w, h), {Round(outer[0]), Round(outer[1]), Round(outer[2]), Round(outer[3])});
    if (iw > 0 && ih > 0) {
      for (D2D1_SIZE_F& c : inner) c = D2D1::SizeF(c.width * shrink, c.height * shrink);
      AddRoundedFigure(sink, D2D1::RectF(l, t, w - r, h - b), inner);
    }
    if (SUCCEEDED(sink->Close())) rt->FillGeometry(path, brush, nullptr);
  }
  SafeRelease(sink);
  SafeRelease(path);
}

void FillSegmentedStroke(ID2D1Factory* factory, ID2D1RenderTarget* rt, ID2D1Brush* brush,
                         suzu::render::SegmentedStroke stroke, const D2D1_RECT_F& rc,
                         const suzu::render::Corners& corners, float scale) {
  for (float& w : stroke.sides) w *= scale;
  for (float& w : stroke.corners) w *= scale;
  const auto loops = suzu::render::BuildSegmentedStroke(
      suzu::render::RectF{rc.left, rc.top, rc.right, rc.bottom}, corners, false, stroke);
  if (factory == nullptr || loops.empty()) return;
  ID2D1PathGeometry* path = nullptr;
  ID2D1GeometrySink* sink = nullptr;
  if (SUCCEEDED(factory->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    for (const auto& loop : loops) {
      sink->BeginFigure(D2D1::Point2F(loop[0].x, loop[0].y), D2D1_FIGURE_BEGIN_FILLED);
      for (size_t i = 1; i < loop.size(); ++i) sink->AddLine(D2D1::Point2F(loop[i].x, loop[i].y));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    }
    if (SUCCEEDED(sink->Close())) rt->FillGeometry(path, brush, nullptr);
  }
  SafeRelease(sink);
  SafeRelease(path);
}

PanelClip::PanelClip(ID2D1Factory* factory, ID2D1RenderTarget* rt, float w, float h,
                     const suzu::render::Corners& corners)
    : rt_(rt) {
  if (factory == nullptr || rt == nullptr) return;
  geometry_ = BoxGeometry(factory, D2D1::RectF(0, 0, w, h), corners);
  if (geometry_ == nullptr) return;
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
