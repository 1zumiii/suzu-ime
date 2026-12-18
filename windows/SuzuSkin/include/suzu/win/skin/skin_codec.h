// 候选框图片（背景、挂件、边框）的编解码，设置服务与输入法共用。
// 图片放在用户目录的 skins\ 下，外观只记文件名。静态图存 PNG，动图存 APNG，与 Mac 互通。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace suzu::win::skin {

struct Animation {
  int width = 0, height = 0;                       // 每帧的宽高（像素）
  std::vector<std::vector<uint8_t>> frames;        // RGBA，非预乘 alpha，每帧 width*height*4 字节
  std::vector<double> delays;                      // 每帧停留秒数，与 frames 数量相同
};

struct DecodeLimits {
  int max_width = 16384;
  int max_height = 16384;
  size_t max_total_pixels = 100'000'000;
};

// 用 WIC 解码 PNG、APNG、GIF、JPEG、BMP、WebP，动图各帧已合成好。max_frames 为 1 时只读第一帧。
// 没写或不到 0.02 秒的帧按 0.1 秒算（与浏览器、Mac 一致）。可在任意线程调用，自行初始化 COM。
bool DecodeFile(const std::wstring& path, Animation& out, size_t max_frames = 240,
                const DecodeLimits& limits = {});
bool DecodeBytes(const uint8_t* data, size_t size, Animation& out, size_t max_frames = 240,
                 const DecodeLimits& limits = {});

// 一帧存 PNG，多帧存循环播放的 APNG（整帧、不清除、直接覆盖，停留时间按毫秒记）。先写临时文件再替换。
bool EncodePngFile(const std::wstring& path, const Animation& anim);
bool EncodePngBytes(const Animation& anim, std::vector<uint8_t>& out);

// 各帧缩放到 width×height（按预乘 alpha 插值，透明边不发黑），停留时间不变
bool Resize(const Animation& in, int width, int height, Animation& out);
// 预乘 BGRA 单帧用 WIC Fant 缩放到 dst_w×dst_h（供候选框大倍数缩小背景图缓存）
bool ResizePbgra(const uint8_t* pbgra, int src_w, int src_h, int dst_w, int dst_h,
                 std::vector<uint8_t>& out);

// 文件名只认 [A-Za-z0-9._-]，不以点开头，不含 ".."，不超过 180 字节
bool IsValidSkinName(std::string_view name);

// user_dir + L"\\skins"
std::wstring SkinsDir(const std::wstring& user_dir);

}  // namespace suzu::win::skin
