// 候选框图片的导入、重新处理、切线识别和删除（方寸绘境的背景、挂件、边框）。
// 流程照 Mac 的 SkinStore.swift / SkinImport.swift：解码后交给核心 suzu_skin_process，结果存 PNG 或 APNG。
#include "skin_store.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <utility>
#include <vector>

#include <suzu/win/skin/skin_codec.h>

#include "util/json_lite.h"

namespace suzu::win::server {

namespace {

namespace fs = std::filesystem;
namespace skin = suzu::win::skin;
namespace json = suzu::input::json;
using JsonKV = std::vector<std::pair<std::string, json::Value>>;

constexpr int kMaxSide = 8192;
constexpr double kMaxTotalPixels = 64'000'000.0;
constexpr int kBackgroundMaxHeight = 400;   // 候选框最高约 60 pt，高分屏下 120 像素，留足余量
constexpr int kWidgetMaxSide = 512;         // 挂件最高 160 pt，像素画不受此限
constexpr uintmax_t kMaxSourceBytes = 256u << 20;
constexpr size_t kMaxFrames = 240;

const char* const kUnreadable = "无法读取这张图片";

const json::Value* Find(const JsonKV& kv, const char* key) {
  for (const auto& item : kv) {
    if (item.first == key) return &item.second;
  }
  return nullptr;
}

std::string Str(const JsonKV& kv, const char* key) {
  const auto* v = Find(kv, key);
  return (v && v->kind == json::Value::String) ? v->str : std::string();
}

bool Bool(const JsonKV& kv, const char* key, bool def) {
  const auto* v = Find(kv, key);
  return (v && v->kind == json::Value::Bool) ? v->b : def;
}

uint32_t Fail(uint32_t status, const std::string& msg, std::string& out) {
  out = "{\"error\":" + json::quote(msg) + "}";
  return status;
}

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

fs::path SkinsPath(const std::string& user_dir_utf8) {
  return fs::path(skin::SkinsDir(Utf8ToWide(user_dir_utf8)));
}

// 8 位十六进制，与 Mac 的 UUID 前 8 位同样长
std::string NewId() {
  static thread_local std::mt19937 rng{std::random_device{}()};
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%08x", static_cast<unsigned>(rng()));
  return buf;
}

// skins\ 下还没被占用的文件名：<prefix>-<id>.<ext>
std::string UniqueName(const fs::path& dir, const std::string& prefix, const std::string& ext) {
  std::string name;
  for (int i = 0; i < 16; i++) {
    name = prefix + "-" + NewId() + "." + ext;
    std::error_code ec;
    if (!fs::exists(dir / fs::path(Utf8ToWide(name)), ec)) break;
  }
  return name;
}

// 按文件头判断格式，决定原图的扩展名
const char* DetectExt(const std::vector<uint8_t>& b) {
  auto at = [&](size_t off, const char* sig, size_t n) {
    return b.size() >= off + n && std::memcmp(b.data() + off, sig, n) == 0;
  };
  if (at(0, "\x89PNG\r\n\x1a\n", 8)) return "png";
  if (at(0, "GIF8", 4)) return "gif";
  if (at(0, "\xFF\xD8\xFF", 3)) return "jpg";
  if (at(0, "RIFF", 4) && at(8, "WEBP", 4)) return "webp";
  if (at(0, "BM", 2)) return "bmp";
  if (at(0, "II*\0", 4) || at(0, "MM\0*", 4)) return "tiff";
  if (at(0, "\0\0\1\0", 4)) return "ico";
  if (at(4, "ftypavif", 8)) return "avif";
  if (at(4, "ftyp", 4)) return "heic";
  return "img";
}

bool ReadBytes(const fs::path& p, std::vector<uint8_t>& out) {
  std::error_code ec;
  const uintmax_t size = fs::file_size(p, ec);
  if (ec || size == 0 || size > kMaxSourceBytes) return false;
  std::ifstream in(p, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !out.empty();
}

bool WriteBytes(const fs::path& p, const void* data, size_t n) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
  return static_cast<bool>(out);
}

void RemoveQuietly(const fs::path& p) {
  std::error_code ec;
  fs::remove(p, ec);
}

// 等比缩小到最长边不超过 max_side（Mac 的 downscaled）
bool Downscale(skin::Animation& a, int max_side) {
  const int side = std::max(a.width, a.height);
  if (side <= max_side) return true;
  const double k = double(max_side) / side;
  const int w = std::max(1, static_cast<int>(std::lround(a.width * k)));
  const int h = std::max(1, static_cast<int>(std::lround(a.height * k)));
  skin::Animation out;
  if (!skin::Resize(a, w, h, out)) return false;
  a = std::move(out);
  return true;
}

skin::Animation FirstFrame(const skin::Animation& a) {
  skin::Animation out;
  out.width = a.width;
  out.height = a.height;
  out.frames.push_back(a.frames.front());
  out.delays.push_back(a.delays.empty() ? 0.1 : a.delays.front());
  return out;
}

struct Processed {
  skin::Animation anim;
  bool pixel_art = false;
  std::string svg;
};

// Mac 的 SkinImport.widget：各帧拼起来一次交给核心，动图的所有帧共用同一套背景、网格与裁边。
// 不是像素画时再缩到最长边 512。失败时返回核心的状态码。
SuzuStatus ProcessWidget(const SkinCoreFns& core, skin::Animation src, bool remove_background, bool restore_pixels,
                         Processed& out) {
  const size_t n = src.frames.size();
  double k = std::min(1.0, double(kMaxSide) / std::max(src.width, src.height));
  k = std::min(k, std::sqrt(kMaxTotalPixels / (double(src.width) * src.height * double(n))));
  if (k < 1) {
    const int w = std::max(1, static_cast<int>(src.width * k));
    const int h = std::max(1, static_cast<int>(src.height * k));
    skin::Animation scaled;
    if (!skin::Resize(src, w, h, scaled)) return SUZU_E_INTERNAL;
    src = std::move(scaled);
  }
  std::vector<uint8_t> buf;
  buf.reserve(size_t(src.width) * src.height * 4 * n);
  for (const auto& f : src.frames) buf.insert(buf.end(), f.begin(), f.end());

  SuzuSkinImage img;
  SUZU_STRUCT_INIT(SuzuSkinImage, img);
  uint32_t flags = 0;
  if (remove_background) flags |= SUZU_SKIN_REMOVE_BACKGROUND;
  if (restore_pixels) flags |= SUZU_SKIN_PIXEL_ART;
  const SuzuStatus st = core.process(buf.data(), src.width, src.height, static_cast<int32_t>(n), flags, &img);
  if (st != SUZU_OK) return st;
  if (img.rgba == nullptr || img.width <= 0 || img.height <= 0 || img.frame_count <= 0) {
    core.free_image(&img);
    return SUZU_E_INVALID_ARGUMENT;
  }
  out.anim = skin::Animation{};
  out.anim.width = img.width;
  out.anim.height = img.height;
  const size_t frame_bytes = size_t(img.width) * img.height * 4;
  for (int32_t i = 0; i < img.frame_count; i++) {
    const uint8_t* p = img.rgba + frame_bytes * size_t(i);
    out.anim.frames.emplace_back(p, p + frame_bytes);
    out.anim.delays.push_back(size_t(i) < src.delays.size() ? src.delays[size_t(i)] : 0.1);
  }
  out.pixel_art = img.pixel_art;
  out.svg = img.svg ? img.svg : "";
  core.free_image(&img);
  if (!out.pixel_art && !Downscale(out.anim, kWidgetMaxSide)) return SUZU_E_INTERNAL;
  return SUZU_OK;
}

// Mac 的 SkinImport.background：可还原像素画；其他图片把高度缩到 400 像素以内，宽度不超过 8192
SuzuStatus ProcessBackground(const SkinCoreFns& core, skin::Animation src, bool restore_pixels, Processed& out) {
  const double k = std::min({1.0, double(kMaxSide) / std::max(src.width, src.height),
                             std::sqrt(kMaxTotalPixels / (double(src.width) * src.height))});
  if (k < 1 && !Downscale(src, static_cast<int>(std::max(src.width, src.height) * k))) return SUZU_E_INTERNAL;
  if (restore_pixels) {
    Processed w;
    const SuzuStatus st = ProcessWidget(core, src, false, true, w);
    if (st != SUZU_OK) return st;
    if (w.pixel_art) {
      out.anim = FirstFrame(w.anim);
      out.pixel_art = true;
      return SUZU_OK;
    }
  }
  out.pixel_art = false;
  if (src.height > kBackgroundMaxHeight) {
    const int side = static_cast<int>(
        std::lround(double(std::max(src.width, src.height)) * kBackgroundMaxHeight / src.height));
    if (!Downscale(src, side)) return SUZU_E_INTERNAL;
  }
  out.anim = std::move(src);
  return SUZU_OK;
}

std::string SlicesJson(const SkinSlices& s) {
  return "\"slice_top\":" + std::to_string(s.top) + ",\"slice_right\":" + std::to_string(s.right) +
         ",\"slice_bottom\":" + std::to_string(s.bottom) + ",\"slice_left\":" + std::to_string(s.left);
}

}  // namespace

SkinSlices AutoSkinSlices(const uint8_t* px, int w, int h) {
  SkinSlices out;
  if (px == nullptr || w <= 0 || h <= 0) return out;
  auto at = [&](int x, int y) { return px + (size_t(y) * w + x) * 4; };
  const uint8_t* c = at(w / 2, h / 2);
  const int cr = c[0], cg = c[1], cb = c[2], ca = c[3];
  // 与图片中心一样：同为透明，或颜色差不到 40
  auto interior = [&](int x, int y) {
    const uint8_t* p = at(x, y);
    if (ca < 16) return p[3] < 16;
    return p[3] >= 16 && std::abs(p[0] - cr) + std::abs(p[1] - cg) + std::abs(p[2] - cb) < 40;
  };
  // 从边往里扫，九成与中心一样的那一行（列）就是切线；扫不到时取三分之一
  auto scan = [](int count, auto&& line_ratio) {
    for (int d = 0; d < std::max(1, count / 2); d++) {
      if (line_ratio(d) >= 0.9) return d;
    }
    return count / 3;
  };
  // 只看中间三分之一，避开四角的花纹
  const int y0 = h / 3, y1 = std::max(h / 3 + 1, 2 * h / 3);
  const int x0 = w / 3, x1 = std::max(w / 3 + 1, 2 * w / 3);
  auto column = [&](int x) {
    int hit = 0;
    for (int y = y0; y < y1; y++) hit += interior(x, y) ? 1 : 0;
    return double(hit) / (y1 - y0);
  };
  auto row = [&](int y) {
    int hit = 0;
    for (int x = x0; x < x1; x++) hit += interior(x, y) ? 1 : 0;
    return double(hit) / (x1 - x0);
  };
  const int tl = scan(w, [&](int d) { return column(d); });
  const int tr = scan(w, [&](int d) { return column(w - 1 - d); });
  const int tt = scan(h, [&](int d) { return row(d); });
  const int tb = scan(h, [&](int d) { return row(h - 1 - d); });
  // 角上的花纹常比边厚：沿紧贴边内侧的那一行（列）从角往里量，花纹伸到哪里，切线就放到哪里
  auto reach = [](int count, auto&& inside) {
    int d = 0;
    while (d < count / 2 - 1 && !inside(d)) d++;
    return d;
  };
  const int row_t = std::min(tt, h - 1), row_b = std::max(0, h - 1 - tb);
  const int col_l = std::min(tl, w - 1), col_r = std::max(0, w - 1 - tr);
  out.left = std::max({tl, reach(w, [&](int d) { return interior(d, row_t); }),
                       reach(w, [&](int d) { return interior(d, row_b); })});
  out.right = std::max({tr, reach(w, [&](int d) { return interior(w - 1 - d, row_t); }),
                        reach(w, [&](int d) { return interior(w - 1 - d, row_b); })});
  out.top = std::max({tt, reach(h, [&](int d) { return interior(col_l, d); }),
                      reach(h, [&](int d) { return interior(col_r, d); })});
  out.bottom = std::max({tb, reach(h, [&](int d) { return interior(col_l, h - 1 - d); }),
                         reach(h, [&](int d) { return interior(col_r, h - 1 - d); })});
  return out;
}

uint32_t ImportSkin(const std::string& user_dir_utf8, const std::string& payload_json, const SkinCoreFns& core,
                    std::string& out) {
  JsonKV kv;
  std::string perr;
  if (!json::parse_flat_object(payload_json, &kv, &perr)) return Fail(SUZU_E_VALIDATION, "请求格式不对：" + perr, out);
  const std::string role = Str(kv, "role");
  const bool is_background = role == "background", is_widget = role == "widget", is_frame = role == "frame",
             is_piece = role == "piece";
  if (!is_background && !is_widget && !is_frame && !is_piece) return Fail(SUZU_E_VALIDATION, "未知的图片用途", out);
  // 默认值与外观文件一致
  const bool remove_background = Bool(kv, "remove_background", is_widget);
  const bool restore_pixels = Bool(kv, "restore_pixels", !is_piece);
  const std::string path_utf8 = Str(kv, "path");
  std::string source = Str(kv, "source");
  if (path_utf8.empty() == source.empty()) return Fail(SUZU_E_VALIDATION, "path 与 source 须给且只给一个", out);
  if (!source.empty() && !skin::IsValidSkinName(source)) return Fail(SUZU_E_VALIDATION, "图片文件名不合法", out);
  if (core.process == nullptr || core.free_image == nullptr) {
    return Fail(SUZU_E_NOT_IMPLEMENTED, "输入核心版本太旧，不支持导入图片", out);
  }

  const fs::path dir = SkinsPath(user_dir_utf8);
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (!fs::is_directory(dir, ec)) return Fail(SUZU_E_IO, "无法创建图片目录", out);

  // 背景和边框只用第一帧，挂件读全部帧（与 Mac 相同）
  const size_t max_frames = is_widget ? kMaxFrames : 1;
  skin::Animation src;
  fs::path saved_original;   // 本次新存的原图，处理失败时删掉
  if (!path_utf8.empty()) {
    const fs::path picked(Utf8ToWide(path_utf8));
    std::vector<uint8_t> bytes;
    if (picked.empty() || !picked.is_absolute() || !ReadBytes(picked, bytes) ||
        !skin::DecodeBytes(bytes.data(), bytes.size(), src, max_frames)) {
      return Fail(SUZU_E_VALIDATION, kUnreadable, out);
    }
    // 原图另存一份，之后切换“去除纯色背景”“还原像素画”时从原图重新处理
    source = UniqueName(dir, role + "-original", DetectExt(bytes));
    saved_original = dir / fs::path(Utf8ToWide(source));
    if (!WriteBytes(saved_original, bytes.data(), bytes.size())) {
      RemoveQuietly(saved_original);
      return Fail(SUZU_E_IO, "保存原图失败", out);
    }
  } else if (!skin::DecodeFile((dir / fs::path(Utf8ToWide(source))).wstring(), src, max_frames)) {
    return Fail(SUZU_E_VALIDATION, kUnreadable, out);
  }

  auto fail_processing = [&](uint32_t status, const std::string& msg) {
    if (!saved_original.empty()) RemoveQuietly(saved_original);
    return Fail(status, msg, out);
  };

  Processed result;
  SuzuStatus st = SUZU_OK;
  if (is_background) {
    st = ProcessBackground(core, std::move(src), restore_pixels, result);
  } else if (is_widget) {
    st = ProcessWidget(core, std::move(src), remove_background, restore_pixels, result);
  } else {
    // 边框（整张或分块）：与挂件同一套处理，只取第一帧
    st = ProcessWidget(core, FirstFrame(src), remove_background, restore_pixels, result);
    if (st == SUZU_OK) result.anim = FirstFrame(result.anim);
  }
  if (st == SUZU_E_INVALID_ARGUMENT) {
    return fail_processing(SUZU_E_VALIDATION, remove_background
                                                  ? "图片处理后是空的，请换一张图片或关闭“去除纯色背景”"
                                                  : "图片处理后是空的，请换一张图片");
  }
  if (st != SUZU_OK || result.anim.frames.empty()) return fail_processing(SUZU_E_VALIDATION, kUnreadable);

  const std::string image = UniqueName(dir, role, "png");
  const fs::path image_path = dir / fs::path(Utf8ToWide(image));
  if (!skin::EncodePngFile(image_path.wstring(), result.anim)) {
    RemoveQuietly(image_path);
    return fail_processing(SUZU_E_IO, "保存图片失败");
  }
  // 像素画挂件另存 SVG（每格一个方块），文件名与图片相同、扩展名为 .svg
  std::string svg_name;
  if (is_widget && !result.svg.empty()) {
    svg_name = image.substr(0, image.size() - 4) + ".svg";
    if (!WriteBytes(dir / fs::path(Utf8ToWide(svg_name)), result.svg.data(), result.svg.size())) svg_name.clear();
  }

  std::string res = "{\"image\":" + json::quote(image) + ",\"source\":" + json::quote(source) +
                    ",\"pixelated\":" + (result.pixel_art ? "true" : "false") +
                    ",\"width\":" + std::to_string(result.anim.width) +
                    ",\"height\":" + std::to_string(result.anim.height) +
                    ",\"frames\":" + std::to_string(result.anim.frames.size());
  if (!svg_name.empty()) res += ",\"svg\":" + json::quote(svg_name);
  if (is_frame) {
    const auto& f = result.anim.frames.front();
    res += "," + SlicesJson(AutoSkinSlices(f.data(), result.anim.width, result.anim.height));
  }
  out = res + "}";
  return SUZU_OK;
}

uint32_t NormalizeSkin(const std::string& user_dir_utf8, const std::string& payload_json, const SkinCoreFns& core,
                       std::string& out) {
  JsonKV kv;
  std::string perr;
  if (!json::parse_flat_object(payload_json, &kv, &perr)) return Fail(SUZU_E_VALIDATION, "请求格式不对：" + perr, out);
  const std::string role = Str(kv, "role");
  const bool is_background = role == "background", is_widget = role == "widget", is_frame = role == "frame",
             is_piece = role == "piece";
  if (!is_background && !is_widget && !is_frame && !is_piece) return Fail(SUZU_E_VALIDATION, "未知的图片用途", out);
  const std::string path_utf8 = Str(kv, "path");
  if (path_utf8.empty()) return Fail(SUZU_E_VALIDATION, "缺少图片路径", out);
  const bool pixelated = Bool(kv, "pixelated", false);

  const fs::path dir = SkinsPath(user_dir_utf8);
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (!fs::is_directory(dir, ec)) return Fail(SUZU_E_IO, "无法创建图片目录", out);

  const size_t max_frames = is_widget ? kMaxFrames : 1;
  const fs::path picked(Utf8ToWide(path_utf8));
  std::vector<uint8_t> bytes;
  skin::Animation anim;
  if (picked.empty() || !picked.is_absolute() || !ReadBytes(picked, bytes) ||
      !skin::DecodeBytes(bytes.data(), bytes.size(), anim, max_frames) || anim.frames.empty()) {
    return Fail(SUZU_E_VALIDATION, kUnreadable, out);
  }

  if (is_background) {
    const double k = std::min({1.0, double(kMaxSide) / std::max(anim.width, anim.height),
                               std::sqrt(kMaxTotalPixels / (double(anim.width) * anim.height))});
    if (k < 1 && !Downscale(anim, static_cast<int>(std::max(anim.width, anim.height) * k))) {
      return Fail(SUZU_E_INTERNAL, kUnreadable, out);
    }
    if (anim.height > kBackgroundMaxHeight) {
      const int side = static_cast<int>(
          std::lround(double(std::max(anim.width, anim.height)) * kBackgroundMaxHeight / anim.height));
      if (!Downscale(anim, std::min(side, kMaxSide))) return Fail(SUZU_E_INTERNAL, kUnreadable, out);
    }
    if (anim.frames.size() > 1) anim = FirstFrame(anim);
  } else {
    if (!is_widget && anim.frames.size() > 1) anim = FirstFrame(anim);
    if (!Downscale(anim, kWidgetMaxSide)) return Fail(SUZU_E_INTERNAL, kUnreadable, out);
    // 挂件总帧像素预算与候选窗保持一致（32 MB / 4 = 8,388,608 像素）
    constexpr size_t kWidgetMaxTotalPixels = 8'388'608;
    const size_t per_frame = size_t(anim.width) * anim.height;
    if (is_widget && per_frame > 0) {
      const size_t max_keep = std::max<size_t>(1, kWidgetMaxTotalPixels / per_frame);
      if (anim.frames.size() > max_keep) {
        anim.frames.resize(max_keep);
        if (anim.delays.size() > max_keep) anim.delays.resize(max_keep);
      }
    }
  }

  // 像素画挂件尝试生成 SVG，让导入的外观包也能“导出 SVG”（不改动已处理好的像素数据）
  std::string svg;
  if (is_widget && pixelated && core.process != nullptr && core.free_image != nullptr) {
    Processed probe;
    if (ProcessWidget(core, anim, false, true, probe) == SUZU_OK && probe.pixel_art && !probe.svg.empty()) {
      svg = std::move(probe.svg);
    }
  }

  const std::string image = UniqueName(dir, role, "png");
  const fs::path image_path = dir / fs::path(Utf8ToWide(image));
  if (!skin::EncodePngFile(image_path.wstring(), anim)) {
    RemoveQuietly(image_path);
    return Fail(SUZU_E_IO, "保存图片失败", out);
  }
  std::string svg_name;
  if (!svg.empty()) {
    svg_name = image.substr(0, image.size() - 4) + ".svg";
    if (!WriteBytes(dir / fs::path(Utf8ToWide(svg_name)), svg.data(), svg.size())) svg_name.clear();
  }

  std::string res = "{\"image\":" + json::quote(image) +
                    ",\"width\":" + std::to_string(anim.width) +
                    ",\"height\":" + std::to_string(anim.height) +
                    ",\"frames\":" + std::to_string(anim.frames.size());
  if (!svg_name.empty()) res += ",\"svg\":" + json::quote(svg_name);
  out = res + "}";
  return SUZU_OK;
}

uint32_t ReadSkinSlices(const std::string& user_dir_utf8, const std::string& payload_json, std::string& out) {
  JsonKV kv;
  std::string perr;
  if (!json::parse_flat_object(payload_json, &kv, &perr)) return Fail(SUZU_E_VALIDATION, "请求格式不对：" + perr, out);
  const std::string image = Str(kv, "image");
  if (!skin::IsValidSkinName(image)) return Fail(SUZU_E_VALIDATION, "图片文件名不合法", out);
  skin::Animation anim;
  const fs::path p = SkinsPath(user_dir_utf8) / fs::path(Utf8ToWide(image));
  if (!skin::DecodeFile(p.wstring(), anim, 1)) return Fail(SUZU_E_VALIDATION, kUnreadable, out);
  out = "{" + SlicesJson(AutoSkinSlices(anim.frames.front().data(), anim.width, anim.height)) + "}";
  return SUZU_OK;
}

uint32_t RemoveSkins(const std::string& user_dir_utf8, const std::string& payload_json, std::string& out) {
  JsonKV kv;
  std::string perr;
  if (!json::parse_flat_object(payload_json, &kv, &perr)) return Fail(SUZU_E_VALIDATION, "请求格式不对：" + perr, out);
  const std::string names = Str(kv, "names");
  std::vector<std::string> list;
  size_t start = 0;
  while (start <= names.size()) {
    const size_t bar = names.find('|', start);
    const std::string name = names.substr(start, bar == std::string::npos ? std::string::npos : bar - start);
    if (!name.empty()) {
      if (!skin::IsValidSkinName(name)) return Fail(SUZU_E_VALIDATION, "图片文件名不合法：" + name, out);
      list.push_back(name);
    }
    if (bar == std::string::npos) break;
    start = bar + 1;
  }
  const fs::path dir = SkinsPath(user_dir_utf8);
  int removed = 0;
  for (const auto& name : list) {
    std::vector<fs::path> targets{dir / fs::path(Utf8ToWide(name))};
    // 挂件的像素画 SVG 跟着图片删（Mac 的 clearWidget 也删）
    if (name.rfind("widget-", 0) == 0 && name.size() > 4 && name.compare(name.size() - 4, 4, ".png") == 0) {
      targets.push_back(dir / fs::path(Utf8ToWide(name.substr(0, name.size() - 4) + ".svg")));
    }
    for (const auto& p : targets) {
      std::error_code ec, ec2;
      if (fs::remove(p, ec)) {
        removed++;
      } else if (ec && fs::exists(p, ec2)) {
        return Fail(SUZU_E_IO, "删除图片失败：" + name, out);
      }
    }
  }
  out = "{\"removed\":" + std::to_string(removed) + "}";
  return SUZU_OK;
}

}  // namespace suzu::win::server
