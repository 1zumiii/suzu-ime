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
// 从这一版起认识反光、泛光、软影、宝石、光环远近、部件自带的灯、最小间距与像素装置
inline constexpr const char* kRecentSceneSince = "3.3.0";

Value LayoutView(const Value& root);
bool SetLayoutNumber(Value& root, std::string_view key, double value);
bool NeedsRecentScene(const Value& root);
bool HasPartLight(const Value& root);
bool SetPartLight(int kind, Value& part, bool on);
bool SetPartLightColor(int kind, Value& part, std::string_view hex);
bool SetPartLightNumber(int kind, Value& part, std::string_view key, double value);
bool SetPartLightPulse(int kind, Value& part, bool on);
bool SetPartLightPulseNumber(int kind, Value& part, std::string_view key, double value);
Value TransitionsView(const Value& root);
bool SetSelectStyle(Value& root, std::string_view style);
bool SetSelectFeel(Value& root, std::string_view feel);
bool SetSelectNumber(Value& root, std::string_view key, double value);
bool SetSelectPulse(Value& root, std::string_view key, double value);
Value PourView(const Value& root);
bool SetPourNumber(Value& root, std::string_view key, double value);

// 见 README.md 的“场景”。都返回结果对象，出错时带 error
Value SceneView(const Value& args);
Value SceneEdit(const Value& args);
Value SceneBlank(const Value& args);
Value SceneIdentity(const Value& args);

}  // namespace suzu::appearance
