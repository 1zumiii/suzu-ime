#include "mesh_tracer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "simd4.h"

namespace suzu::render {
namespace {

constexpr int32_t kNone = std::numeric_limits<int32_t>::min();
constexpr size_t kLeaf = 4;
constexpr int kBins = 12, kDeep = 24, kStack = 160;
constexpr float kFar = 1e30f;
constexpr size_t kFewFaces = 320;
constexpr float kWhole = 0.85f;  // 穿过去的线里有这么多一进一出成对，就当作实心

struct Bounds {
  float lo[3] = {kFar, kFar, kFar}, hi[3] = {-kFar, -kFar, -kFar};
  void Add(const Vec3& p) noexcept {
    const float v[3] = {p.x, p.y, p.z};
    for (int i = 0; i < 3; ++i) lo[i] = std::min(lo[i], v[i]), hi[i] = std::max(hi[i], v[i]);
  }
  void Add(const Bounds& b) noexcept {
    for (int i = 0; i < 3; ++i) lo[i] = std::min(lo[i], b.lo[i]), hi[i] = std::max(hi[i], b.hi[i]);
  }
  float Area() const noexcept {
    const float x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2];
    return x < 0.0f ? 0.0f : x * y + y * z + z * x;
  }
};

// 建树时的一个三角形
struct Item {
  Bounds box;
  float mid[3];
  int32_t tri;
};
struct Range {
  size_t from, to;
  Bounds box;
};

Bounds BoxOf(const std::vector<Item>& items, size_t from, size_t to) noexcept {
  Bounds b;
  for (size_t i = from; i < to; ++i) b.Add(items[i].box);
  return b;
}

// 把一段分成两半。分不出好坏，或已经太深时从中间分
size_t Split(std::vector<Item>& items, const Range& r, bool even) {
  Bounds mid;
  for (size_t i = r.from; i < r.to; ++i) mid.Add(Vec3{items[i].mid[0], items[i].mid[1], items[i].mid[2]});
  int axis = 0;
  for (int i = 1; i < 3; ++i) if (mid.hi[i] - mid.lo[i] > mid.hi[axis] - mid.lo[axis]) axis = i;
  const float lo = mid.lo[axis], span = mid.hi[axis] - lo;
  const auto begin = items.begin() + static_cast<std::ptrdiff_t>(r.from), end = items.begin() + static_cast<std::ptrdiff_t>(r.to);
  if (!even && span > 1e-9f) {
    const auto bin = [&](const Item& t) { return std::min(kBins - 1, static_cast<int>((t.mid[axis] - lo) / span * static_cast<float>(kBins))); };
    Bounds box[kBins];
    size_t count[kBins] = {};
    for (auto i = begin; i != end; ++i) box[bin(*i)].Add(i->box), ++count[bin(*i)];
    float right[kBins] = {};
    Bounds sum;
    size_t n = 0;
    for (int i = kBins - 1; i > 0; --i) sum.Add(box[i]), n += count[i], right[i] = sum.Area() * static_cast<float>(n);
    sum = Bounds{}, n = 0;
    int best = 0;
    float least = kFar;
    for (int i = 1; i < kBins; ++i) {
      sum.Add(box[i - 1]), n += count[i - 1];
      const float cost = sum.Area() * static_cast<float>(n) + right[i];
      if (n > 0 && n < r.to - r.from && cost < least) least = cost, best = i;
    }
    if (best > 0) {
      const auto at = std::stable_partition(begin, end, [&](const Item& t) { return bin(t) < best; });
      return static_cast<size_t>(at - items.begin());
    }
  }
  std::stable_sort(begin, end, [&](const Item& a, const Item& b) { return a.mid[axis] < b.mid[axis]; });
  return (r.from + r.to) / 2;
}

// 一条线依次穿过一组面，是不是一进一出成对。from_front 记着先碰到的是正面还是反面
bool Pairs(std::vector<std::pair<float, int>>& hits, bool& from_front) {
  std::sort(hits.begin(), hits.end());
  int depth = 0;
  from_front = hits.front().second > 0;
  const int sign = from_front ? 1 : -1;
  for (const auto& h : hits) {
    depth += h.second * sign;
    if (depth < 0) return false;
  }
  return depth == 0;
}

}  // namespace

std::shared_ptr<const MeshTracer> MeshTracer::Build(const Mesh& mesh, bool shells) {
  auto out = std::make_shared<MeshTracer>();
  const size_t n = mesh.indices.size() / 3;
  out->face_.assign(n, 0);
  out->part_.assign(n, 0);
  for (size_t p = 0; p < mesh.parts.size(); ++p) {
    const size_t from = mesh.parts[p].first_index / 3, to = std::min(n, from + mesh.parts[p].index_count / 3);
    for (size_t t = from; t < to; ++t) out->part_[t] = static_cast<uint16_t>(p);
  }
  if (shells) out->Inspect(mesh);

  std::vector<Item> items;
  for (size_t t = 0; t < n; ++t) {
    const Vec3 &a = mesh.positions[mesh.indices[t * 3]], &b = mesh.positions[mesh.indices[t * 3 + 1]], &c = mesh.positions[mesh.indices[t * 3 + 2]];
    const Vec3 flat = Cross(b - a, c - a);
    if (!(Dot(flat, flat) > 0.0f)) continue;
    Item i{};
    i.box.Add(a), i.box.Add(b), i.box.Add(c), i.tri = static_cast<int32_t>(t);
    for (int k = 0; k < 3; ++k) i.mid[k] = (i.box.lo[k] + i.box.hi[k]) * 0.5f;
    items.push_back(i);
  }
  const auto leaf = [&](size_t from, size_t to) {
    Leaf l{};
    l.tri.fill(-1);
    for (size_t i = from; i < to; ++i) l.tri[i - from] = items[i].tri;
    out->leaves_.push_back(l);
    return ~static_cast<int32_t>(out->leaves_.size() - 1);
  };
  // 子节点总排在父节点后面，更新大小时倒着走一遍即可
  struct Task { Range range; int depth; int32_t node; int slot; };
  std::vector<Task> todo{Task{Range{0, items.size(), BoxOf(items, 0, items.size())}, 0, -1, 0}};
  for (size_t at = 0; at < todo.size(); ++at) {
    const Task task = todo[at];
    std::vector<Range> parts{task.range};
    while (parts.size() < 4) {
      size_t pick = parts.size();
      for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].to - parts[i].from > kLeaf && (pick == parts.size() || parts[i].box.Area() > parts[pick].box.Area())) pick = i;
      }
      if (pick == parts.size()) break;
      const Range r = parts[pick];
      const size_t mid = Split(items, r, task.depth > kDeep);
      parts[pick] = Range{r.from, mid, BoxOf(items, r.from, mid)};
      parts.push_back(Range{mid, r.to, BoxOf(items, mid, r.to)});
    }
    const int32_t self = static_cast<int32_t>(out->nodes_.size());
    Node node{};
    node.child.fill(kNone);
    out->nodes_.push_back(node);
    if (task.node >= 0) out->nodes_[static_cast<size_t>(task.node)].child[static_cast<size_t>(task.slot)] = self;
    for (size_t i = 0; i < parts.size(); ++i) {
      const Range& r = parts[i];
      if (r.to == r.from) continue;
      if (r.to - r.from <= kLeaf) out->nodes_[static_cast<size_t>(self)].child[i] = leaf(r.from, r.to);
      else todo.push_back(Task{r, task.depth + 1, self, static_cast<int>(i)});
    }
  }
  out->Fill(mesh);
  if (!out->convex_ || items.size() > kFewFaces) return out;
  for (size_t i = 0; i < items.size(); ++i) {
    if (i % 4 == 0) {
      Planes none{};
      none.tri.fill(-1);
      out->planes_.push_back(none);
    }
    Planes& to = out->planes_.back();
    const size_t t = static_cast<size_t>(items[i].tri), lane = i % 4;
    const Vec3 &a = mesh.positions[mesh.indices[t * 3]], flat = Cross(mesh.positions[mesh.indices[t * 3 + 1]] - a, mesh.positions[mesh.indices[t * 3 + 2]] - a);
    const float unit = (out->Flipped(items[i].tri) ? -1.0f : 1.0f) / std::sqrt(Dot(flat, flat));
    to.x[lane] = flat.x * unit, to.y[lane] = flat.y * unit, to.z[lane] = flat.z * unit, to.at[lane] = Dot(flat, a) * unit, to.tri[lane] = items[i].tri;
  }
  return out;
}

bool MeshTracer::Exit(const Vec3& o, const Vec3& d, Hit& out) const noexcept {
  const F4 ox = o.x, oy = o.y, oz = o.z, dx = d.x, dy = d.y, dz = d.z;
  float best = kFar;
  out.tri = -1;
  for (const Planes& p : planes_) {
    const F4 x = F4::Load(p.x.data()), y = F4::Load(p.y.data()), z = F4::Load(p.z.data());
    const F4 along = x * dx + y * dy + z * dz;
    const F4 t = SelectGt(along, 1e-6f, (F4::Load(p.at.data()) - x * ox - y * oy - z * oz) / Max(along, 1e-6f), kFar);
    if (!AnyGt(best, t)) continue;
    float ts[4];
    t.Store(ts);
    for (size_t i = 0; i < 4; ++i) if (ts[i] < best) best = ts[i], out.tri = p.tri[i];
  }
  out.t = std::max(0.0f, best), out.u = out.v = -1.0f;
  return out.tri >= 0;
}

std::shared_ptr<const MeshTracer> MeshTracer::Moved(const Mesh& mesh) const {
  if (mesh.indices.size() / 3 != face_.size()) return Build(mesh);
  auto out = std::make_shared<MeshTracer>(*this);
  out->convex_ = false, out->planes_.clear();
  out->Fill(mesh);
  return out;
}

// 按顶点现在的位置填好叶子和每一层的包围盒
void MeshTracer::Fill(const Mesh& mesh) {
  std::vector<Bounds> box(leaves_.size()), whole(nodes_.size());
  const auto put = [](std::array<std::array<float, 4>, 3>& to, size_t i, const Vec3& v) { to[0][i] = v.x, to[1][i] = v.y, to[2][i] = v.z; };
  for (size_t l = 0; l < leaves_.size(); ++l) {
    Leaf& leaf = leaves_[l];
    for (size_t i = 0; i < 4; ++i) {
      if (leaf.tri[i] < 0) {
        put(leaf.a, i, Vec3{}), put(leaf.e1, i, Vec3{}), put(leaf.e2, i, Vec3{});
        continue;
      }
      const size_t at = static_cast<size_t>(leaf.tri[i]) * 3;
      const Vec3 &a = mesh.positions[mesh.indices[at]], &b = mesh.positions[mesh.indices[at + 1]], &c = mesh.positions[mesh.indices[at + 2]];
      put(leaf.a, i, a), put(leaf.e1, i, b - a), put(leaf.e2, i, c - a);
      box[l].Add(a), box[l].Add(b), box[l].Add(c);
    }
  }
  for (size_t n = nodes_.size(); n-- > 0;) {
    Node& node = nodes_[n];
    for (size_t i = 0; i < 4; ++i) {
      const int32_t c = node.child[i];
      const Bounds b = c == kNone ? Bounds{} : c < 0 ? box[static_cast<size_t>(~c)] : whole[static_cast<size_t>(c)];
      // 略放大一点，擦着面走的光线不会因为舍入漏过去
      for (size_t k = 0; k < 3; ++k) node.lo[k][i] = c == kNone ? kFar : b.lo[k] - 1e-5f, node.hi[k][i] = c == kNone ? -kFar : b.hi[k] + 1e-5f;
      if (c != kNone) whole[n].Add(b);
    }
  }
}

bool MeshTracer::Closest(const Vec3& o, const Vec3& d, int skip, Hit& out) const noexcept {
  const auto inverse = [](float v) { return std::fabs(v) > 1e-12f ? 1.0f / v : v < 0.0f ? -1e12f : 1e12f; };
  const F4 ix = inverse(d.x), iy = inverse(d.y), iz = inverse(d.z), ox = o.x, oy = o.y, oz = o.z, dx = d.x, dy = d.y, dz = d.z;
  struct Entry { int32_t at; float t; };
  Entry stack[kStack];
  int top = 0;
  float best = kFar;
  out.tri = -1;
  if (nodes_.empty()) return false;
  stack[top++] = Entry{0, 0.0f};
  while (top > 0) {
    const Entry e = stack[--top];
    if (e.t > best) continue;
    if (e.at >= 0) {
      const Node& n = nodes_[static_cast<size_t>(e.at)];
      const F4 x0 = (F4::Load(n.lo[0].data()) - ox) * ix, x1 = (F4::Load(n.hi[0].data()) - ox) * ix;
      const F4 y0 = (F4::Load(n.lo[1].data()) - oy) * iy, y1 = (F4::Load(n.hi[1].data()) - oy) * iy;
      const F4 z0 = (F4::Load(n.lo[2].data()) - oz) * iz, z1 = (F4::Load(n.hi[2].data()) - oz) * iz;
      const F4 in = Max(Max(Min(x0, x1), Min(y0, y1)), Max(Min(z0, z1), 0.0f));
      const F4 past = Min(Min(Max(x0, x1), Max(y0, y1)), Min(Max(z0, z1), best));
      float t[4];
      SelectGt(in, past, kFar, in).Store(t);
      Entry found[4];
      int count = 0;
      for (size_t i = 0; i < 4; ++i) {
        if (n.child[i] == kNone || t[i] >= kFar) continue;
        int at = count++;
        for (; at > 0 && found[at - 1].t < t[i]; --at) found[at] = found[at - 1];
        found[at] = Entry{n.child[i], t[i]};
      }
      for (int i = 0; i < count && top < kStack; ++i) stack[top++] = found[i];  // 近的留在最上面
      continue;
    }
    const Leaf& l = leaves_[static_cast<size_t>(~e.at)];
    const F4 e1x = F4::Load(l.e1[0].data()), e1y = F4::Load(l.e1[1].data()), e1z = F4::Load(l.e1[2].data());
    const F4 e2x = F4::Load(l.e2[0].data()), e2y = F4::Load(l.e2[1].data()), e2z = F4::Load(l.e2[2].data());
    const F4 px = dy * e2z - dz * e2y, py = dz * e2x - dx * e2z, pz = dx * e2y - dy * e2x;
    const F4 det = e1x * px + e1y * py + e1z * pz;
    const F4 inv = F4(1.0f) / SelectGt(Abs(det), 1e-14f, det, kFar);
    const F4 sx = ox - F4::Load(l.a[0].data()), sy = oy - F4::Load(l.a[1].data()), sz = oz - F4::Load(l.a[2].data());
    const F4 u = (sx * px + sy * py + sz * pz) * inv;
    const F4 qx = sy * e1z - sz * e1y, qy = sz * e1x - sx * e1z, qz = sx * e1y - sy * e1x;
    const F4 v = (dx * qx + dy * qy + dz * qz) * inv;
    const F4 t = (e2x * qx + e2y * qy + e2z * qz) * inv;
    // 三个重心坐标都不小于 0，t 在前方；退化的面 t 恰为 0，不会选中
    const F4 inside = Min(Min(u, v), F4(1.0f) - u - v) + 1e-6f;
    const F4 hit = SelectGt(inside, 0.0f, SelectGt(t, 1e-6f, t, kFar), kFar);
    if (!AnyGt(best, hit)) continue;
    float ts[4], us[4], vs[4];
    hit.Store(ts), u.Store(us), v.Store(vs);
    for (size_t i = 0; i < 4; ++i) {
      if (ts[i] < best && l.tri[i] >= 0 && l.tri[i] != skip) best = ts[i], out = Hit{ts[i], us[i], vs[i], l.tri[i]};
    }
  }
  return out.tri >= 0;
}

float MeshTracer::Pass(const Vec3& o, const Vec3& d, const std::vector<float>& pass, int32_t& last) const noexcept {
  const auto inverse = [](float v) { return std::fabs(v) > 1e-12f ? 1.0f / v : v < 0.0f ? -1e12f : 1e12f; };
  const F4 ix = inverse(d.x), iy = inverse(d.y), iz = inverse(d.z), ox = o.x, oy = o.y, oz = o.z, dx = d.x, dy = d.y, dz = d.z;
  int32_t stack[kStack];
  int top = 0;
  float left = 1.0f;
  if (nodes_.empty()) return left;
  stack[top++] = 0;
  if (last >= 0 && static_cast<size_t>(last) < leaves_.size()) stack[top++] = ~last;
  while (top > 0) {
    const int32_t at = stack[--top];
    if (at >= 0) {
      const Node& n = nodes_[static_cast<size_t>(at)];
      const F4 x0 = (F4::Load(n.lo[0].data()) - ox) * ix, x1 = (F4::Load(n.hi[0].data()) - ox) * ix;
      const F4 y0 = (F4::Load(n.lo[1].data()) - oy) * iy, y1 = (F4::Load(n.hi[1].data()) - oy) * iy;
      const F4 z0 = (F4::Load(n.lo[2].data()) - oz) * iz, z1 = (F4::Load(n.hi[2].data()) - oz) * iz;
      const F4 in = Max(Max(Min(x0, x1), Min(y0, y1)), Max(Min(z0, z1), 0.0f));
      const F4 past = Min(Min(Max(x0, x1), Max(y0, y1)), Min(Max(z0, z1), 1.0f));
      float miss[4];
      SelectGt(in, past, 1.0f, 0.0f).Store(miss);
      for (size_t i = 0; i < 4; ++i) if (miss[i] == 0.0f && n.child[i] != kNone && top < kStack) stack[top++] = n.child[i];
      continue;
    }
    const Leaf& l = leaves_[static_cast<size_t>(~at)];
    const F4 e1x = F4::Load(l.e1[0].data()), e1y = F4::Load(l.e1[1].data()), e1z = F4::Load(l.e1[2].data());
    const F4 e2x = F4::Load(l.e2[0].data()), e2y = F4::Load(l.e2[1].data()), e2z = F4::Load(l.e2[2].data());
    const F4 px = dy * e2z - dz * e2y, py = dz * e2x - dx * e2z, pz = dx * e2y - dy * e2x;
    const F4 det = e1x * px + e1y * py + e1z * pz;
    const F4 inv = F4(1.0f) / SelectGt(Abs(det), 1e-14f, det, kFar);
    const F4 sx = ox - F4::Load(l.a[0].data()), sy = oy - F4::Load(l.a[1].data()), sz = oz - F4::Load(l.a[2].data());
    const F4 u = (sx * px + sy * py + sz * pz) * inv;
    const F4 qx = sy * e1z - sz * e1y, qy = sz * e1x - sx * e1z, qz = sx * e1y - sy * e1x;
    const F4 v = (dx * qx + dy * qy + dz * qz) * inv, t = (e2x * qx + e2y * qy + e2z * qz) * inv;
    const F4 hit = Min(Min(Min(u, v), F4(1.0f) - u - v) + 1e-6f, Min(t - 1e-5f, F4(1.0f) - t));
    if (!AnyGt(hit, 0.0f)) continue;
    float hits[4];
    hit.Store(hits);
    for (size_t i = 0; i < 4; ++i) if (hits[i] > 0.0f && l.tri[i] >= 0) left = std::min(left, pass[part_[static_cast<size_t>(l.tri[i])]]);
    if (left <= 0.0f) return last = ~at, 0.0f;
  }
  return left;
}

// 查清每个面是不是围成了实心、正面朝哪边。先按共用的边把面连成片，朝向理顺；
// 每条边都恰好有两个面的片是封闭的，其余的用几条线穿过去试：面之间有细缝、差一个盖子的仍算实心
void MeshTracer::Inspect(const Mesh& mesh) {
  const size_t n = face_.size();
  std::vector<std::array<int32_t, 3>> key(mesh.positions.size());
  std::vector<uint32_t> order(mesh.positions.size()), weld(mesh.positions.size());
  for (size_t i = 0; i < key.size(); ++i) {
    const auto grid = [](float v) { return static_cast<int32_t>(std::lround(std::clamp(v, -1000.0f, 1000.0f) * 65536.0f)); };
    key[i] = {grid(mesh.positions[i].x), grid(mesh.positions[i].y), grid(mesh.positions[i].z)}, order[i] = static_cast<uint32_t>(i);
  }
  std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return key[a] != key[b] ? key[a] < key[b] : a < b; });
  for (size_t i = 0; i < order.size(); ++i) weld[order[i]] = i > 0 && key[order[i]] == key[order[i - 1]] ? weld[order[i - 1]] : order[i];

  struct Edge { uint32_t a, b; int32_t tri; bool along; };
  std::vector<Edge> edges;
  const auto corner = [&](size_t t, size_t i) -> const Vec3& { return mesh.positions[mesh.indices[t * 3 + i]]; };
  for (size_t t = 0; t < n; ++t) {
    const uint32_t v[3] = {weld[mesh.indices[t * 3]], weld[mesh.indices[t * 3 + 1]], weld[mesh.indices[t * 3 + 2]]};
    if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0]) continue;
    for (int i = 0; i < 3; ++i) {
      const uint32_t a = v[i], b = v[(i + 1) % 3];
      edges.push_back(Edge{std::min(a, b), std::max(a, b), static_cast<int32_t>(t), a < b});
    }
  }
  std::sort(edges.begin(), edges.end(), [](const Edge& x, const Edge& y) { return x.a != y.a ? x.a < y.a : x.b != y.b ? x.b < y.b : x.tri < y.tri; });

  struct Link { int32_t to; bool same; };  // same：两个面的顶点顺序一致
  std::vector<std::vector<Link>> links(n);
  std::vector<char> torn(n, 0);
  for (size_t i = 0, j = 0; i < edges.size(); i = j) {
    int turn = 0;
    for (j = i; j < edges.size() && edges[j].a == edges[i].a && edges[j].b == edges[i].b; ++j) turn += edges[j].along ? 1 : -1;
    for (size_t k = i + 1; k < j; ++k) {
      const bool same = edges[k].along != edges[i].along;
      links[static_cast<size_t>(edges[i].tri)].push_back(Link{edges[k].tri, j - i == 2 ? same : true});
      links[static_cast<size_t>(edges[k].tri)].push_back(Link{edges[i].tri, j - i == 2 ? same : true});
    }
    if (j - i != 2 && turn != 0) {
      for (size_t k = i; k < j; ++k) torn[static_cast<size_t>(edges[k].tri)] = 1;
    }
  }

  struct Shell {
    std::vector<int32_t> faces;
    bool closed = true;
    double volume = 0.0;
    Bounds box;
  };
  std::vector<Shell> shells;
  std::vector<int8_t> way(n, 0);  // 0 为还没走到，-1 为要反过来
  for (size_t t = 0; t < n; ++t) {
    if (way[t] != 0 || links[t].empty()) continue;
    Shell s;
    s.faces.push_back(static_cast<int32_t>(t)), way[t] = 1;
    for (size_t i = 0; i < s.faces.size(); ++i) {
      const size_t f = static_cast<size_t>(s.faces[i]);
      s.closed = s.closed && torn[f] == 0;
      for (const Link& l : links[f]) {
        const int8_t want = static_cast<int8_t>(l.same ? way[f] : -way[f]);
        int8_t& to = way[static_cast<size_t>(l.to)];
        if (to == 0) to = want, s.faces.push_back(l.to);
        else if (to != want) s.closed = false;  // 像莫比乌斯带，分不出里外
      }
      const Vec3 &a = corner(f, 0), &b = corner(f, 1), &c = corner(f, 2);
      s.volume += static_cast<double>(way[f]) * static_cast<double>(Dot(a, Cross(b, c)));
      s.box.Add(a), s.box.Add(b), s.box.Add(c);
    }
    shells.push_back(std::move(s));
  }

  // 一条线与一组面的交点，正面为 1，反面为 -1
  std::vector<std::pair<float, int>> hits;
  const auto pierce = [&](const std::vector<int32_t>& faces, const Vec3& o, const Vec3& d) {
    hits.clear();
    for (const int32_t f : faces) {
      const Vec3 &a = corner(static_cast<size_t>(f), 0), e1 = corner(static_cast<size_t>(f), 1) - a, e2 = corner(static_cast<size_t>(f), 2) - a;
      const Vec3 p = Cross(d, e2), s = o - a, q = Cross(s, e1);
      const float det = Dot(e1, p);
      if (std::fabs(det) < 1e-12f) continue;
      const float u = Dot(s, p) / det, v = Dot(d, q) / det;
      if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f) hits.emplace_back(Dot(e2, q) / det, (det > 0.0f ? 1 : -1) * way[static_cast<size_t>(f)]);
    }
  };
  const auto inside = [&](const Shell& in, const Vec3& p) {
    pierce(in.faces, p, Vec3{0.3713f, 0.8017f, 0.4683f});
    int sum = 0;
    for (const auto& h : hits) sum += h.first > 0.0f ? h.second : 0;
    return sum != 0;
  };
  int solids = 0;
  const auto solid = [&](const Shell& s) {
    nested_ = ++solids > 1;
    for (const int32_t f : s.faces) face_[static_cast<size_t>(f)] = static_cast<uint8_t>(1 | (way[static_cast<size_t>(f)] < 0 ? 2 : 0));
  };

  // 大的在前。最大的一片朝外，其余的跟着它翻；翻完仍朝里的，在别的里面就是空腔，不在就是单独画反了
  std::stable_sort(shells.begin(), shells.end(), [](const Shell& a, const Shell& b) { return std::fabs(a.volume) > std::fabs(b.volume); });
  const auto turn_over = [&](Shell& s) {
    for (const int32_t f : s.faces) way[static_cast<size_t>(f)] = static_cast<int8_t>(-way[static_cast<size_t>(f)]);
    s.volume = -s.volume;
  };
  // 各片的起始朝向取自第一个面在文件里的顺序，所以整份文件画反时所有片的符号一起反
  bool first = true, reversed = false;
  for (size_t i = 0; i < shells.size(); ++i) {
    Shell& s = shells[i];
    if (!s.closed) continue;
    if (first) reversed = s.volume < 0.0, first = false;
    if (reversed) turn_over(s);
    if (s.volume < 0.0) {
      const Vec3& p = corner(static_cast<size_t>(s.faces.front()), 0);
      bool held = false;
      for (size_t j = 0; j < i && !held; ++j) {
        const Bounds& b = shells[j].box;
        const float v[3] = {p.x, p.y, p.z};
        bool in = shells[j].closed;
        for (int k = 0; k < 3; ++k) in = in && v[k] > b.lo[k] && v[k] < b.hi[k];
        held = in && inside(shells[j], p);
      }
      if (!held) turn_over(s);
    }
    solid(s);
  }

  // 没封住的：在包围盒里均匀取几十条线
  const auto whole = [&](Shell& s) {
    constexpr int kSide = 5;
    int paired = 0, met = 0, front = 0;
    for (int axis = 0; axis < 3; ++axis) {
      const int ua = (axis + 1) % 3, va = (axis + 2) % 3;
      for (int i = 0; i < kSide * kSide; ++i) {
        float o[3], d[3];
        const float fu = (static_cast<float>(i % kSide) + 0.53f) / kSide, fv = (static_cast<float>(i / kSide) + 0.47f) / kSide;
        o[ua] = s.box.lo[ua] + (s.box.hi[ua] - s.box.lo[ua]) * fu, o[va] = s.box.lo[va] + (s.box.hi[va] - s.box.lo[va]) * fv, o[axis] = s.box.lo[axis] - 1.0f;
        d[ua] = 0.0137f, d[va] = -0.0093f, d[axis] = 1.0f;
        pierce(s.faces, Vec3{o[0], o[1], o[2]}, Vec3{d[0], d[1], d[2]});
        if (hits.empty()) continue;
        ++met;
        bool outward = false;
        // 射线迎着面的正面时行列式大于 0
        if (Pairs(hits, outward)) ++paired, front += outward ? 1 : 0;
      }
    }
    if (met < 4 || static_cast<float>(paired) < kWhole * static_cast<float>(met)) return false;
    if (front * 2 < paired) turn_over(s);
    return true;
  };
  Shell rest;
  for (Shell& s : shells) {
    if (s.closed) continue;
    if (s.faces.size() >= 4 && whole(s)) {
      solid(s);
      continue;
    }
    rest.faces.insert(rest.faces.end(), s.faces.begin(), s.faces.end()), rest.box.Add(s.box);
  }
  // 各片之间顶点对不上，合起来才围成一圈的
  if (rest.faces.size() >= 4) {
    for (const int32_t f : rest.faces) way[static_cast<size_t>(f)] = 1;
    if (whole(rest)) solid(rest);
  }

  convex_ = shells.size() == 1 && shells[0].closed;  // 缩成一条线的面不算
  for (size_t i = 0; convex_ && i + 1 < edges.size(); i += 2) {
    const size_t f = static_cast<size_t>(edges[i].tri), g = static_cast<size_t>(edges[i + 1].tri);
    if (edges[i].a != edges[i + 1].a || edges[i].b != edges[i + 1].b) {
      convex_ = false;
      break;
    }
    const Vec3 normal = Cross(corner(f, 1) - corner(f, 0), corner(f, 2) - corner(f, 0)) * static_cast<float>(way[f]);
    const float length = std::sqrt(Dot(normal, normal));
    for (size_t k = 0; k < 3; ++k) convex_ = convex_ && Dot(normal, corner(g, k) - corner(f, 0)) <= 1e-5f * length;
  }
}

}  // namespace suzu::render
