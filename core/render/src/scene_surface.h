#pragma once

#include <cstdint>
#include <vector>

#include "suzu/render/scene.h"

namespace suzu::render {

// 扫描线、雪花点和光带，叠在各形状的表面上，不受光照
void DrawSurfaceFx(const Scene& s, std::vector<uint8_t>& out);

}  // namespace suzu::render
