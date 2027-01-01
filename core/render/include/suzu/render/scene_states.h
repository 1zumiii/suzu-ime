#pragma once

// 部件的状态机：每个部件有几种状态，各有自己的样子和画面；发生一件事或过了几秒，从一种换到另一种。
// 没写 states 的部件不经过这里。

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "suzu/render/scene_parts.h"

namespace suzu::render {

struct SceneTheme;

// 这一帧发生了什么，由 SceneReactions 写好
struct SceneBeat {
  double now = 0.0;
  float speed = 1.0f;
  bool still = false;   // 减少动态效果：换状态直接到位，不等时间
  bool fresh = false, typed = false, paged = false, moved = false;
  bool resumed = false;  // 收起不久又弹出，收起的时间照算
  int asked = -1;       // 编辑主题时点了试看
  int selected = -1, was = -1;
  size_t count = 0;
};

class SceneStates {
 public:
  // 编辑主题时让一个部件停在某个状态，state 为 -1 即放开。kind 为 0 模型、1 贴图、2 光斑、3 光环、4 灯光
  struct Hold {
    int kind = 0, source = 0, state = -1;
  };
  struct Look {
    ScenePose pose{};
    int frame = 0;
  };

  Hold hold{};

  void Clear() noexcept { all_.clear(), theme_ = 0; }
  bool Step(const SceneTheme& theme, const SceneBeat& beat);  // 返回这一步有没有换状态
  int At(const ScenePartProps& p, int cell) const noexcept;   // 现在是第几个状态
  Look See(const ScenePartProps& p, int cell, int frames, float fps, double t) const noexcept;
  // 没有画布时的样子：停在第一个状态
  static Look Rest(const ScenePartProps& p, int frames, float fps, double t) noexcept;

 private:
  struct Machine {
    int state = 0;
    double since = 0.0;  // 换到这个状态的时刻，画面和过渡从它算起
    double wait = 0.0;   // “过几秒”从它算起，停画期间不计
    ScenePose from{};
    std::array<double, 3> touched{-1e9, -1e9, -1e9};  // 上次打字、换选、翻页的时刻
  };
  struct Part {
    const ScenePartProps* props = nullptr;
    int frames = 1, held = -1;
    float fps = 0.0f;
    bool each = false;
    std::vector<Machine> cells;
  };
  ScenePose Now(const ScenePartState& to, const Machine& m, double now) const noexcept;
  void Enter(const Part& p, Machine& m, int to, double at, bool instant) noexcept;
  bool Fire(const Part& p, Machine& m, SceneCue cue, bool instant) noexcept;
  bool Run(const Part& p, Machine& m, bool paused, int steps) noexcept;
  double Since(const Part& p, const Machine& m, const SceneStateMove& r) const noexcept;
  void Settle(const Part& p, Machine& m) noexcept;
  double Length(const Part& p, const ScenePartState& s) const noexcept;

  uint64_t theme_ = 0;
  double now_ = 0.0;
  float speed_ = 1.0f;
  std::vector<Part> all_;  // 按 ScenePartProps::machine 排
};

}  // namespace suzu::render
