// 候选框图片处理的 C 接口（见 suzu_core.h），实现在 skin/skin_image.cpp
#include <cstdlib>
#include <cstring>

#include "skin/skin_image.h"
#include "suzu_core.h"

extern "C" {

SUZU_CORE_API SuzuStatus suzu_skin_process(const uint8_t *rgba, int32_t width, int32_t height, int32_t frame_count,
                                           uint32_t flags, SuzuSkinImage *out) {
    if (!rgba || !out || out->struct_size < sizeof(SuzuSkinImage)) return SUZU_E_INVALID_ARGUMENT;
    suzu::input::skin::Options opt;
    opt.remove_background = flags & SUZU_SKIN_REMOVE_BACKGROUND;
    opt.pixel_art = flags & SUZU_SKIN_PIXEL_ART;
    suzu::input::skin::Result r;
    try {
        if (!suzu::input::skin::process(rgba, width, height, frame_count, opt, &r)) return SUZU_E_INVALID_ARGUMENT;
    } catch (...) {
        return SUZU_E_INTERNAL;
    }
    auto *pixels = static_cast<uint8_t *>(std::malloc(r.rgba.size()));
    char *svg = nullptr;
    if (!pixels) return SUZU_E_INTERNAL;
    std::memcpy(pixels, r.rgba.data(), r.rgba.size());
    if (!r.svg.empty()) {
        svg = static_cast<char *>(std::malloc(r.svg.size() + 1));
        if (!svg) { std::free(pixels); return SUZU_E_INTERNAL; }
        std::memcpy(svg, r.svg.c_str(), r.svg.size() + 1);
    }
    out->width = r.width;
    out->height = r.height;
    out->frame_count = r.frames;
    out->rgba = pixels;
    out->svg = svg;
    out->pixel_art = r.pixel_art;
    out->background_removed = r.background_removed;
    out->cell = (float)r.cell;
    return SUZU_OK;
}

SUZU_CORE_API void suzu_skin_image_free(SuzuSkinImage *image) {
    if (!image) return;
    std::free(image->rgba);
    std::free(image->svg);
    image->rgba = nullptr;
    image->svg = nullptr;
}

}  // extern "C"
