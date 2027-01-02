#include "mesh_pool.h"

#include <algorithm>
#include <cstring>
#include <mutex>

#include "mesh_tracer.h"
#include "suzu/render/scene_theme.h"

namespace suzu::render {
namespace {

struct Entry {
  uint64_t hash = 0;
  size_t size = 0;
  bool traced = false;
  std::weak_ptr<const Mesh> mesh;
  bool Is(uint64_t h, size_t n, bool t) const noexcept { return hash == h && size == n && traced == t; }
};

uint64_t Hash(const std::vector<uint8_t>& b) noexcept {
  uint64_t h = 14695981039346656037ull;
  const auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull, h ^= h >> 32; };
  size_t i = 0;
  for (uint64_t v = 0; i + sizeof(v) <= b.size(); i += sizeof(v)) std::memcpy(&v, &b[i], sizeof(v)), mix(v);
  for (; i < b.size(); ++i) mix(b[i]);
  return h;
}

}  // namespace

std::shared_ptr<const Mesh> SharedMesh(const std::vector<uint8_t>& file, bool traced, std::string& error) {
  static std::mutex lock;
  static std::vector<Entry> pool;
  const uint64_t hash = Hash(file);
  const auto find = [&]() -> std::shared_ptr<const Mesh> {
    for (const Entry& e : pool) {
      if (!e.Is(hash, file.size(), traced)) continue;
      if (auto mesh = e.mesh.lock()) return mesh;
    }
    return nullptr;
  };
  {
    const std::lock_guard<std::mutex> hold(lock);
    if (auto mesh = find()) return mesh;
  }
  auto made = std::make_shared<Mesh>();
  if (!LoadGlbMesh(file.data(), file.size(), *made, error)) return nullptr;
  if (traced && !made->glass_textured) made->tracer = MeshTracer::Build(*made);
  const std::lock_guard<std::mutex> hold(lock);
  if (auto mesh = find()) return mesh;  // 别的线程刚读好
  pool.erase(std::remove_if(pool.begin(), pool.end(), [](const Entry& e) { return e.mesh.expired(); }), pool.end());
  pool.push_back(Entry{hash, file.size(), traced, made});
  return made;
}

}  // namespace suzu::render
