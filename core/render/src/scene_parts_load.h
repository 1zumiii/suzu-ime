#pragma once

// 从主题 JSON 读通用的部件属性。写错的键和越界的数都报错，error 指明位置

#include <string>

#include "json_reader.h"
#include "suzu/render/scene_theme.h"

namespace suzu::render {

bool LoadSceneAnchor(const json::Value& part, const std::string& at, bool each, SceneAnchor& out, std::string& error);
bool LoadPartProps(const json::Value& part, const std::string& at, ScenePartProps& out, std::string& error);
// 状态与切换。frames 是贴图的帧数，0 为不是贴图
bool LoadPartStates(const json::Value& part, const std::string& at, size_t frames, ScenePartProps& out, std::string& error);
bool LoadModelShape(const json::Value& part, const std::string& at, SceneThemeModel& m, std::string& error);
bool LoadModelRefract(const json::Value& part, const std::string& at, SceneRefract& out, std::string& error);
bool LoadSurfaceFx(const json::Value& slot, const std::string& at, SceneThemeSurfaceFx& out, std::string& error);
// 编辑器里的分组：名字不重复，部件写的 group 都在其中。不影响画面
bool LoadSceneGroups(const json::Value& root, std::string& error);
bool LoadSceneSprites(const json::Value& root, SceneTheme& theme, std::string& error);
bool LoadSceneParticles(const json::Value& root, SceneTheme& theme, std::string& error);
bool LoadScenePixelate(const json::Value& root, SceneTheme& theme, std::string& error);
bool LoadSceneHdr(const json::Value& root, SceneTheme& theme, std::string& error);

}  // namespace suzu::render
