#pragma once

#include "json_edit.h"

namespace suzu::appearance {

// 一个外观键的类型、范围和默认值，见 schema.cpp。没有这个键时为 null
Value KeyInfo(std::string_view key);

// 候选框的节点、每种节点能用的属性、每个属性在各个状态下存在哪里。
// 设置界面和 MCP 都照它列出属性，新增一种效果只在这里登记一次
Value Nodes();

}  // namespace suzu::appearance
