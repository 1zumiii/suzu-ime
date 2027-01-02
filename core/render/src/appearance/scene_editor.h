#pragma once

#include <string>
#include <utility>
#include <vector>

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

// 从这一版起认识环境反射、接触阴影与玻璃
inline constexpr const char* kSurroundingsSince = "3.4.0";
// 从这一版起认识贴图、像素化、表面花样，以及部件的挂载、动作、路线与伸缩
inline constexpr const char* kPartPropsSince = "3.7.0";
// 从这一版起，灯光和光环也有动作、跟随与状态，光环能挂到每个候选上；模型能透光折射、能带贴图，底板能铺贴图，玻璃边缘有色散，场景能用高动态范围，能放粒子
inline constexpr const char* kLightPropsSince = "4.2.0";

Value LayoutView(const Value& root);
bool SetLayoutNumber(Value& root, std::string_view key, double value);
bool NeedsRecentScene(const Value& root);
bool NeedsSurroundings(const Value& root);
Value EnvironmentView(const Value& root);
bool SetEnvironmentNumber(Value& root, std::string_view key, double value);
bool SetEnvironmentColor(Value& root, std::string_view key, std::string_view hex);
// 罩在文字前面的玻璃，没有时为 null
Value GlassView(const Value* slot);
bool SetGlassNumber(Value& slot, std::string_view key, double value);
bool SetGlassColor(Value& slot, std::string_view hex);
// 早先只有上下底座的写法换成四边，箭头用候选卡片的换成自己的底板。画出来不变
void UpgradeSlots(Value& root);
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
bool SetSelectTremor(Value& root, std::string_view key, double value);
// 底板和选中项上可以加的效果。有没有看存没存，与强度是不是 0 无关
bool HasEffect(const Value* slot, const Value* material, std::string_view name);
Value EffectsOf(const Value* slot, const Value* material);
// 只需增删一个键的几种，移除对每一种都管用
bool SetPlainEffect(Value& slot, Value& material, std::string_view name, bool on);
// 操作带 keep 且已经有这一项时，调到 0 也留着
Value ShadowView(const Value* slot);
bool SetOwnShadow(Value& slot, bool on);
bool SetShadowNumber(Value& slot, std::string_view key, double value);
bool SetShadowColor(Value& slot, std::string_view color);
bool Keeps(const Value& op, const Value& target, std::string_view key);
bool SetLit(Value& target, bool on);
bool SetTexture(Value& material, std::string_view shape);
bool SetTextureLayer(Value& material, std::string_view layer);
// scene_editor_parts.cpp：按路径改通用属性、花样与像素化
bool PutPart(int kind, Value& part, const Value& op);
bool PutSlot(Value& slot, const Value& op);
bool PutScene(Value& root, const Value& op);
Value NewSprite();
// scene_editor_groups.cpp：部件的分组，只管归类，不影响画面
std::string GroupOf(const Value* part);
bool HasGroup(const Value& root, std::string_view name);
bool AddGroup(Value& root, std::string_view name);
bool RenameGroup(Value& root, std::string_view from, std::string_view to);
bool RemoveGroup(Value& root, std::string_view name, bool parts);
// 大纲里的每一行。front_to_back 为灯光以外的部件和候选框 (0, 0)
Value OutlineView(const Value& root, const std::vector<std::pair<int, int>>& front_to_back);
// particle_presets.cpp：换成一组现成的参数（sparks、stardust、bubbles、snow、petals），名字、前后、种子不变。没有这一组时返回 false
bool UseParticlePreset(Value& part, std::string_view id);
bool HasSurfaceFx(const Value* slot, std::string_view name);
void ListSurfaceFx(const Value* slot, Value& out);
bool SetSurfaceFx(Value& slot, std::string_view name, bool on);
bool NeedsPartProps(const Value& root);
bool NeedsLightProps(const Value& root);
bool Traced(const Value& root);  // 用到了光线追踪：有透光的模型，或者灯会投下追踪的阴影
bool NeedsRefraction(const Value& root);
// 模型和底板贴图引用的 .glb
Value FilesOf(const Value& root);
bool RenameFile(Value& root, std::string_view from, std::string_view to);
bool SetMaterialMap(Value& material, const Value& op);
Value PourView(const Value& root);
bool SetPourNumber(Value& root, std::string_view key, double value);

// 见 README.md 的“场景”。都返回结果对象，出错时带 error
Value SceneView(const Value& args);
Value SceneEdit(const Value& args);
Value SceneBlank(const Value& args);
Value SceneIdentity(const Value& args);

}  // namespace suzu::appearance
