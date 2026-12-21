#include "celestial_orrery.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace suzu::win::tip {
namespace {

constexpr float kPi = 3.14159265358979323846f;

// 克制高级配色：深靛蓝、银白、淡紫、香槟金（绝无廉价 RGB 电竞灯效）
const D2D1_COLOR_F kIndigoDeep = D2D1::ColorF(0.055f, 0.075f, 0.165f, 0.92f);
const D2D1_COLOR_F kIndigoMid = D2D1::ColorF(0.110f, 0.135f, 0.275f, 0.88f);
const D2D1_COLOR_F kIndigoLit = D2D1::ColorF(0.175f, 0.190f, 0.365f, 0.94f);
const D2D1_COLOR_F kSilver = D2D1::ColorF(0.910f, 0.930f, 0.985f, 1.0f);
const D2D1_COLOR_F kLavender = D2D1::ColorF(0.615f, 0.555f, 0.820f, 1.0f);
const D2D1_COLOR_F kChampagne = D2D1::ColorF(0.898f, 0.776f, 0.529f, 1.0f);
const D2D1_COLOR_F kChampagneWarm = D2D1::ColorF(0.985f, 0.890f, 0.655f, 1.0f);

D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) noexcept {
  c.a = std::clamp(a, 0.0f, 1.0f);
  return c;
}

// 构造八角切面晶体多边形（上下左右四个斜切角，呈现打磨晶质薄片质感）
ID2D1PathGeometry* CreateChamferedCrystal(ID2D1Factory* d2d,
                                          const D2D1_RECT_F& r,
                                          float chamfer) {
  if (d2d == nullptr) return nullptr;
  const float rw = r.right - r.left;
  const float rh = r.bottom - r.top;
  const float ch = std::clamp(chamfer, 1.0f, std::min(rw, rh) * 0.38f);
  ID2D1PathGeometry* geo = nullptr;
  if (FAILED(d2d->CreatePathGeometry(&geo)) || geo == nullptr) return nullptr;
  ID2D1GeometrySink* sink = nullptr;
  if (SUCCEEDED(geo->Open(&sink)) && sink != nullptr) {
    sink->BeginFigure(D2D1::Point2F(r.left + ch, r.top), D2D1_FIGURE_BEGIN_FILLED);
    const D2D1_POINT_2F pts[7] = {
        D2D1::Point2F(r.right - ch, r.top),
        D2D1::Point2F(r.right, r.top + ch),
        D2D1::Point2F(r.right, r.bottom - ch),
        D2D1::Point2F(r.right - ch, r.bottom),
        D2D1::Point2F(r.left + ch, r.bottom),
        D2D1::Point2F(r.left, r.bottom - ch),
        D2D1::Point2F(r.left, r.top + ch),
    };
    sink->AddLines(pts, 7);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    sink->Release();
  }
  return geo;
}

// 3D 倾斜星环投影：返回 (屏幕 x, 屏幕 y, 深度 z)，z < 0 在候选后方，z >= 0 在候选前方
struct OrbitPoint {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;
};

OrbitPoint ProjectOrbit(float cx, float cy, float rx, float ry,
                        float tilt_rad, float theta) noexcept {
  // 局部椭圆平面坐标 (lx, ly_depth)
  const float lx = std::cos(theta) * rx;
  const float lz = std::sin(theta);  // [-1, 1]，负为后半环、正为前半环
  const float ly = lz * ry;
  const float ct = std::cos(tilt_rad);
  const float st = std::sin(tilt_rad);
  return OrbitPoint{cx + lx * ct - ly * st, cy + lx * st + ly * ct, lz};
}

void DrawRadialGlow(ID2D1RenderTarget* rt, float cx, float cy,
                    float rx, float ry, D2D1_COLOR_F center_color) {
  D2D1_GRADIENT_STOP stops[2] = {
      {0.0f, center_color},
      {1.0f, WithAlpha(center_color, 0.0f)},
  };
  ID2D1GradientStopCollection* col = nullptr;
  if (FAILED(rt->CreateGradientStopCollection(stops, 2, &col)) || col == nullptr) return;
  ID2D1RadialGradientBrush* rad = nullptr;
  const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props =
      D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), rx, ry);
  if (SUCCEEDED(rt->CreateRadialGradientBrush(props, col, &rad)) && rad != nullptr) {
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), rad);
    rad->Release();
  }
  col->Release();
}

void DrawOrbitArc(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                  float cx, float cy, float rx, float ry, float tilt_rad,
                  bool front_half, float stroke_w, D2D1_COLOR_F color) {
  constexpr int kSegs = 64;
  const float start_a = front_half ? 0.0f : kPi;
  const float end_a = front_half ? kPi : (2.0f * kPi);
  brush->SetColor(color);
  OrbitPoint prev = ProjectOrbit(cx, cy, rx, ry, tilt_rad, start_a);
  for (int i = 1; i <= kSegs; ++i) {
    const float a = start_a + (end_a - start_a) * (static_cast<float>(i) / kSegs);
    const OrbitPoint cur = ProjectOrbit(cx, cy, rx, ry, tilt_rad, a);
    rt->DrawLine(D2D1::Point2F(prev.x, prev.y), D2D1::Point2F(cur.x, cur.y), brush, stroke_w);
    prev = cur;
  }
}

// 沿倾斜星环画 36 道细密香槟金天文刻度
void DrawOrbitTicks(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                    float cx, float cy, float rx, float ry, float tilt_rad,
                    float rot_phase, bool front_half, float scale) {
  constexpr int kTicks = 36;
  for (int i = 0; i < kTicks; ++i) {
    const float a = rot_phase + (2.0f * kPi * i) / kTicks;
    const float s_sin = std::sin(a);
    if ((s_sin >= 0.0f) != front_half) continue;
    const bool major = (i % 6 == 0);
    const float inner_mul = major ? 0.935f : 0.965f;
    const float outer_mul = major ? 1.035f : 1.015f;
    const OrbitPoint p0 = ProjectOrbit(cx, cy, rx * inner_mul, ry * inner_mul, tilt_rad, a);
    const OrbitPoint p1 = ProjectOrbit(cx, cy, rx * outer_mul, ry * outer_mul, tilt_rad, a);
    const float alpha = front_half ? (major ? 0.42f : 0.22f) : (major ? 0.65f : 0.34f);
    brush->SetColor(WithAlpha(major ? kChampagneWarm : kChampagne, alpha));
    rt->DrawLine(D2D1::Point2F(p0.x, p0.y), D2D1::Point2F(p1.x, p1.y), brush,
                 (major ? 1.25f : 0.85f) * scale);
  }
}

// Syzygy 联合推理双星流光：淡紫与香槟金两道光沿主环相向奔赴，在顶部中央晶体处汇合
void DrawSyzygyStreams(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                       float cx, float cy, float rx, float ry, float tilt_rad,
                       float t, bool front_half, float scale) {
  auto draw_stream = [&](float head_angle, float dir, D2D1_COLOR_F col) {
    constexpr int kTrail = 14;
    for (int i = 0; i < kTrail; ++i) {
      const float frac = 1.0f - static_cast<float>(i) / kTrail;
      const float a = head_angle - dir * static_cast<float>(i) * 0.045f;
      const OrbitPoint pt = ProjectOrbit(cx, cy, rx, ry, tilt_rad, a);
      if ((pt.z >= 0.0f) != front_half) continue;
      const float rad = (i == 0 ? 3.2f : 1.2f + 1.5f * frac) * scale;
      if (i == 0) {
        DrawRadialGlow(rt, pt.x, pt.y, rad * 3.8f, rad * 3.8f, WithAlpha(col, 0.55f));
      }
      brush->SetColor(WithAlpha(col, (front_half ? 0.72f : 0.90f) * frac * frac));
      rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pt.x, pt.y), rad, rad), brush);
    }
  };
  // 顺逆双轨，每隔 ~6 秒在顶部 (-pi/2) 精准汇合
  const float phase = t * 1.05f;
  draw_stream(-kPi * 0.5f + phase, 1.0f, kChampagneWarm);
  draw_stream(-kPi * 0.5f - phase, -1.0f, kLavender);
}

// 真正的 3D 旋转八面体中央晶体（面法线光照 + 内部流动金光 + 金属棱线）
void DrawCentralCrystal3D(ID2D1Factory* d2d,
                          ID2D1RenderTarget* rt,
                          ID2D1SolidColorBrush* brush,
                          float cx, float cy, float radius,
                          float t, float scale) {
  struct Vec3 {
    float x, y, z;
  };
  const float yaw = t * 0.85f;
  const float pitch = 0.28f + 0.08f * std::sin(t * 0.7f);
  const float cyaw = std::cos(yaw), syaw = std::sin(yaw);
  const float cp = std::cos(pitch), sp = std::sin(pitch);

  // Syzygy 汇合脉冲（当 sin(phase) ≈ 0 且 cos(phase) > 0 时达到顶峰）
  const float pulse = 0.5f + 0.5f * std::cos(t * 1.05f);
  const float syzygy_glow = std::pow(pulse, 4.0f);

  // 轻微上下悬浮漂浮
  const float float_y = cy + std::sin(t * 1.6f) * 2.2f * scale;

  // 晶体后方柔和香槟金 + 淡紫光晕
  DrawRadialGlow(rt, cx, float_y, radius * (2.2f + 0.5f * syzygy_glow),
                 radius * (2.2f + 0.5f * syzygy_glow),
                 WithAlpha(kChampagneWarm, 0.24f + 0.22f * syzygy_glow));
  DrawRadialGlow(rt, cx, float_y, radius * 1.6f, radius * 1.6f,
                 WithAlpha(kLavender, 0.22f));

  const float h_r = radius * 0.88f;
  const float v_r = radius * 1.32f;
  const std::array<Vec3, 6> raw_verts = {{
      {0.0f, -v_r, 0.0f},  // 0: 顶
      {0.0f, +v_r, 0.0f},  // 1: 底
      {+h_r, 0.0f, 0.0f},  // 2: 右
      {0.0f, 0.0f, +h_r},  // 3: 前
      {-h_r, 0.0f, 0.0f},  // 4: 左
      {0.0f, 0.0f, -h_r},  // 5: 后
  }};
  std::array<Vec3, 6> verts{};
  for (size_t i = 0; i < 6; ++i) {
    const Vec3& v = raw_verts[i];
    const float x1 = v.x * cyaw + v.z * syaw;
    const float z1 = -v.x * syaw + v.z * cyaw;
    const float y2 = v.y * cp - z1 * sp;
    const float z2 = v.y * sp + z1 * cp;
    verts[i] = Vec3{cx + x1, float_y + y2, z2};
  }

  // 八个三角面（逆时针外法线）
  constexpr int kFaces[8][3] = {
      {0, 2, 3}, {0, 3, 4}, {0, 4, 5}, {0, 5, 2},
      {1, 3, 2}, {1, 4, 3}, {1, 5, 4}, {1, 2, 5},
  };
  struct FaceDraw {
    int idx;
    float avg_z;
    float ndotl;
    bool front;
  };
  std::array<FaceDraw, 8> order{};
  // 主光源来自左上方
  const Vec3 light{-0.42f, -0.72f, 0.55f};
  for (int i = 0; i < 8; ++i) {
    const Vec3& a = verts[kFaces[i][0]];
    const Vec3& b = verts[kFaces[i][1]];
    const Vec3& c = verts[kFaces[i][2]];
    const Vec3 e1{b.x - a.x, b.y - a.y, b.z - a.z};
    const Vec3 e2{c.x - a.x, c.y - a.y, c.z - a.z};
    const Vec3 n{e1.y * e2.z - e1.z * e2.y,
                 e1.z * e2.x - e1.x * e2.z,
                 e1.x * e2.y - e1.y * e2.x};
    const float nlen = std::max(1e-4f, std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z));
    const float nz = n.z / nlen;
    const float dot = (n.x * light.x + n.y * light.y + n.z * light.z) / nlen;
    order[i] = FaceDraw{i, (a.z + b.z + c.z) / 3.0f, std::clamp(dot, -1.0f, 1.0f), nz > 0.0f};
  }
  // 画家算法：由远及近绘制，半透明晶体能透出内部金光与背面棱线
  std::sort(order.begin(), order.end(),
            [](const FaceDraw& a, const FaceDraw& b) { return a.avg_z < b.avg_z; });

  bool core_drawn = false;
  for (const FaceDraw& fd : order) {
    if (!core_drawn && fd.avg_z >= 0.0f) {
      // 在前后面之间画内部流动的金色核心光球，形成真正的“晶体内部发光”景深！
      const float core_y = float_y + std::sin(t * 2.1f) * radius * 0.14f;
      DrawRadialGlow(rt, cx, core_y, radius * 0.58f, radius * 0.72f,
                     WithAlpha(kChampagneWarm, 0.78f + 0.22f * syzygy_glow));
      core_drawn = true;
    }
    const Vec3& a = verts[kFaces[fd.idx][0]];
    const Vec3& b = verts[kFaces[fd.idx][1]];
    const Vec3& c = verts[kFaces[fd.idx][2]];
    ID2D1PathGeometry* tri = nullptr;
    if (FAILED(d2d->CreatePathGeometry(&tri)) || tri == nullptr) continue;
    ID2D1GeometrySink* sink = nullptr;
    if (SUCCEEDED(tri->Open(&sink)) && sink != nullptr) {
      sink->BeginFigure(D2D1::Point2F(a.x, a.y), D2D1_FIGURE_BEGIN_FILLED);
      const D2D1_POINT_2F pts[2] = {D2D1::Point2F(b.x, b.y), D2D1::Point2F(c.x, c.y)};
      sink->AddLines(pts, 2);
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      sink->Release();

      const float lit = std::clamp(fd.ndotl * 0.55f + 0.45f, 0.0f, 1.0f);
      const float r_c = 0.24f + 0.68f * lit + 0.10f * syzygy_glow;
      const float g_c = 0.28f + 0.62f * lit + 0.08f * syzygy_glow;
      const float b_c = 0.55f + 0.42f * lit;
      const float alpha = fd.front ? (0.44f + 0.26f * lit) : 0.20f;
      brush->SetColor(D2D1::ColorF(std::min(1.0f, r_c), std::min(1.0f, g_c),
                                   std::min(1.0f, b_c), alpha));
      rt->FillGeometry(tri, brush);
      // 晶体刻面金属棱线
      brush->SetColor(WithAlpha(fd.front ? kChampagneWarm : kLavender,
                                fd.front ? (0.58f + 0.30f * lit) : 0.24f));
      rt->DrawGeometry(tri, brush, (fd.front ? 1.05f : 0.65f) * scale);
    }
    tri->Release();
  }
}

}  // namespace

std::vector<OrreryCrystalSlot> CollectOrrerySlots(const suzu::render::DisplayList& dl,
                                                  float dl_ox, float dl_oy,
                                                  float scale) {
  std::vector<OrreryCrystalSlot> slots;
  for (const suzu::render::DrawCommand& cmd : dl.commands) {
    if (cmd.layer == suzu::render::RenderLayer::kHighlight &&
        cmd.kind == suzu::render::DrawOpKind::kFillRoundedRect) {
      OrreryCrystalSlot slot{};
      slot.rect = D2D1::RectF(
          std::round(cmd.rect.left + dl_ox),
          std::round(cmd.rect.top + dl_oy),
          std::round(cmd.rect.right + dl_ox),
          std::round(cmd.rect.bottom + dl_oy));
      slot.selected = cmd.selected;
      slot.lift_px = cmd.selected ? std::round(3.5f * scale) : 0.0f;
      slots.push_back(slot);
    }
  }
  return slots;
}

void DrawOrreryBackLayer(ID2D1Factory* /*d2d*/,
                         ID2D1RenderTarget* rt,
                         ID2D1SolidColorBrush* brush,
                         float w, float h,
                         double elapsed_s, float scale) {
  if (rt == nullptr || brush == nullptr || w <= 0.0f || h <= 0.0f) return;
  const float t = static_cast<float>(elapsed_s);
  const float cx = w * 0.5f;
  const float cy = h * 0.52f;
  const float rx = w * 0.56f;
  const float ry = h * 0.58f;
  const float tilt = -0.14f;

  // 极其克制的深靛蓝星云底晕（不画硬矩形大框，让整个仪器浮在空间里）
  DrawRadialGlow(rt, cx, cy, w * 0.58f, h * 0.72f, D2D1::ColorF(0.05f, 0.07f, 0.16f, 0.72f));
  DrawRadialGlow(rt, cx, cy - h * 0.12f, w * 0.36f, h * 0.45f, WithAlpha(kLavender, 0.16f));

  // 外层淡紫副星环后半段
  DrawOrbitArc(rt, brush, cx, cy, rx * 1.07f, ry * 1.18f, tilt + 0.18f, false,
               1.0f * scale, WithAlpha(kLavender, 0.36f));
  // 主香槟金星环后半段 + 36 道缓慢旋转的天文刻度
  DrawOrbitArc(rt, brush, cx, cy, rx, ry, tilt, false,
               1.35f * scale, WithAlpha(kChampagne, 0.58f));
  DrawOrbitTicks(rt, brush, cx, cy, rx, ry, tilt, t * 0.18f, false, scale);
  // Syzygy 双星流光（后半环）
  DrawSyzygyStreams(rt, brush, cx, cy, rx, ry, tilt, t, false, scale);
}

void DrawOrreryHeaderRail(ID2D1Factory* d2d,
                          ID2D1RenderTarget* rt,
                          ID2D1SolidColorBrush* brush,
                          float w, float header_top, float header_bottom,
                          float scale) {
  if (d2d == nullptr || rt == nullptr || brush == nullptr || header_bottom <= header_top) return;
  const float pad_x = 8.0f * scale;
  const float pad_y = 4.5f * scale;
  const D2D1_RECT_F rail = D2D1::RectF(
      pad_x, std::round(header_top - pad_y),
      w - pad_x, std::round(header_bottom + pad_y));
  const float chamfer = 7.0f * scale;
  if (ID2D1PathGeometry* geo = CreateChamferedCrystal(d2d, rail, chamfer)) {
    brush->SetColor(D2D1::ColorF(0.055f, 0.075f, 0.175f, 0.80f));
    rt->FillGeometry(geo, brush);
    // 顶部细镜面高光线，与下方晶片语言完全统一
    brush->SetColor(WithAlpha(kSilver, 0.24f));
    rt->DrawLine(D2D1::Point2F(rail.left + chamfer, rail.top + 1.0f * scale),
                 D2D1::Point2F(rail.right - chamfer, rail.top + 1.0f * scale),
                 brush, 0.85f * scale);
    brush->SetColor(WithAlpha(kChampagne, 0.42f));
    rt->DrawGeometry(geo, brush, 0.95f * scale);
    geo->Release();
  }
}

void DrawOrreryCrystalCards(ID2D1Factory* d2d,
                            ID2D1RenderTarget* rt,
                            ID2D1SolidColorBrush* brush,
                            const std::vector<OrreryCrystalSlot>& slots,
                            double elapsed_s, float scale) {
  if (d2d == nullptr || rt == nullptr || brush == nullptr || slots.empty()) return;
  const float t = static_cast<float>(elapsed_s);
  int sel_idx = -1;
  for (size_t i = 0; i < slots.size(); ++i) {
    if (slots[i].selected) {
      sel_idx = static_cast<int>(i);
      break;
    }
  }

  for (size_t i = 0; i < slots.size(); ++i) {
    const OrreryCrystalSlot& slot = slots[i];
    const D2D1_RECT_F rc = D2D1::RectF(
        slot.rect.left, slot.rect.top - slot.lift_px,
        slot.rect.right, slot.rect.bottom - slot.lift_px);
    const float cx = (rc.left + rc.right) * 0.5f;
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float rw = rc.right - rc.left;
    const float rh = rc.bottom - rc.top;
    const float chamfer = 6.5f * scale;

    // 1) 选中晶片发出的柔和香槟金背光光晕
    if (slot.selected) {
      const float breath = 0.88f + 0.12f * std::sin(t * 2.2f);
      DrawRadialGlow(rt, cx, cy, rw * 0.72f, rh * 0.95f,
                     WithAlpha(kChampagneWarm, 0.34f * breath));
    }

    // 2) 晶片底部 3D 厚度切面（营造悬浮实体薄片感）
    const float thick = (slot.selected ? 3.2f : 2.2f) * scale;
    const D2D1_RECT_F base_rc = D2D1::RectF(rc.left, rc.top + thick, rc.right, rc.bottom + thick);
    if (ID2D1PathGeometry* base_geo = CreateChamferedCrystal(d2d, base_rc, chamfer)) {
      brush->SetColor(slot.selected
                          ? D2D1::ColorF(0.42f, 0.33f, 0.18f, 0.78f)
                          : D2D1::ColorF(0.03f, 0.04f, 0.10f, 0.78f));
      rt->FillGeometry(base_geo, brush);
      base_geo->Release();
    }

    // 3) 晶质薄片主体（渐变填充 + 切面反光 + 金属镶边）
    if (ID2D1PathGeometry* geo = CreateChamferedCrystal(d2d, rc, chamfer)) {
      D2D1_GRADIENT_STOP stops[2] = {
          {0.0f, slot.selected ? kIndigoLit : kIndigoMid},
          {1.0f, slot.selected ? D2D1::ColorF(0.28f, 0.23f, 0.34f, 0.94f) : kIndigoDeep},
      };
      ID2D1GradientStopCollection* col = nullptr;
      if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &col)) && col != nullptr) {
        ID2D1LinearGradientBrush* grad = nullptr;
        const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props =
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(rc.left, rc.top),
                                                D2D1::Point2F(rc.right, rc.bottom));
        if (SUCCEEDED(rt->CreateLinearGradientBrush(props, col, &grad)) && grad != nullptr) {
          rt->FillGeometry(geo, grad);
          grad->Release();
        }
        col->Release();
      }

      // 选中晶片内部点亮：香槟金内部暖光
      if (slot.selected) {
        DrawRadialGlow(rt, cx, rc.top + rh * 0.35f, rw * 0.52f, rh * 0.70f,
                       WithAlpha(kChampagneWarm, 0.34f));
      }

      // 邻近光照投射：选中晶片的光芒真实照亮左右相邻晶片的内侧切面与边缘！
      if (!slot.selected && sel_idx >= 0) {
        const int dist = static_cast<int>(i) - sel_idx;
        if (dist == -1 || dist == 1) {
          const float spill_x = (dist == 1) ? rc.left : rc.right;
          DrawRadialGlow(rt, spill_x, cy, rw * 0.55f, rh * 0.65f,
                         WithAlpha(kChampagneWarm, 0.24f));
        }
      }

      // 顶部斜切面镜面高光细线
      brush->SetColor(WithAlpha(slot.selected ? kChampagneWarm : kSilver,
                                slot.selected ? 0.65f : 0.28f));
      rt->DrawLine(D2D1::Point2F(rc.left + chamfer, rc.top + 1.0f * scale),
                   D2D1::Point2F(rc.right - chamfer, rc.top + 1.0f * scale),
                   brush, 1.0f * scale);

      // 金属镶边（选中：香槟金亮边；邻近：微暖银金；普通：银紫细边）
      const bool neighbor = (sel_idx >= 0 && std::abs(static_cast<int>(i) - sel_idx) == 1);
      brush->SetColor(slot.selected
                          ? WithAlpha(kChampagneWarm, 0.95f)
                          : (neighbor ? WithAlpha(kChampagne, 0.52f)
                                      : WithAlpha(kSilver, 0.32f)));
      rt->DrawGeometry(geo, brush, (slot.selected ? 1.35f : 0.95f) * scale);
      geo->Release();
    }
  }
}

void DrawOrreryFrontLayer(ID2D1Factory* d2d,
                          ID2D1RenderTarget* rt,
                          ID2D1SolidColorBrush* brush,
                          float w, float h,
                          double elapsed_s, float scale) {
  if (d2d == nullptr || rt == nullptr || brush == nullptr || w <= 0.0f || h <= 0.0f) return;
  const float t = static_cast<float>(elapsed_s);
  const float cx = w * 0.5f;
  const float cy = h * 0.52f;
  const float rx = w * 0.56f;
  const float ry = h * 0.58f;
  const float tilt = -0.14f;

  // 前景星环前半段（真正穿过候选项前方边缘，产生真实前后遮挡关系，同时保持文字清晰可读）
  DrawOrbitArc(rt, brush, cx, cy, rx, ry, tilt, true,
               1.15f * scale, WithAlpha(kChampagne, 0.36f));
  DrawOrbitTicks(rt, brush, cx, cy, rx, ry, tilt, t * 0.18f, true, scale);
  DrawSyzygyStreams(rt, brush, cx, cy, rx, ry, tilt, t, true, scale);

  // 中央悬浮 3D 旋转八面体晶体（悬于顶边中轴，与星环顶部汇合点呼应）
  const float crystal_r = 12.5f * scale;
  DrawCentralCrystal3D(d2d, rt, brush, cx, -4.0f * scale, crystal_r, t, scale);
}

}  // namespace suzu::win::tip
