#pragma once

// 可扩展渲染管线接口：材质（Material）、图层（Layer）、渲染模板（Template）与后处理（PostProcess）。
// 当前实现状态：
// - Layer（visible / opacity / blend）：已接入布局器并透传至 DrawCommand。
// - RenderTemplate（ClassicBar / FloatingPill / CardGrid / MinimalInline）：已全部接入布局器。
// - MaterialSpec（LinearGradient / BackdropBlur / NoisePaper）与 PostProcessPass（PaperGrain / Vignette / Bloom）：
//   已接入布局器与 Headless 光栅器，不支持高级特性的薄后端可安全降级为纯色 / Normal 混合。

#include <cstdint>
#include <string>
#include <vector>

#include "suzu/render/types.h"

namespace suzu::render {

// ---- 1. 材质（Material） ----

enum class MaterialKind : uint8_t {
  kSolid = 0,          // 标准纯色
  kLinearGradient = 1, // 线性渐变
  kBackdropBlur = 2,   // 毛玻璃 / Acrylic / Mica（供支持合成的后端使用）
  kNoisePaper = 3,     // 暖纸 / 细颗粒纹理
  kImagePattern = 4,   // 位图平铺 / 裁剪材质
  kCustomShader = 5,   // 预留自定义着色器（GPU 后端扩展）
};

struct MaterialSpec {
  uint32_t id = 0;  // 0 表示未绑定扩展材质，直接用 DrawCommand::color
  MaterialKind kind = MaterialKind::kSolid;
  Rgba primary_color{};
  Rgba secondary_color{};
  float angle_deg = 0.0f;
  float blur_radius = 0.0f;
  float tint_opacity = 1.0f;
  float noise_strength = 0.0f;
  uint32_t asset_id = 0;
  uint32_t shader_id = 0;
};

// ---- 2. 图层与混合（Layer & Blend） ----

enum class RenderLayer : uint8_t {
  kBackdrop = 0,      // 底层阴影 / 毛玻璃底板
  kPanelFill = 1,     // 面板底材
  kBackgroundArt = 2, // 背景图与滚动装饰
  kHighlight = 3,     // 选中高亮块
  kContent = 4,       // 文本、Emoji、推理标识、翻页器
  kBorderFrame = 5,   // 描边与九宫格花边
  kOverlayWidget = 6, // 顶层挂件
  kPostFx = 7,        // 后处理叠加层
};

enum class BlendMode : uint8_t {
  kNormal = 0,
  kMultiply = 1,
  kScreen = 2,
  kOverlay = 3,
  kAdd = 4,
};

struct LayerState {
  RenderLayer layer = RenderLayer::kContent;
  BlendMode blend = BlendMode::kNormal;
  float opacity = 1.0f;
  bool visible = true;
};

// ---- 3. 渲染模板（RenderTemplate） ----

enum class RenderTemplateKind : uint8_t {
  kClassicBar = 0,    // 经典横/竖排候选框
  kFloatingPill = 1,  // 全圆角胶囊风格
  kCardGrid = 2,      // 卡片分格模板
  kMinimalInline = 3, // 极简无框内联
  kCustom = 255,      // 自定义模板 ID
};

struct RenderTemplateSpec {
  RenderTemplateKind kind = RenderTemplateKind::kClassicBar;
  uint32_t custom_id = 0;
  float corner_scale = 1.0f;
  float spacing_scale = 1.0f;
  bool pill_highlight = false;
  std::string name;
};

// ---- 4. 后处理（PostProcess） ----

enum class PostProcessKind : uint8_t {
  kNone = 0,
  kUnsharpMask = 1, // 透明边缘安全锐化
  kBloom = 2,       // 微光泛光
  kPaperGrain = 3,  // 纸纹颗粒
  kVignette = 4,    // 柔和暗角
  kColorGrade = 5,  // 色调/对比度微调
  kCustomPass = 255,
};

struct PostProcessPass {
  PostProcessKind kind = PostProcessKind::kNone;
  uint32_t custom_id = 0;
  float intensity = 0.0f;
  float radius = 0.0f;
  float threshold = 0.0f;
  Rgba tint{255, 255, 255, 255};
  bool enabled = true;
};

struct RenderPipelineConfig {
  RenderTemplateSpec render_template{};
  std::vector<MaterialSpec> materials;
  std::vector<LayerState> layers;
  std::vector<PostProcessPass> post_passes;
};

}  // namespace suzu::render
