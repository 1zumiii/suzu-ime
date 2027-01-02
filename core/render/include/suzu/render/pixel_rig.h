#pragma once

// 像素装置：候选是一节节容器，由主题摆放的管路、接头、贴图把它们连成一台仪器。
// 先在粗网格上写材质与法线，光照连续计算，最后量化到每种材质的八级色阶。
// 长度单位都是格；一格多大由主题的 cell 决定。代码不认识具体主题。

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/types.h"

namespace suzu::render {

struct PixelRamp {
  std::string name;
  std::array<Rgba, 8> colors{};  // 由暗到亮
  float shine = 0.0f;            // 高光强弱
  int sharp = 8;                 // 高光集中程度，2 的幂
  float dither = 0.0f;           // 相邻两级之间的交错
  bool through = false;          // 透光：背着光的一面也能照亮
};

// 相对候选位置的一个点。找不到所指的候选、间隙时，用到它的部件整个不画
struct PixelPoint {
  enum class X : uint8_t { kFirst, kLast, kEnd, kGap, kCell };
  enum class Y : uint8_t { kMiddle, kOver, kUnder };
  X x = X::kFirst;
  Y y = Y::kMiddle;
  int index = 0;      // kGap、kCell 的序号，负数从末尾数
  float u = 0.0f;     // kCell 内的横向比例
  int row = 0;        // 第几行，负数从末尾数；按行重复的部件用自己那一行
  bool own = true;    // 没有写 row，跟随重复
  float dx = 0.0f, dy = 0.0f;
};

struct PixelKey {
  char symbol = 0;
  int ramp = 0;
  float shade = 0.0f, nx = 0.0f, ny = 0.0f, opacity = 1.0f;
  bool fire = false;  // 跳动的火
};

struct PixelPart {
  enum class Kind : uint8_t { kPipe, kCollar, kOrb, kSprite, kChannel, kHanger, kLight };
  enum class Each : uint8_t { kOnce, kRow, kJoint };
  enum class When : uint8_t { kAlways, kRow, kColumn };
  Kind kind = Kind::kPipe;
  Each each = Each::kOnce;
  When when = When::kAlways;          // 候选排成一行、排成几行
  int min_items = 0, max_items = 99;
  bool front = false;                 // 在容器前面
  int ramp = 0;
  float shade = 2.0f;
  float radius = 2.0f;
  std::vector<PixelPoint> points;     // 管子的转折点；其余部件只用第一个（通道用两个）
  float bend = 5.0f;                  // 转弯半径
  bool vertical = false;              // 接头套在竖管上
  int wide = 3;
  float level = 0.5f, boil = 0.0f;    // 球形容器的液面与翻动
  int bubbles = 0;
  std::vector<std::string> rows;      // 贴图
  std::vector<PixelKey> keys;
  bool round = false;                 // 贴图按圆柱受光
  float height = 8.0f, reach = 12.0f, power = 1.0f, spread = 0.0f, flicker = 0.0f, halo = 0.0f;  // 灯
};

// 换选时药液怎么动，秒
struct PixelPour {
  float rise = 0.3f;    // 注入新选中的容器
  float flow = 0.27f;   // 药液从旧容器流到新容器
  float drain = 0.3f;   // 旧容器消退到只剩薄薄一层
  float linger = 1.2f;  // 最后那层的余韵
  float stir = 1.0f;    // 晃动的幅度，0 为不晃
  float calm = 1.3f;    // 晃动后恢复平静
};

struct PixelTheme {
  float cell = 1.5f;  // dp
  std::vector<PixelRamp> ramps;
  int wall = 0, liquid = 0, cap = 0;
  float sky = 0.8f;
  float fill_power = 3.6f;  // 装满药液的容器有多亮
  float depth = 1.7f;       // 药液越深处暗多少级
  float etch = 0.0f;        // 浸在药液里的字，笔画下沿的反光
  Rgba halo{};
  float halo_opacity = 0.0f;
  float speed = 1.0f, light = 1.0f;
  PixelPour pour{};
  std::vector<PixelPart> parts;
};

// 主题要求的排版，dp。只会把用户设的间距放大到放得下装置
struct SceneLayout {
  float item_gap = 0.0f, item_height = 0.0f, item_padding = 0.0f;
  float row_gap = 0.0f, column_gap = 0.0f;  // 候选横排、竖排时的行距
  float pager_shift = 0.0f;
  float compact = 0.0f;  // [0, 1]：横排卡片右侧为了让字居中多留的空去掉多少
};

struct PixelTube {
  int x = 0, y = 0, w = 0, r = 0;  // 左端、中心行、长度、半径
  int row = 0;
  int candidate = -1;              // 翻页、拼音行为 -1
  bool selected = false, header = false;
};

struct PixelFrame {
  std::shared_ptr<const PixelTheme> theme;
  int cell = 1;                     // 一格多少像素
  std::vector<PixelTube> tubes;
  int clip_l = -100000, clip_r = 100000;
  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // 占用的范围，右下不含
  RectF solid{};                       // 不算光晕的范围，像素，原点同排版画布
  int origin_x = 0, origin_y = 0;   // 第 0 格左上角在画布里的像素位置
  uint64_t content = 0;             // 文字变了就不同，只换选中不变
  double time = 0.0;
};

// 由排版结果摆好容器，算出占用范围
std::shared_ptr<PixelFrame> BuildPixelFrame(const DisplayList& list, std::shared_ptr<const PixelTheme> theme,
                                            float dpi_scale, double elapsed_s);

// 平台排好的文字，预乘 PBGRA，大小相同。dry 用没选中的颜色，wet 用浸在药液里的颜色，每个像素按液面取其中一份
struct PixelInk {
  std::vector<uint8_t> dry, wet;
  int width = 0, height = 0, stride = 0;
  int margin = 0;  // 四周比排版画布多出多少像素
  int left = 0, top = 0, right = -1, bottom = -1;  // 有墨迹的范围，right 小于 0 为还没量
  void Measure() noexcept;
};

// 跨帧保存液面。换选当帧就灌过文字，之后的动画随时可以被下一次打断
class PixelPainter {
 public:
  void Draw(const PixelFrame& f, int width, int height, std::vector<uint8_t>& pbgra);
  // 交来文字之后，换选时药液从低处漫上来，不必一下淹过文字
  void SetInk(PixelInk ink) { ink_ = std::move(ink); }

 private:
  struct Layer {
    std::vector<int8_t> mat;  // 色阶序号，-1 为空
    std::vector<float> v, nx, ny, a;
    std::vector<uint8_t> flat;  // 不受光照，直接取 v
    void Reset(size_t n);
  };
  struct Lamp {
    float x0 = 0, x1 = 0, y = 0, z = 0, reach = 1, power = 0;
  };
  struct Orb {
    int x = 0, y = 0;
    const PixelPart* part = nullptr;
  };
  struct Fire {
    size_t at = 0;
    bool front = false;  // 画在哪一层
    int x = 0, y = 0, depth = 0, tall = 1;  // 离火口顶多少格、火口多高
    int ramp = 0;
  };

  void Step(const PixelFrame& f);
  void Build(const PixelFrame& f, int width, int height);
  void BuildTube(const PixelFrame& f, const PixelTube& t);
  void BuildPart(const PixelFrame& f, const PixelPart& p, int row, int joint);
  void Pipe(Layer& to, const PixelPart& p, const std::vector<std::array<float, 2>>& points);
  void Fill(const PixelFrame& f);
  void Write(const PixelFrame& f, int width, int height, std::vector<uint8_t>& out) const;
  void Put(Layer& to, int x, int y, int mat, float v, float nx, float ny, float a = 1.0f, bool flat = false);
  void Shade(const PixelFrame& f, const Layer& l, const std::vector<Lamp>& lamps, size_t at, int x, int y, float* rgb) const;

  std::shared_ptr<const PixelTheme> theme_;
  std::vector<PixelTube> tubes_;
  int cell_ = 0, gx_ = 0, gy_ = 0, gw_ = 0, gh_ = 0;  // 网格左上角与大小
  int width_ = 0, height_ = 0, origin_x_ = 0, origin_y_ = 0;
  Layer back_, glass_, liquid_, front_, shine_;
  std::vector<uint8_t> inside_;  // 1：容器内部，2：容器下方的暗影
  std::vector<Lamp> lamps_;
  std::vector<const PixelPart*> lamp_parts_;
  std::vector<Orb> orbs_;
  std::vector<std::array<int, 4>> channels_;
  std::vector<Fire> fires_;
  PixelInk ink_;

  struct State {
    std::vector<float> level, stir;
    int selected = -1;
    uint64_t content = 0;
    double time = -1.0;
    std::vector<float> lean;  // 从哪边灌进来，那边的液面高一些
    float flow = -1.0f, from = 0.0f, to = 0.0f, flow_y = 0.0f;
  } state_;
};

}  // namespace suzu::render
