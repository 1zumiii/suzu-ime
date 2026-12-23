#pragma once

#include <string>

#include "json_edit.h"

namespace suzu::appearance {

// “只留左侧短竖条”的粗细和长度占比，普通样式和场景用同一套
struct LeftBar {
  double width = 3, span = 0.6;
};
inline constexpr LeftBar kLeftBar{};

// 从这一版起认识分段描边和选中框描边，更早的版本会忽略
inline constexpr const char* kStrokesSince = "3.1.0";

// 见 README.md 的“场景”。都返回结果对象，出错时带 error
Value SceneView(const Value& args);
Value SceneEdit(const Value& args);
Value SceneBlank(const Value& args);
Value SceneIdentity(const Value& args);

}  // namespace suzu::appearance
