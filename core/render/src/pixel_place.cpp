#include "pixel_place.h"

#include <algorithm>
#include <cmath>

namespace suzu::render {
namespace {

// 圆的投影范围之外再留一格，容得下描边和光晕量化后的边
constexpr int kSpare = 1;

int Cells(float px, int cell) { return static_cast<int>(std::floor(px / static_cast<float>(cell) + 0.5f)); }

}  // namespace

std::vector<PixelJoint> PixelJoints(const std::vector<PixelTube>& tubes) {
  std::vector<PixelJoint> out;
  int last = -1;
  for (size_t i = 0; i < tubes.size(); ++i) {
    if (tubes[i].header) continue;
    if (last >= 0 && tubes[static_cast<size_t>(last)].row == tubes[i].row) {
      const PixelTube& a = tubes[static_cast<size_t>(last)];
      out.push_back({last, static_cast<int>(i), a.row, a.candidate >= 0 && tubes[i].candidate >= 0});
    }
    last = static_cast<int>(i);
  }
  return out;
}

int PixelRows(const std::vector<PixelTube>& tubes) {
  int n = 0;
  for (const PixelTube& t : tubes) {
    if (!t.header && t.candidate >= 0) n = std::max(n, t.row + 1);
  }
  return n;
}

int PixelItems(const std::vector<PixelTube>& tubes) {
  return static_cast<int>(std::count_if(tubes.begin(), tubes.end(), [](const PixelTube& t) { return t.candidate >= 0; }));
}

bool PlacePixel(const std::vector<PixelTube>& tubes, const PixelPoint& p, int row, int joint, float& x, float& y) {
  const int rows = PixelRows(tubes);
  if (!p.own) row = p.row < 0 ? rows + p.row : p.row;
  if (row < 0 || row >= rows) return false;
  std::vector<const PixelTube*> line;
  const PixelTube* end = nullptr;
  for (const PixelTube& t : tubes) {
    if (t.header || t.row != row) continue;
    if (t.candidate >= 0) line.push_back(&t);
    end = &t;
  }
  if (line.empty()) return false;
  const int n = static_cast<int>(line.size());
  const PixelTube* at = line.front();
  switch (p.x) {
    case PixelPoint::X::kFirst: x = static_cast<float>(at->x); break;
    case PixelPoint::X::kLast: at = line.back(); x = static_cast<float>(at->x + at->w); break;
    case PixelPoint::X::kEnd: at = end; x = static_cast<float>(at->x + at->w); break;
    case PixelPoint::X::kCell: {
      const int i = p.index < 0 ? n + p.index : p.index;
      if (i < 0 || i >= n) return false;
      at = line[static_cast<size_t>(i)];
      x = static_cast<float>(at->x) + std::round(static_cast<float>(at->w) * p.u);
      break;
    }
    case PixelPoint::X::kGap: {
      const PixelTube* next = nullptr;
      if (joint >= 0 && p.index >= 1000) {
        const PixelJoint j = PixelJoints(tubes)[static_cast<size_t>(joint)];
        at = &tubes[static_cast<size_t>(j.left)], next = &tubes[static_cast<size_t>(j.right)];
      } else {
        const int i = p.index < 0 ? n - 1 + p.index : p.index;
        if (i < 0 || i >= n - 1) return false;
        at = line[static_cast<size_t>(i)], next = line[static_cast<size_t>(i) + 1];
      }
      x = std::floor(static_cast<float>(at->x + at->w + next->x - 1) * 0.5f);
      break;
    }
  }
  y = static_cast<float>(at->y + (p.y == PixelPoint::Y::kOver ? -at->r : p.y == PixelPoint::Y::kUnder ? at->r : 0));
  x += p.dx;
  y += p.dy;
  return true;
}

std::shared_ptr<PixelFrame> BuildPixelFrame(const DisplayList& list, std::shared_ptr<const PixelTheme> theme, float s, double elapsed_s) {
  auto f = std::make_shared<PixelFrame>();
  f->cell = std::max(1, static_cast<int>(std::lround(theme->cell * s)));
  f->time = elapsed_s * theme->speed;
  f->theme = std::move(theme);
  const int c = f->cell;
  const float unit = static_cast<float>(c);
  auto tube = [&](const RectF& r) {
    PixelTube t;
    t.x = Cells(r.left, c);
    t.w = std::max(6, Cells(r.right, c) - t.x);
    t.y = static_cast<int>(std::floor((r.top + r.bottom) * 0.5f / unit));
    t.r = std::clamp(static_cast<int>(std::lround((r.Height() / unit - 1.0f) * 0.5f)), 4, 32);
    return t;
  };

  RectF pick{}, pager{};
  bool picked = false, paged = false;
  uint64_t hash = 1469598103934665603ull;
  for (const char ch : list.text_pool) hash = (hash ^ static_cast<uint8_t>(ch)) * 1099511628211ull;
  f->content = hash;
  for (const DrawCommand& d : list.commands) {
    if (d.kind == DrawOpKind::kFillRoundedRect && d.layer == RenderLayer::kHighlight && d.selected) pick = d.rect, picked = true;
    if (d.kind == DrawOpKind::kDrawText && d.text_role == TextRole::kPager) {
      pager = paged ? RectF{std::min(pager.left, d.rect.left), std::min(pager.top, d.rect.top), std::max(pager.right, d.rect.right),
                            std::max(pager.bottom, d.rect.bottom)}
                    : d.rect;
      paged = true;
    }
  }
  if (list.cells.empty()) {
    // 提示框：单独一节灌满的容器
    if (picked) {
      PixelTube t = tube(pick);
      t.selected = true;
      f->tubes.push_back(t);
    }
  } else {
    const bool clipped = list.viewport.right > list.viewport.left;
    int row = 0;
    for (size_t i = 0; i < list.cells.size(); ++i) {
      RectF r = list.cells[i];
      if (clipped) {
        r.left = std::max(r.left, list.viewport.left);
        r.right = std::min(r.right, list.viewport.right);
        if (r.right - r.left < 6.0f * unit) continue;  // 滚到外面，或只剩一条边
      }
      PixelTube t = tube(r);
      t.candidate = static_cast<int>(i);
      const float mid = (list.cells[i].left + list.cells[i].right) * 0.5f, line = (r.top + r.bottom) * 0.5f;
      t.selected = picked && mid >= pick.left - unit && mid <= pick.right + unit && line >= pick.top && line <= pick.bottom;
      if (picked && !t.selected && clipped) t.selected = pick.left < r.right - unit && pick.right > r.left + unit && line >= pick.top && line <= pick.bottom;
      if (!f->tubes.empty() && std::abs(f->tubes.back().y - t.y) > 1) ++row;
      t.row = row;
      f->tubes.push_back(t);
    }
    // 翻页箭头装进单独一节；另起一行的箭头不接管路
    if (paged && !f->tubes.empty()) {
      const PixelTube last = f->tubes.back();
      const float pad = 5.0f * unit;
      PixelTube t = tube(RectF{pager.left - pad, pager.top, pager.right + pad, pager.bottom});
      if (std::abs(t.y - last.y) <= last.r) {
        t.y = last.y, t.r = last.r, t.row = last.row;
        t.x = std::max(t.x, last.x + last.w + 1);
        f->tubes.push_back(t);
      }
    }
  }
  if (list.header.bottom > list.header.top && !f->tubes.empty()) {
    const float pad = 5.0f * unit;
    PixelTube t = tube(RectF{list.header.left - pad, list.header.top - 3.0f * s, list.header.right + pad, list.header.bottom + 3.0f * s});
    t.header = true;
    f->tubes.push_back(t);
  }

  f->x0 = f->y0 = 1 << 20;
  f->x1 = f->y1 = -(1 << 20);
  const float cell = static_cast<float>(f->cell), far = 1e9f;
  f->solid = RectF{far, far, -far, -far};
  auto solid = [&](float l, float t, float r, float b) {
    f->solid = RectF{std::min(f->solid.left, l * cell), std::min(f->solid.top, t * cell), std::max(f->solid.right, r * cell), std::max(f->solid.bottom, b * cell)};
  };
  auto include = [&](float l, float t, float r, float b) {
    f->x0 = std::min(f->x0, static_cast<int>(std::floor(l)) - kSpare);
    f->y0 = std::min(f->y0, static_cast<int>(std::floor(t)) - kSpare);
    f->x1 = std::max(f->x1, static_cast<int>(std::ceil(r)) + 1 + kSpare);
    f->y1 = std::max(f->y1, static_cast<int>(std::ceil(b)) + 1 + kSpare);
  };
  const float glow = f->theme->halo_opacity > 0.0f ? 14.0f : 0.0f;
  for (const PixelTube& t : f->tubes) {
    include(static_cast<float>(t.x) - 6.0f, static_cast<float>(t.y - t.r) - glow, static_cast<float>(t.x + t.w) + 6.0f,
            static_cast<float>(t.y + t.r) + glow);
    solid(static_cast<float>(t.x), static_cast<float>(t.y - t.r), static_cast<float>(t.x + t.w), static_cast<float>(t.y + t.r + 1));
  }
  for (const PixelPart& p : f->theme->parts) {
    EachPixelPart(f->tubes, p, [&](int row, int joint) {
      for (const PixelPoint& q : p.points) {
        float x = 0.0f, y = 0.0f;
        if (!PlacePixel(f->tubes, q, row, joint, x, y)) return;
        float rx = p.radius + 1.0f, ry = rx;
        if (p.kind == PixelPart::Kind::kLight) rx = ry = p.halo * 0.95f;
        if (p.kind == PixelPart::Kind::kSprite) {
          const float w = static_cast<float>(p.rows[0].size()), h = static_cast<float>(p.rows.size());
          include(x - w * 0.5f, y, x + w * 0.5f, y + h);
          solid(x - w * 0.5f, y, x + w * 0.5f, y + h);
          continue;
        }
        include(x - rx, y - ry, x + rx, y + ry);
        if (p.kind != PixelPart::Kind::kLight) solid(x - rx, y - ry, x + rx, y + ry);
      }
    });
  }
  return f->tubes.empty() ? nullptr : f;
}

}  // namespace suzu::render
