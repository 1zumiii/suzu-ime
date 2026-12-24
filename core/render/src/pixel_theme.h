#pragma once

#include <memory>
#include <string>

#include "json_reader.h"
#include "suzu/render/pixel_rig.h"

namespace suzu::render {

// 未知键、越界数值、缺失引用一律报错
bool ReadPixelTheme(const json::Value& v, std::shared_ptr<const PixelTheme>& out, std::string& error);
bool ReadSceneLayout(const json::Value& v, SceneLayout& out, std::string& error);

}  // namespace suzu::render
