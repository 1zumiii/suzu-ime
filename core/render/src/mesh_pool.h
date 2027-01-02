#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "suzu/render/scene.h"

namespace suzu::render {

// 读模型文件。内容相同、还有主题在用的直接给同一份：渲染器靠指针判断模型变没变，
// 绘境里每改一下都要重读主题，不能把没变的模型当成新的。traced 为要折射，另建好求交用的树。
// 读不了时返回空指针，error 为原因。可以在任何线程调用
std::shared_ptr<const Mesh> SharedMesh(const std::vector<uint8_t>& file, bool traced, std::string& error);

}  // namespace suzu::render
