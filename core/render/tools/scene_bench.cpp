// 场景渲染计时。只含核心的部分：排版、文字、贴图上传和系统合成都不算在内。
// 用法：suzu_render_bench [--scene 名字或路径]... [--case idle,slide,type,page,first] [--scale 2,3,4] [--frames 60]
//       [--vertical] [--headroom 2] [--threads 4] [--view 0.5] [--csv] [--dump 目录]
// scale 是像素密度乘画布的放大倍数：Retina 上平常打字为 2，绘境放大到 200% 为 4。
// --dump 把每一帧的像素写成文件，用来比较改动前后的画面；此时不计时。
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <sstream>
#include <string>
#include <vector>

#include "suzu/render/display_list.h"
#include "suzu/render/scene_motion.h"
#include "suzu/render/scene_theme.h"

namespace {
std::atomic<size_t> g_count{0}, g_bytes{0}, g_live{0}, g_peak{0};
constexpr size_t kHead = 16;  // 每块内存前面记下大小，释放时才知道少了多少
}  // namespace

void* operator new(size_t n) {
  void* p = std::malloc(n + kHead);
  if (p == nullptr) throw std::bad_alloc();
  std::memcpy(p, &n, sizeof(n));
  ++g_count, g_bytes += n;
  const size_t live = g_live += n;
  if (live > g_peak) g_peak = live;
  return static_cast<char*>(p) + kHead;
}
void* operator new(size_t n, const std::nothrow_t&) noexcept {
  try {
    return operator new(n);
  } catch (...) {
    return nullptr;
  }
}
void operator delete(void* p) noexcept {
  if (p == nullptr) return;
  void* whole = static_cast<char*>(p) - kHead;
  size_t n = 0;
  std::memcpy(&n, whole, sizeof(n));
  g_live -= n;
  std::free(whole);
}
void operator delete(void* p, size_t) noexcept { operator delete(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { operator delete(p); }

namespace {
using namespace suzu::render;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr size_t kMostPixels = 2048 * 1024;  // 与 Mac、Windows 的上限相同

struct Options {
  std::vector<std::string> scenes, cases{"idle", "slide", "type", "page", "first"};
  std::vector<float> scales{2.0f};
  int frames = 60;
  bool vertical = false, csv = false;
  float headroom = 1.0f;
  int threads = 1;
  float view = 1.0f;  // 只重画正中多大一块，占宽和高的几成
  std::string dump;
};

std::vector<std::string> Split(const std::string& s) {
  std::vector<std::string> out;
  std::stringstream in(s);
  for (std::string one; std::getline(in, one, ',');) out.push_back(one);
  return out;
}

bool Read(const fs::path& path, std::vector<uint8_t>& bytes) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

bool Load(const fs::path& path, SceneTheme& theme) {
  std::vector<uint8_t> text;
  std::string error = "cannot read file";
  const auto read = [&](const std::string& name, std::vector<uint8_t>& b) { return Read(path.parent_path() / name, b) || Read(fs::path(SUZU_RENDER_THEMES) / name, b); };
  if (Read(path, text) && LoadSceneTheme({reinterpret_cast<const char*>(text.data()), text.size()}, read, theme, error)) return true;
  std::fprintf(stderr, "%s: %s\n", path.string().c_str(), error.c_str());
  return false;
}

// 五个候选，与绘境画布上的示例差不多长。汉字按一个字号宽，其余按半个
TextMetrics Measure(std::string_view s, TextRole, float px, int) {
  float w = 0.0f;
  for (const char c : s) w += (static_cast<unsigned char>(c) & 0xC0) == 0x80 ? 0.0f : static_cast<unsigned char>(c) >= 0x80 ? px : px * 0.5f;
  return TextMetrics{w, px * 1.25f, px * 0.95f};
}

// 一段连续的画面
class Reel {
 public:
  Reel(const SceneTheme& theme, const Options& o, float scale) : theme_(theme), scale_(scale) {
    look_.orientation = o.vertical ? LayoutOrientation::kVertical : LayoutOrientation::kHorizontal;
    look_.show_preedit = o.vertical;
    look_.shadow_mode = ShadowMode::kNone;
    theme.ApplyTextColors(look_.palette);
    theme.ApplyLayout(look_);
    if (theme.has_layout_template) pipe_.render_template.kind = theme.layout_template;
    snap_.preedit = "shu ru fa";
    snap_.is_last_page = false;
    Words(0);
    renderer_.SetHeadroom(o.headroom), renderer_.SetThreads(o.threads);
    view_ = o.view;
  }
  void Words(int turn) {
    static const char* const kWords[2][5] = {{"输入法", "输入", "宿儒", "酥乳", "苏茹"}, {"方寸", "绘境", "长一点的候选", "字", "灯光"}};
    snap_.candidates.clear();
    for (int i = 0; i < 5; ++i) snap_.candidates.push_back({std::to_string(i + 1), kWords[turn % 2][i], i == 3 ? "sū rǔ" : ""});
    stale_ = true;
  }
  void Choose(int i) { snap_.highlighted = i, stale_ = true; }
  void Page(int n) { snap_.page_no = n, stale_ = true; }

  bool Render() {
    const int w = frame_.scene.width, h = frame_.scene.height;
    const auto edge = [&](int n, float side) { return static_cast<int>(static_cast<float>(n) * (1.0f + side * view_) * 0.5f); };
    if (view_ < 1.0f) renderer_.SetView(edge(w, -1.0f), edge(h, -1.0f), edge(w, 1.0f), edge(h, 1.0f));
    return renderer_.Render(frame_.scene, pixels_);
  }
  bool Draw(double at) {
    if (stale_) {
      list_ = session_.Build(snap_, look_, scale_, Measure, &pipe_);
      if (theme_.transitions.select.TakesText()) Ink();
    }
    stale_ = false;
    const auto from = Clock::now();
    const bool ok = BuildSceneWithMotion(list_, theme_, scale_, at, motion_, false, frame_, kMostPixels) && Render();
    cost_ = std::chrono::duration<double, std::milli>(Clock::now() - from).count();
    return ok;
  }
  double Cost() const { return cost_; }
  bool Settling() const { return frame_.settling; }
  const Scene& Shown() const { return frame_.scene; }
  void Write(const std::string& path) const {
    std::ofstream f(path, std::ios::binary);
    const int32_t size[3] = {frame_.scene.width, frame_.scene.height, renderer_.Extended().empty() ? 8 : 16};
    f.write(reinterpret_cast<const char*>(size), sizeof(size));
    if (size[2] == 16) f.write(reinterpret_cast<const char*>(renderer_.Extended().data()), static_cast<std::streamsize>(renderer_.Extended().size() * 2));
    else f.write(reinterpret_cast<const char*>(pixels_.data()), static_cast<std::streamsize>(pixels_.size()));
  }

 private:
  // 文字交给场景画时用的图：每个字画成竖条纹，墨迹的多少与真字相近
  void Ink() {
    PixelInk ink;
    ink.margin = static_cast<int>(24.0f * scale_);
    ink.width = list_.canvas_w + 2 * ink.margin, ink.height = list_.canvas_h + 2 * ink.margin, ink.stride = ink.width * 4;
    ink.dry.assign(static_cast<size_t>(ink.stride) * static_cast<size_t>(ink.height), 0), ink.wet = ink.dry;
    for (const DrawCommand& c : list_.commands) {
      if (c.kind != DrawOpKind::kDrawText) continue;
      const int pitch = std::max(3, static_cast<int>(3.0f * scale_));
      for (int y = static_cast<int>(c.rect.top) + ink.margin; y < static_cast<int>(c.rect.bottom) + ink.margin; ++y) {
        for (int x = static_cast<int>(c.rect.left) + ink.margin; x < static_cast<int>(c.rect.right) + ink.margin; ++x) {
          if (x < 0 || y < 0 || x >= ink.width || y >= ink.height || x % pitch >= pitch / 3) continue;
          uint8_t* d = &ink.dry[static_cast<size_t>(y) * static_cast<size_t>(ink.stride) + static_cast<size_t>(x) * 4];
          uint8_t* w = &ink.wet[static_cast<size_t>(y) * static_cast<size_t>(ink.stride) + static_cast<size_t>(x) * 4];
          for (int i = 0; i < 3; ++i) d[i] = 40, w[i] = 230;
          d[3] = w[3] = 255;
        }
      }
    }
    renderer_.SetInk(std::move(ink));
  }

  const SceneTheme& theme_;
  float scale_;
  Appearance look_;
  RenderPipelineConfig pipe_;
  CandidateSnapshot snap_;
  RenderSession session_;
  DisplayList list_;
  SceneMotionState motion_;
  SceneFrame frame_;
  SceneRenderer renderer_;
  std::vector<uint8_t> pixels_;
  float view_ = 1.0f;
  bool stale_ = true;
  double cost_ = 0.0;
};

struct Result {
  std::vector<double> ms;
  int width = 0, height = 0;
  size_t allocs = 0, bytes = 0;  // 平均每帧
  size_t held = 0, peak = 0;     // 画完之后留着的、中途最多的
};

Result Run(const SceneTheme& theme, const Options& o, float scale, const std::string& which, const std::string& dump) {
  Result r;
  const size_t before = g_live;
  g_peak = before;
  const int frames = which == "first" ? std::max(3, o.frames / 6) : o.frames;
  const auto save = [&](const Reel& reel, int i) {
    if (dump.empty()) return;
    char name[32];
    std::snprintf(name, sizeof(name), "-%03d.raw", i);
    reel.Write(dump + "-" + which + name);
  };
  if (which == "first") {
    size_t n = 0, b = 0;
    for (int i = 0; i < frames; ++i) {
      Reel reel(theme, o, scale);
      const size_t c = g_count, m = g_bytes;
      if (!reel.Draw(100.0 + i * 0.37)) return r;
      n += g_count - c, b += g_bytes - m;
      r.ms.push_back(reel.Cost()), r.width = reel.Shown().width, r.height = reel.Shown().height;
      r.held = g_live - before;
      save(reel, i);
    }
    r.allocs = n / static_cast<size_t>(frames), r.bytes = b / static_cast<size_t>(frames), r.peak = g_peak - before;
    return r;
  }
  Reel reel(theme, o, scale);
  double at = 100.0;
  for (int i = 0; i < 3; ++i) {  // 出现的动作先演完
    if (!reel.Draw(at += i == 0 ? 0.0 : 2.0)) return r;
  }
  size_t n = 0, b = 0;
  for (int i = 0; i < frames; ++i) {
    at += which == "idle" ? 1.0 / 30.0 : 1.0 / 60.0;
    if (which == "slide" && i % 12 == 0) reel.Choose(i / 12 % 2 == 0 ? 2 : 0);
    if (which == "type" && i % 6 == 0) reel.Words(i / 6 + 1);
    if (which == "page" && i % 15 == 0) reel.Page(i / 15 + 1), reel.Words(i / 15 + 1);
    const size_t c = g_count, m = g_bytes;
    if (!reel.Draw(at)) return r;
    n += g_count - c, b += g_bytes - m;
    r.ms.push_back(reel.Cost());
    save(reel, i);
  }
  r.width = reel.Shown().width, r.height = reel.Shown().height;
  r.allocs = n / static_cast<size_t>(frames), r.bytes = b / static_cast<size_t>(frames);
  r.held = g_live - before, r.peak = g_peak - before;
  return r;
}

double At(std::vector<double> v, double q) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, static_cast<size_t>(q * static_cast<double>(v.size())))];
}

fs::path Find(const std::string& name) {
  if (fs::exists(name)) return name;
  for (const char* dir : {SUZU_RENDER_THEMES, SUZU_RENDER_SCENES}) {
    const fs::path p = fs::path(dir) / (name + ".json");
    if (fs::exists(p)) return p;
  }
  return name;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
    if (a == "--scene") o.scenes.push_back(next());
    else if (a == "--case") o.cases = Split(next());
    else if (a == "--frames") o.frames = std::max(1, std::atoi(next().c_str()));
    else if (a == "--headroom") o.headroom = std::strtof(next().c_str(), nullptr);
    else if (a == "--threads") o.threads = std::atoi(next().c_str());
    else if (a == "--view") o.view = std::strtof(next().c_str(), nullptr);
    else if (a == "--vertical") o.vertical = true;
    else if (a == "--csv") o.csv = true;
    else if (a == "--dump") o.dump = next();
    else if (a == "--scale") {
      o.scales.clear();
      for (const std::string& s : Split(next())) o.scales.push_back(std::strtof(s.c_str(), nullptr));
    } else {
      std::fprintf(stderr, "unknown option %s\n", a.c_str());
      return 2;
    }
  }
  if (o.scenes.empty()) {
    for (const char* dir : {SUZU_RENDER_THEMES, SUZU_RENDER_SCENES}) {
      for (const auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".json") o.scenes.push_back(e.path().string());
    }
    std::sort(o.scenes.begin(), o.scenes.end());
  }
  std::printf(o.csv ? "scene,case,scale,width,height,p50_ms,p95_ms,allocs,alloc_kb,held_mb,peak_mb\n"
                    : "%-18s %-6s %5s %10s %8s %8s %7s %9s %8s %8s\n", "scene", "case", "scale", "size", "p50 ms", "p95 ms", "allocs", "KB/frame", "held MB", "peak MB");
  for (const std::string& name : o.scenes) {
    const fs::path path = Find(name);
    SceneTheme theme;
    if (!Load(path, theme)) return 1;
    const std::string id = path.stem().string();
    for (const float scale : o.scales) {
      for (const std::string& which : o.cases) {
        char tag[16];
        std::snprintf(tag, sizeof(tag), "%g", static_cast<double>(scale));
        const Result r = Run(theme, o, scale, which, o.dump.empty() ? "" : o.dump + "/" + id + "-" + tag + (o.vertical ? "v" : "h"));
        if (r.ms.empty()) return 1;
        constexpr double kMb = 1024.0 * 1024.0;
        char size[32];
        std::snprintf(size, sizeof(size), o.csv ? "%d,%d" : "%dx%d", r.width, r.height);
        std::printf(o.csv ? "%s,%s,%s,%s,%.3f,%.3f,%zu,%.1f,%.2f,%.2f\n" : "%-18s %-6s %5s %10s %8.2f %8.2f %7zu %9.1f %8.2f %8.2f\n", id.c_str(), which.c_str(), tag, size,
                    At(r.ms, 0.5), At(r.ms, 0.95), r.allocs, static_cast<double>(r.bytes) / 1024.0, static_cast<double>(r.held) / kMb, static_cast<double>(r.peak) / kMb);
        std::fflush(stdout);
      }
    }
  }
  return 0;
}
