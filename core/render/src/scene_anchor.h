#pragma once

// 主题里的部件放到画面上：找到挂靠的矩形，算出此刻的样子。

#include <functional>
#include <vector>

#include "suzu/render/scene_theme.h"

namespace suzu::render {

float Wave(double t, float period, float phase) noexcept;
void Sway(const SceneMotion& m, double t, float& x, float& y) noexcept;
float Swing(const SceneMotion& m, double t) noexcept;
float Brightness(const ScenePulse& p, double t) noexcept;
float Turned(float base, float speed, double t) noexcept;

// 可以挂部件的矩形。选中的都已抬起
struct Anchors {
  std::array<RectF, 5> rect{};
  std::array<bool, 5> has{};
  std::vector<RectF> cells;  // 看不见的为空
  int selected = -1;
  RectF home{};              // 选中框停稳时的位置

  Anchors(const DisplayList& list, const SceneTheme& theme, float s);
  bool Has(SceneAnchor a) const noexcept { return has[static_cast<size_t>(a)]; }
  // 挂在每个候选上时取选中的那个，供编辑器显示
  const RectF& Of(SceneAnchor a) const noexcept { return rect[static_cast<size_t>(a)]; }
};

// 伸缩之后有多大。没有伸缩时不动
void StretchedHalf(const SceneThemeModel& m, const RectF& at, float s, float& half_w, float& half_h) noexcept;
void SpriteHalf(const SceneThemeSprite& m, const RectF& at, float s, float& half_w, float& half_h) noexcept;

class PartPlacer {
 public:
  PartPlacer(const DisplayList& list, const Anchors& anchors, const SceneReactions* react, float scale, float cell, double t);
  // widest 是同样的灯，大小取各种样子里最大的
  void Lights(const SceneTheme& theme, Scene& out, std::vector<SceneLight>& widest) const;
  void Models(const SceneTheme& theme, Scene& out) const;
  void Sprites(const SceneTheme& theme, Scene& out) const;
  void Rings(const SceneTheme& theme, Scene& out) const;
  void Halos(const SceneTheme& theme, Scene& out) const;
  void Particles(const SceneTheme& theme, Scene& out) const;
  void ParticleReach(const SceneTheme& theme, const std::function<void(float, float, float, float)>& include) const;  // 见 scene_particles.cpp
  // 所有部件可能占到的范围，不随时间变
  void Reach(const SceneTheme& theme, const std::function<void(float, float, float, float)>& include) const;

 private:
  struct Spot {
    RectF rect{};
    ScenePose pose{};
    bool selected = false;
    int frame = 0;  // 有状态的贴图此刻是哪一帧
  };
  std::vector<Spot> Spots(SceneAnchor a, const ScenePartProps& p, int frames = 1, float fps = 0.0f) const;
  std::vector<RectF> Rects(SceneAnchor a, const ScenePartProps& p) const;

  void Snap(float& middle, float& half) const noexcept;

  float cell_;  // 像素化的格子，像素，0 为没有
  const DisplayList& list_;
  const Anchors& anchors_;
  const SceneReactions* react_;
  float s_;
  double t_;
};

}  // namespace suzu::render
