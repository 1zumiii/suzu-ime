// 网格光栅化：每个采样点上最靠前的是哪个面、朝向哪里。上色和折射都从这里出发
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "scene_crew.h"
#include "scene_environment.h"
#include "scene_internal.h"
#include "scene_refract.h"
#include "surface_maps.h"

namespace suzu::render {

namespace {

// 顶点离中心最远到哪，按半径算。没有变形的模型近似球形，都是 1
void Extent(const SceneModel& model, const std::vector<Vec3>& pos, float& ex, float& ey) noexcept {
  ex = ey = 1.0f;
  if (!model.tight) return;
  ex = ey = 0.0f;
  for (const Vec3& v : pos) ex = std::max(ex, std::fabs(v.x)), ey = std::max(ey, std::fabs(v.y));
}

}  // namespace

SceneRenderer::Box SceneRenderer::ModelBox(const Scene& s, const SceneModel& model, float grow, float pad) {
  if (model.mesh == nullptr || !(model.radius > 0.0f)) return Box{};
  float ex = 1.0f, ey = 1.0f;
  if (model.tight) {
    std::vector<Vec3> pos, nrm;
    PoseVertices(*model.mesh, model, pos, nrm);
    Extent(model, pos, ex, ey);
  }
  const float w = model.radius * ex * grow + pad, h = model.radius * ey * grow + pad;
  return Fit(RectF{model.x - w, model.y - h, model.x + w, model.y + h}, s);
}

bool SceneRenderer::RasterMesh(const Scene& s, const SceneModel& model, int samples, MeshTile& out, const MeshTracer* shell, Crew* crew) {
  if (model.mesh == nullptr || !(model.radius > 0.0f)) return false;
  const Mesh& mesh = *model.mesh;
  std::vector<Vec3> pos, nrm;
  PoseVertices(mesh, model, pos, nrm);
  float ex = 1.0f, ey = 1.0f;
  Extent(model, pos, ex, ey);
  const int x0 = std::max(0, static_cast<int>(std::floor(model.x - model.radius * ex)));
  const int y0 = std::max(0, static_cast<int>(std::floor(model.y - model.radius * ey)));
  const int x1 = std::min(s.width, static_cast<int>(std::ceil(model.x + model.radius * ex)));
  const int y1 = std::min(s.height, static_cast<int>(std::ceil(model.y + model.radius * ey)));
  if (x1 <= x0 || y1 <= y0) return false;
  for (Vec3& v : pos) v = Vec3{(model.x + v.x * model.radius - x0) * samples, (model.y - v.y * model.radius - y0) * samples, v.z};

  const int tw = (x1 - x0) * samples, th = (y1 - y0) * samples;
  out.box = Box{x0, y0, x1, y1}, out.samples = samples;
  std::vector<MeshTile::Sample>& tile = out.at;
  std::vector<char>& hit = out.hit;
  tile.assign(static_cast<size_t>(tw) * th, MeshTile::Sample{});
  hit.assign(static_cast<size_t>(x1 - x0) * (y1 - y0), 0);
  // 分给几个线程时，各自只涂自己那几行，面的先后不变
  Rows(crew, 0, y1 - y0, [&](int first, int last) {
    for (size_t pi = 0; pi < mesh.parts.size(); ++pi) {
      const Mesh::Part& part = mesh.parts[pi];
      for (uint32_t i = part.first_index; i + 2 < part.first_index + part.index_count; i += 3) {
        const uint32_t ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
        const Vec3 a = pos[ia], b = pos[ib], c = pos[ic];
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::fabs(area) < 1e-6f) continue;
        // 屏幕上 y 向下，朝前的面转向相反。实心的背面总被正面挡住
        if (shell != nullptr && shell->Solid(static_cast<int>(i / 3)) && (area > 0.0f) != shell->Flipped(static_cast<int>(i / 3))) continue;
        Vec3 na, nb, nc;
        if (!nrm.empty()) {
          na = nrm[ia], nb = nrm[ib], nc = nrm[ic];
        } else {
          const float k = 1.0f / (samples * model.radius);  // 屏幕坐标还原到模型尺度，y 翻回向上
          const Vec3 u{(b.x - a.x) * k, -(b.y - a.y) * k, b.z - a.z};
          const Vec3 v{(c.x - a.x) * k, -(c.y - a.y) * k, c.z - a.z};
          na = nb = nc = Vec3{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
        }
        const int tx0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x}))));
        const int ty0 = std::max(first * samples, static_cast<int>(std::floor(std::min({a.y, b.y, c.y}))));
        const int tx1 = std::min(tw - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
        const int ty1 = std::min(last * samples - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
        // 镂空的材质：透明的地方当作没有，后面的东西露出来
        const SurfaceMaps* holes = part.maps != nullptr && part.maps->cutoff >= 0.0f ? part.maps.get() : nullptr;
        const std::optional<TriangleMap> map = holes != nullptr ? std::optional<TriangleMap>(std::in_place, mesh, pos, static_cast<int>(i / 3), model.perspective, 1.0f / (samples * model.radius)) : std::nullopt;
        // 两个面共用的边上，算出来的误差可能让两边都不认这个点，漏出一个小洞。放宽到误差那么大
        const float reach = std::max(std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y}));
        const float slack = -5e-7f * std::max(1.0f, reach * reach / std::fabs(area));
        const float slope[3] = {(b.y - c.y) / area, (c.y - a.y) / area, (a.y - b.y) / area};
        for (int y = ty0; y <= ty1; ++y) {
          const float py = y + 0.5f;
          // 先求这一行落在三角形里的一段，细长的三角形不必逐格试整个外框；两头各多留一格，由下面的判断定夺
          float from = static_cast<float>(tx0), to = static_cast<float>(tx1);
          const float at0[3] = {(b.x * (c.y - py) - (b.y - py) * c.x) / area, (c.x * (a.y - py) - (c.y - py) * a.x) / area,
                                (a.x * (b.y - py) - (a.y - py) * b.x) / area};
          for (int e = 0; e < 3; ++e) {
            if (std::fabs(slope[e] * area) < 0.25f) continue;  // 近乎水平的边定不出准确的交点
            const float cross = -at0[e] / slope[e] - 0.5f;
            if (slope[e] > 0.0f) from = std::max(from, cross - 1.0f);
            else to = std::min(to, cross + 1.0f);
          }
          const int span0 = static_cast<int>(std::floor(std::min(from, static_cast<float>(tx1) + 1.0f)));
          const int span1 = static_cast<int>(std::ceil(std::max(to, static_cast<float>(tx0) - 1.0f)));
          for (int x = std::max(tx0, span0); x <= std::min(tx1, span1); ++x) {
            const float px = x + 0.5f;
            const float wa = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
            const float wb = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
            const float wc = 1.0f - wa - wb;
            if (wa < slack || wb < slack || wc < slack) continue;
            MeshTile::Sample& t = tile[static_cast<size_t>(y) * tw + x];
            const float z = wa * a.z + wb * b.z + wc * c.z;
            if (z <= t.z) continue;
            if (map && holes->base.Alpha(map->At(px, py, 1.0f)) < holes->cutoff) continue;
            Vec3 n{na.x * wa + nb.x * wb + nc.x * wc, na.y * wa + nb.y * wb + nc.y * wc,
                   na.z * wa + nb.z * wb + nc.z * wc};
            const float len = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
            if (!(len > 1e-12f)) continue;
            const float inv = (n.z < 0.0f ? -1.0f : 1.0f) / len;  // 双面：法线总朝向观察者
            hit[static_cast<size_t>(y / samples) * (x1 - x0) + static_cast<size_t>(x / samples)] = 1;
            t = MeshTile::Sample{z, n.x * inv, -n.y * inv, static_cast<int>(pi), static_cast<int>(i / 3)};
          }
        }
      }
    }
  });
  if (!mesh.coords.empty()) out.screen = std::move(pos);
  return true;
}

void SceneRenderer::RasterModel(const Scene& s, int index) {
  const SceneModel& model = s.models[static_cast<size_t>(index)];
  model_cover_[static_cast<size_t>(index)] = ModelCover{};
  if (model.mesh == nullptr) return;
  if (!model.mesh->coords.empty() && ClearParts(model).empty()) return RasterMapped(s, index);
  const Mesh& mesh = *model.mesh;
  const int samples = samples_;
  MeshTile local;
  const std::vector<char> clear = ClearParts(model);  // 透光的部分这里只记下来，打完光再画
  const std::shared_ptr<MeshTile> kept = clear.empty() ? nullptr : std::make_shared<MeshTile>();
  MeshTile& raster = kept != nullptr ? *kept : local;
  if (!RasterMesh(s, model, samples, raster, kept != nullptr ? mesh.tracer.get() : nullptr, crew_.get())) return;
  const auto [x0, y0, x1, y1] = raster.box;
  const std::vector<MeshTile::Sample>& tile = raster.at;
  const int tw = (x1 - x0) * samples;
  const bool mapped = !mesh.coords.empty();

  const bool glows = Glows(model);
  if (glows && kept != nullptr) AddEmitter(std::max(2.0f, model.radius), x0, y0, x1, y1).seen = false;
  Emitter* light = glows ? &AddEmitter(std::max(2.0f, model.radius), x0, y0, x1, y1) : nullptr;
  Emitter* unseen = glows && kept != nullptr ? light - 1 : nullptr;
  const int top = model.z < 0.0f ? -1 : static_cast<int>(s.elements.size());
  ModelCover& covered = model_cover_[static_cast<size_t>(index)];
  covered = ModelCover{Box{x0, y0, x1, y1}, {}, kept};
  if (kept != nullptr) kept->clear.assign(static_cast<size_t>(x1 - x0) * (y1 - y0), 0.0f);
  if (std::count(clear.begin(), clear.end(), char{1}) < static_cast<std::ptrdiff_t>(mesh.parts.size())) covered.k.assign(static_cast<size_t>(x1 - x0) * (y1 - y0), 0.0f);
  Rows(crew_.get(), y0, y1, [&, x0 = x0, y0 = y0, x1 = x1](int first, int last) {
    for (int y = first; y < last; ++y) {
      for (int x = x0; x < x1; ++x) {
        const size_t at = static_cast<size_t>(y - y0) * (x1 - x0) + (x - x0);
        if (raster.hit[at] == 0) continue;
        LinearColor base{}, glow{}, inner{};
        float nx = 0.0f, ny = 0.0f, rough = 0.0f, metal = 0.0f, k = 0.0f, through = 0.0f, polish = 0.0f;
        int hits = 0;
        float high = -1e9f;  // 边上的像素可能跨着前后两层，算靠前的那层
        PixelSkins skins;  // 有贴图的采样点先按三角形归到一起，一处只取一次
        for (int sy = 0; sy < samples; ++sy) {
          for (int sx = 0; sx < samples; ++sx) {
            const MeshTile::Sample& t = tile[static_cast<size_t>((y - y0) * samples + sy) * tw +
                                   (x - x0) * samples + sx];
            if (t.part < 0) continue;
            const SurfaceMaterial& m = mesh.parts[static_cast<size_t>(t.part)].material;
            const float lit = m.opacity * model.bright;
            if (mapped && mesh.parts[static_cast<size_t>(t.part)].maps != nullptr && (clear.empty() || !clear[static_cast<size_t>(t.part)])) {
              skins.Add(t.tri, t.part, static_cast<float>((x - x0) * samples + sx) + 0.5f, static_cast<float>((y - y0) * samples + sy) + 0.5f, t.nx, t.ny);
              high = std::max(high, t.z);
              ++hits;
              continue;
            }
            if (!clear.empty() && clear[static_cast<size_t>(t.part)]) {
              through += m.opacity;
              AddScaled(inner, m.emission, lit), AddScaled(inner, model.glow, m.opacity);
              continue;
            }
            AddScaled(base, model.gem > 0.0f ? Facet(m.base, model.gem, t.nx, t.ny) : m.base, lit);
            AddScaled(glow, m.emission, lit);
            AddScaled(glow, model.glow, m.opacity);
            nx += t.nx * m.opacity;
            ny += t.ny * m.opacity;
            rough += m.roughness * m.opacity;
            metal += m.metal * m.opacity;
            if (mapped) polish += m.metal * (1.0f - m.roughness) * m.opacity;
            k += m.opacity;
            high = std::max(high, t.z);
            ++hits;
          }
        }
        for (int i = 0; i < skins.count; ++i) {
          const PixelSkins::Look look = skins.At(i, mesh, model, raster.screen, samples);
          const float lit = look.weight * model.bright;
          AddScaled(base, model.gem > 0.0f ? Facet(look.base, model.gem, look.nx, look.ny) : look.base, lit);
          AddScaled(glow, look.emission, lit), AddScaled(glow, model.glow, look.weight);
          nx += look.nx * look.weight, ny += look.ny * look.weight, rough += look.rough * look.weight, metal += look.metal * look.weight;
          polish += look.metal * (1.0f - look.rough) * look.weight, k += look.weight;
        }
        if (through > 0.0f) {
          kept->clear[at] = through * model.opacity / static_cast<float>(samples * samples);
          if (unseen != nullptr) AddScaled(unseen->At(x, y), inner, model.opacity / static_cast<float>(samples * samples));
        }
        if (k <= 0.0f) continue;
        const float inv = 1.0f / k;
        const float cover = k * model.opacity / static_cast<float>(samples * samples);
        covered.k[at] = cover;
        Cover(x, y, cover, LinearColor{base.r * inv * model.tint.r, base.g * inv * model.tint.g, base.b * inv * model.tint.b}, nx * inv, ny * inv,
              Finish{rough * inv, metal * inv, std::max(kGlaze + kGemMirror * model.gem, polish * inv), model.lit}, top, hits * 2 > samples * samples, model.z * s.bloom_unit + high * model.radius);
        if (light != nullptr) AddScaled(light->At(x, y), glow, model.opacity / static_cast<float>(samples * samples));
      }
    }
  });
}

// 有贴图的模型：先把每个像素的样子取好留着，再盖到画面上。模型没动、只是候选框别处变了时不必重取
void SceneRenderer::RasterMapped(const Scene& s, int index) {
  constexpr float kBase = 4.0f;      // 底色最亮记到多少，调亮和宝石效果会超过 1
  constexpr size_t kKeep = 24, kMostCells = 700e3;
  const SceneModel& model = s.models[static_cast<size_t>(index)];
  const bool glows = Glows(model), under = model.z < 0.0f;
  const std::vector<Box> hidden = under ? Solids(s, 0) : std::vector<Box>{};

  // 挪了整数个像素的也算没动
  const auto same = [&](const std::shared_ptr<ModelSheet>& k) {
    const float dx = model.x - k->from.x, dy = model.y - k->from.y;
    if (k->samples != samples_ || k->from.mesh != model.mesh || dx != std::round(dx) || dy != std::round(dy)) return false;
    SceneModel moved = k->from;
    moved.x = model.x, moved.y = model.y;
    const int mx = static_cast<int>(dx), my = static_cast<int>(dy);
    // 当时或现在碰到画布的边，可能裁掉了一截
    const bool still = mx == 0 && my == 0 && k->width == s.width && k->height == s.height;
    if (!Same(moved, model) || (!still && (k->x0 <= 0 || k->y0 <= 0 || k->x1 >= k->width || k->y1 >= k->height || k->x0 + mx <= 0 || k->y0 + my <= 0 || k->x1 + mx >= s.width || k->y1 + my >= s.height))) return false;
    const int w = k->x1 - k->x0;
    for (size_t i = 0; i < k->at.size(); ++i) {  // 当时挡住、现在露出来的，得重新取
      if ((k->at[i].state & ModelSheet::kSkipped) && !Within(hidden, k->x0 + mx + static_cast<int>(i) % w, k->y0 + my + static_cast<int>(i) / w)) return false;
    }
    return true;
  };
  if (sheets_ == nullptr) sheets_ = std::make_shared<SheetRoom>();
  std::vector<std::shared_ptr<ModelSheet>>& kept = sheets_->models;
  auto found = std::find_if(kept.begin(), kept.end(), same);
  if (found == kept.end()) {
    std::shared_ptr<ModelSheet> made = LayModel(s, model, hidden, glows, kBase);
    if (made == nullptr) return;
    size_t cells = made->at.size();
    for (const auto& k : kept) cells += k->at.size();
    while (!kept.empty() && (kept.size() >= kKeep || cells > kMostCells)) cells -= kept.front()->at.size(), kept.erase(kept.begin());
    kept.push_back(std::move(made));
  } else {
    std::rotate(found, found + 1, kept.end());
  }
  const ModelSheet& sheet = *kept.back();
  const int mx = static_cast<int>(model.x - sheet.from.x), my = static_cast<int>(model.y - sheet.from.y);
  const int x0 = sheet.x0 + mx, y0 = sheet.y0 + my, x1 = sheet.x1 + mx, y1 = sheet.y1 + my;
  Emitter* light = glows ? &AddEmitter(std::max(2.0f, model.radius), x0, y0, x1, y1) : nullptr;
  const int top = under ? -1 : static_cast<int>(s.elements.size());
  ModelCover& covered = model_cover_[static_cast<size_t>(index)];
  covered = ModelCover{Box{x0, y0, x1, y1}, std::vector<float>(sheet.at.size(), 0.0f), nullptr};
  Rows(crew_.get(), y0, y1, [&](int first, int last) {
    for (int y = first; y < last; ++y) {
      size_t at = static_cast<size_t>(y - y0) * static_cast<size_t>(x1 - x0);
      for (int x = x0; x < x1; ++x, ++at) {
        const ModelSheet::Cell& c = sheet.at[at];
        if (!(c.state & ModelSheet::kHit)) continue;
        const float cover = Unpack16(c.cover);
        covered.k[at] = cover;
        Cover(x, y, cover, LinearColor{Unpack16(c.base[0], kBase), Unpack16(c.base[1], kBase), Unpack16(c.base[2], kBase)}, UnpackSigned(c.normal[0]), UnpackSigned(c.normal[1]),
              Finish{Unpack8(c.rough), Unpack8(c.metal), Unpack8(c.mirror), model.lit}, top, (c.state & ModelSheet::kTop) != 0, model.z * s.bloom_unit + c.high);
        if (light != nullptr) AddScaled(light->At(x, y), sheet.glow[at], 1.0f);
      }
    }
  });
}

std::shared_ptr<ModelSheet> SceneRenderer::LayModel(const Scene& s, const SceneModel& model, const std::vector<Box>& hidden, bool glows, float most) {
  MeshTile raster;
  if (!RasterMesh(s, model, samples_, raster, nullptr, crew_.get())) return nullptr;
  const Mesh& mesh = *model.mesh;
  const int samples = samples_;
  const auto [x0, y0, x1, y1] = raster.box;
  const int w = x1 - x0, tw = w * samples;
  auto sheet = std::make_shared<ModelSheet>();
  sheet->from = model, sheet->x0 = x0, sheet->y0 = y0, sheet->x1 = x1, sheet->y1 = y1, sheet->samples = samples, sheet->width = s.width, sheet->height = s.height;
  sheet->at.resize(static_cast<size_t>(w) * static_cast<size_t>(y1 - y0));
  if (glows) sheet->glow.resize(sheet->at.size());
  const float share = model.opacity / static_cast<float>(samples * samples);
  Rows(crew_.get(), y0, y1, [&, x0 = x0, y0 = y0, x1 = x1](int first, int last) {
    for (int y = first; y < last; ++y) {
      for (int x = x0; x < x1; ++x) {
        const size_t at = static_cast<size_t>(y - y0) * static_cast<size_t>(w) + static_cast<size_t>(x - x0);
        if (raster.hit[at] == 0) continue;
        ModelSheet::Cell& cell = sheet->at[at];
        if (!glows && Within(hidden, x, y)) {
          cell.state = ModelSheet::kSkipped;
          continue;
        }
        LinearColor base{}, glow{};
        float nx = 0.0f, ny = 0.0f, rough = 0.0f, metal = 0.0f, polish = 0.0f, k = 0.0f, high = -1e9f;
        int hits = 0;
        const auto add = [&](const LinearColor& own, const LinearColor& shine, float ax, float ay, float r, float m, float weight) {
          AddScaled(base, model.gem > 0.0f ? Facet(own, model.gem, ax, ay) : own, weight * model.bright);
          AddScaled(glow, shine, weight * model.bright), AddScaled(glow, model.glow, weight);
          nx += ax * weight, ny += ay * weight, rough += r * weight, metal += m * weight, polish += m * (1.0f - r) * weight, k += weight;
        };
        PixelSkins skins;
        for (int i = 0; i < samples * samples; ++i) {
          const int sx = (x - x0) * samples + i % samples, sy = (y - y0) * samples + i / samples;
          const MeshTile::Sample& t = raster.at[static_cast<size_t>(sy) * static_cast<size_t>(tw) + static_cast<size_t>(sx)];
          if (t.part < 0) continue;
          ++hits, high = std::max(high, t.z);
          const Mesh::Part& part = mesh.parts[static_cast<size_t>(t.part)];
          const SurfaceMaterial& m = part.material;
          if (part.maps != nullptr) skins.Add(t.tri, t.part, static_cast<float>(sx) + 0.5f, static_cast<float>(sy) + 0.5f, t.nx, t.ny);
          else add(m.base, m.emission, t.nx, t.ny, m.roughness, m.metal, m.opacity);
        }
        for (int i = 0; i < skins.count; ++i) {
          const PixelSkins::Look o = skins.At(i, mesh, model, raster.screen, samples);
          add(o.base, o.emission, o.nx, o.ny, o.rough, o.metal, o.weight);
        }
        if (k <= 0.0f) continue;
        const float inv = 1.0f / k;
        cell.cover = Pack16(k * share), cell.high = high * model.radius;
        cell.base = {Pack16(base.r * inv * model.tint.r, most), Pack16(base.g * inv * model.tint.g, most), Pack16(base.b * inv * model.tint.b, most)};
        cell.normal = {PackSigned(nx * inv), PackSigned(ny * inv)};
        cell.rough = Pack8(rough * inv), cell.metal = Pack8(metal * inv), cell.mirror = Pack8(std::max(kGlaze + kGemMirror * model.gem, polish * inv));
        cell.state = static_cast<uint8_t>(ModelSheet::kHit | (hits * 2 > samples * samples ? ModelSheet::kTop : 0));
        if (glows) sheet->glow[at] = LinearColor{glow.r * share, glow.g * share, glow.b * share};
      }
    }
  });
  return sheet;
}

}  // namespace suzu::render
