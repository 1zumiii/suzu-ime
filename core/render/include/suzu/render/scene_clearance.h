#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/scene.h"
#include "suzu/render/scene_theme.h"

namespace suzu::render {

// 候选窗要给输入行让出多大地方。不管主题用了哪些部件，按静止时实际画出来的像素量：
// 换一次排版试画一张缩小的图，实心的都算，光晕、投影和细线不算。
// 结果只随排版和主题变，不随选中、动作和时间变，换选时候选窗不会跳
class SceneClearance {
 public:
  // 原点同 DisplayList，至少有整个候选框那么大
  const RectF& Measure(const DisplayList& list, const SceneTheme& theme, float dpi_scale);

 private:
  void Prepare(const SceneTheme& theme);
  void Draw(const DisplayList& list, float dpi_scale, double at);

  SceneTheme still_;                  // 去掉光和影的主题，跟着选中走的部件每个候选上都放一份
  std::array<bool, 2> moves_{};       // 横排、竖排时有没有来回动的部件，有就多画几个时刻
  std::vector<float> key_;
  uint64_t theme_ = 0;
  RectF solid_{};
  SceneRenderer renderer_;
  SceneFrame frame_;
  std::vector<uint8_t> pixels_;
  std::vector<int> square_;
};

}  // namespace suzu::render
