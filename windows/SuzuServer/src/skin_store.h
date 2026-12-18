#pragma once

#include <cstdint>
#include <string>

#include "suzu_core.h"

namespace suzu::win::server {

// 核心里的图片处理（去背景、还原像素画、裁透明边），旧核心没有时为空
struct SkinCoreFns {
  decltype(&suzu_skin_process) process = nullptr;
  decltype(&suzu_skin_image_free) free_image = nullptr;
};

struct SkinSlices {
  int top = 0, right = 0, bottom = 0, left = 0;
};

// 九宫格切线自动识别（移植自 Mac 的 SkinImport.autoSlices），rgba 为非预乘 RGBA
SkinSlices AutoSkinSlices(const uint8_t* rgba, int width, int height);

// skin.import：{"role", "path" 或 "source", "remove_background", "restore_pixels"}
// 原图另存为 skins\<role>-original-<id>.<ext>，处理结果写 skins\<role>-<id>.png（动图为 APNG）。
// 不改外观文件，也不删旧图，由设置程序写外观后再调 skin.remove。
uint32_t ImportSkin(const std::string& user_dir_utf8, const std::string& payload_json, const SkinCoreFns& core,
                    std::string& out_result_json);

// skin.normalize：{"role", "path", "pixelated"}
// 外观包导入已处理过的图片时调用：解码并按本机用途上限缩放重编码进 skins\，像素画挂件顺便生成 SVG（C4）。
uint32_t NormalizeSkin(const std::string& user_dir_utf8, const std::string& payload_json, const SkinCoreFns& core,
                       std::string& out_result_json);

// skin.slices：{"image"} -> 四条切线
uint32_t ReadSkinSlices(const std::string& user_dir_utf8, const std::string& payload_json,
                        std::string& out_result_json);

// skin.remove：{"names": "a.png|b.png"}，不存在的文件跳过
uint32_t RemoveSkins(const std::string& user_dir_utf8, const std::string& payload_json,
                     std::string& out_result_json);

}  // namespace suzu::win::server
