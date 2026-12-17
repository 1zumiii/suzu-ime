#pragma once
// 候选框图片（背景与挂件）的导入处理：去掉纯色背景、还原像素画网格、裁掉透明边、生成 SVG。
// 三端设置程序导入图片时调用，输入法进程只显示处理好的结果。不依赖图片编解码，调用方传入解码后的 RGBA。
#include <cstdint>
#include <string>
#include <vector>

namespace suzu::input::skin {

struct Options {
    bool remove_background = false;  // 去掉与边框同色、从边缘连通的背景，以及横贯整幅的分隔线
    bool pixel_art = false;          // 尝试还原像素画网格（每格一个像素）
};

struct Result {
    int width = 0, height = 0, frames = 0;  // 每帧的尺寸与帧数
    std::vector<uint8_t> rgba;              // 各帧上下拼接，每帧 width*height*4，非预乘 alpha
    bool pixel_art = false;                 // 认出了像素网格，rgba 为还原后的网格
    bool background_removed = false;        // 去掉了不透明的背景色
    double cell = 0;                        // 像素画每格在原图里的边长（像素），1 表示原图就是一格一像素
    std::string svg;                        // 像素画第一帧的 SVG，否则为空
};

// 上限：每帧最长边 8192（长卷背景），最多 240 帧，总像素数 6400 万。
constexpr int kMaxSide = 8192;
constexpr int kMaxFrames = 240;
constexpr int64_t kMaxTotalPixels = 64LL * 1000 * 1000;

// rgba：frames 帧上下拼接，每帧 width*height*4（非预乘）。全部透明时返回 false。
bool process(const uint8_t * rgba, int width, int height, int frames, const Options & opt, Result * out);

}  // namespace suzu::input::skin
