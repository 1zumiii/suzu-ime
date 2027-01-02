// 候选窗接入场景渲染：直接驱动 CandidateRenderer，不需要服务端。
// 用法：win_scene_test <themes 目录> <临时目录> [导出 BMP 的目录]
#include "candidate_renderer.h"
#include "custom_marks.h"

#include <suzu/render/scene_theme.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace suzu::win;
using tip::AppearanceConfig;
using tip::CandidateRenderer;
using Preview = CandidateRenderer::PreviewOutput;

namespace {

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

fs::path g_dump;

protocol::SnapshotResponse Sample(int highlighted = 0) {
  protocol::SnapshotResponse s;
  s.preedit = "ni hao shi jie";
  s.ai_state = 3;
  s.highlighted = highlighted;
  const char* words[] = {"你好世界", "你好", "拟好", "泥嚎", "你豪"};
  for (int i = 0; i < 5; ++i) {
    protocol::CandidateItem c;
    c.label = std::to_string(i + 1);
    c.text = words[i];
    s.candidates.push_back(c);
  }
  return s;
}

void Dump(const std::string& name, int w, int h, const uint8_t* px) {
  if (g_dump.empty()) return;
  BITMAPINFOHEADER bi{sizeof(bi), w, -h, 1, 32, BI_RGB};
  BITMAPFILEHEADER bf{0x4D42, 0, 0, 0, sizeof(bf) + sizeof(bi)};
  std::ofstream f(g_dump / (name + ".bmp"), std::ios::binary);
  f.write(reinterpret_cast<char*>(&bf), sizeof(bf));
  f.write(reinterpret_cast<char*>(&bi), sizeof(bi));
  f.write(reinterpret_cast<const char*>(px), static_cast<std::streamsize>(w) * h * 4);
}

// 面板范围内的平均色与亮度极差（文字要能从底板上看出来）
struct Stats { double r = 0, g = 0, b = 0, range = 0; };
Stats Region(const Preview& p, int x0, int y0, int x1, int y1) {
  Stats s;
  double lo = 1e9, hi = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint8_t* c = &p.pbgra[(static_cast<size_t>(y) * p.full_w + x) * 4];
      s.b += c[0], s.g += c[1], s.r += c[2];
      if (c[3] < 250) continue;
      const double luma = 0.0722 * c[0] + 0.7152 * c[1] + 0.2126 * c[2];
      lo = std::min(lo, luma), hi = std::max(hi, luma);
    }
  }
  const double n = static_cast<double>(x1 - x0) * (y1 - y0);
  s.r /= n, s.g /= n, s.b /= n;
  s.range = hi - lo;
  return s;
}

Stats Panel(const Preview& p) {
  return Region(p, p.panel_x, p.panel_y, p.panel_x + p.panel_w, p.panel_y + p.panel_h);
}

double Ms(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

void WriteText(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

// 主题自带的排版模板；没有时返回空
std::string ForcedTemplate(const fs::path& json) {
  auto read = [&](const std::string& name, std::vector<uint8_t>& out) {
    std::ifstream f(json.parent_path() / name, std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(f), {});
    return !out.empty();
  };
  std::vector<uint8_t> text;
  suzu::render::SceneTheme t;
  std::string error;
  if (!read(json.filename().string(), text) ||
      !suzu::render::LoadSceneTheme({reinterpret_cast<const char*>(text.data()), text.size()}, read, t, error) ||
      !t.has_layout_template) {
    return "";
  }
  switch (t.layout_template) {
    case suzu::render::RenderTemplateKind::kCardGrid: return "card_grid";
    case suzu::render::RenderTemplateKind::kFloatingPill: return "pill";
    case suzu::render::RenderTemplateKind::kMinimalInline: return "minimal_inline";
    default: return "classic";
  }
}

int Run(const fs::path& themes, const fs::path& temp) {
  std::error_code ec;
  fs::remove_all(temp, ec);
  const fs::path scenes = temp / "scenes";
  fs::create_directories(scenes);
  const std::wstring user = temp.wstring();
  auto cache = std::make_shared<tip::CandidateSkin::Cache>();
  auto preview = [&](const AppearanceConfig& ap, Preview& out, UINT dpi = 144) {
    CandidateRenderer r(L"", cache);
    return r.RenderPreview(ap, user, dpi, false, Sample(), out);
  };

  // 点选区域：第一项是候选框本身，其余都有大小且落在图内
  auto regions_ok = [](const Preview& p) {
    using suzu::render::HitKind;
    if (p.regions.empty() || p.regions[0].kind != HitKind::kPanel) return false;
    const suzu::render::RectF& panel = p.regions[0].rect;
    if (panel.left != p.panel_x || panel.top != p.panel_y || panel.Width() != p.panel_w || panel.Height() != p.panel_h) return false;
    bool text = false;
    for (const suzu::render::HitRegion& h : p.regions) {
      if (h.rect.Empty() || h.rect.left < 0 || h.rect.top < 0 || h.rect.right > p.full_w || h.rect.bottom > p.full_h) return false;
      text |= h.kind == HitKind::kHighlightText;
    }
    return text;
  };

  Preview plain;
  AppearanceConfig base;
  CHECK(preview(base, plain) && !plain.animated && !plain.scene_failed);
  CHECK(regions_ok(plain));
  Dump("plain", plain.full_w, plain.full_h, plain.pbgra.data());

  // 基础样式：四角分开、字间距、斜体、文字描边、不画选中底板。普通样式和场景里都要有
  WriteText(scenes / "basics.json", R"({"version":1,"name":"基础","colors":"user","materials":{"a":{"base":"#FFFFFF","lit":false},"b":{"base":"#FFFFFF","lit":false}},
    "slots":{"panel":{"material":"a"},"selected":{"material":"b"}}})");
  for (const char* scene : {"", "basics"}) {
    auto look = [&](const std::string& more, Preview& out) {
      AppearanceConfig c;
      return tip::ParseAppearanceJson(R"({"theme":"custom","shadow_mode":"none","border_width":0,"corner_radius":12,"scene_theme":")" + std::string(scene) + "\"" + more + "}", c) && preview(c, out) && !out.scene_failed;
    };
    auto alpha = [](const Preview& p, bool right, bool bottom) {
      const int x = p.panel_x + (right ? p.panel_w - 1 : 0), y = p.panel_y + (bottom ? p.panel_h - 1 : 0);
      return p.pbgra[(static_cast<size_t>(y) * p.full_w + x) * 4 + 3];
    };
    auto count = [](const Preview& p, auto&& is) {
      int n = 0;
      for (size_t i = 0; i < p.pbgra.size(); i += 4) n += is(p.pbgra[i + 2], p.pbgra[i + 1], p.pbgra[i]) ? 1 : 0;
      return n;
    };
    const auto red = [](int r, int g, int b) { return r > 200 && g < 60 && b < 60; };
    Preview was, now;
    CHECK(look("", was) && alpha(was, false, false) < 60 && alpha(was, true, true) < 60 && count(was, red) == 0);
    CHECK(look(R"(,"corner_top_left":0,"corner_bottom_right":0)", now));
    CHECK(alpha(now, false, false) > 240 && alpha(now, true, false) < 60 && alpha(now, true, true) > 240 && alpha(now, false, true) < 60);
    CHECK(now.panel_w == was.panel_w && now.panel_h == was.panel_h);
    CHECK(look(R"(,"text_letter_spacing":6)", now) && now.panel_w > was.panel_w + 10 && now.panel_h == was.panel_h);
    CHECK(look(R"(,"text_italic":true)", now) && now.pbgra != was.pbgra);
    CHECK(look(R"(,"text_outline_color":"#FF0000","text_outline_width":2)", now) && now.panel_w == was.panel_w && count(now, red) > 100);
    Dump(std::string("outline-") + (scene[0] != 0 ? scene : "plain"), now.full_w, now.full_h, now.pbgra.data());
    CHECK(look(R"(,"text_outline_color":"#FF0000","text_outline_width":2,"highlight_text_outline_color":"none","label_outline_color":"none")", was) && count(was, red) > 0 && count(was, red) < count(now, red));
    if (scene[0] != 0) continue;
    // 普通样式的选中底板可以不画，点选的位置还在
    const std::string lit = R"(,"color_highlight_bg":"#FF0000","color_panel_bg":"#FFFFFF","highlight_border_width":2,"highlight_border_color":"#FF0000","highlight_shadow":true,"highlight_shadow_color":"#FF0000")";
    CHECK(look(lit, was) && count(was, red) > 500 && look(lit + R"(,"show_highlight":false)", now) && count(now, red) == 0 && now.regions.size() == was.regions.size());
    CHECK(look(lit + R"(,"highlight_corner_radius":10,"highlight_corner_top_left":0)", now) && now.pbgra != was.pbgra);
  }

  // 找不到主题：与普通样式逐像素相同，并如实报告
  AppearanceConfig ap;
  ap.scene_theme = "missing";
  Preview got;
  CHECK(preview(ap, got) && got.scene_failed && !got.animated && got.pbgra == plain.pbgra);
  ap.scene_theme = "../secret";
  CHECK(preview(ap, got) && got.scene_failed && got.pbgra == plain.pbgra);

  int count = 0;
  for (const auto& e : fs::directory_iterator(themes)) {
    if (e.path().extension() == ".json" || e.path().extension() == ".glb") fs::copy_file(e.path(), scenes / e.path().filename());
  }
  for (const auto& e : fs::directory_iterator(themes)) {
    if (e.path().extension() != ".json") continue;
    ++count;
    const std::string id = e.path().stem().string();
    const std::string forced = ForcedTemplate(e.path());
    for (const char* tpl : {"classic", "card_grid", "pill", "minimal_inline"}) {
      AppearanceConfig c;
      c.scene_theme = id;
      c.render_template = tpl;
      // 用户原来的底色、阴影和描边不得透出来
      c.shadow_mode = tip::ShadowMode::kCustom;
      c.border_width = 4;
      CHECK(preview(c, got) && !got.scene_failed);
      CHECK(regions_ok(got));
      AppearanceConfig p = c;
      p.scene_theme.clear();
      if (!forced.empty()) p.render_template = forced;
      p.border_width = 0;
      Preview flat;
      CHECK(preview(p, flat));
      if (id == "alchemy") {
        CHECK(got.panel_w > flat.panel_w && got.panel_h > flat.panel_h);  // 主题要求的间距撑开了排版
      } else {
        CHECK(got.panel_w == flat.panel_w && got.panel_h == flat.panel_h);  // 只换画法，不动布局
      }
      const Stats a = Panel(got), b = Panel(flat);
      CHECK(std::fabs(a.r - b.r) + std::fabs(a.g - b.g) + std::fabs(a.b - b.b) > 6);
      CHECK(a.range > 90);
      // 选中项的文字单独看：只取它中间一条，避开下划线和边缘
      const int cx = got.panel_x + got.panel_w / 8, cy = got.panel_y + got.panel_h / 2;
      CHECK(Region(got, cx, cy - 8, cx + got.panel_w / 12, cy + 8).range > 90);
      Dump(id + "_" + tpl, got.full_w, got.full_h, got.pbgra.data());
    }
  }
  CHECK(count >= 5);
  for (const auto& e : fs::directory_iterator(themes)) {
    if (e.path().extension() != ".json") continue;
    AppearanceConfig c;
    c.scene_theme = e.path().stem().string();
    c.show_preedit = true;
    CHECK(preview(c, got) && !got.scene_failed);
    Dump(c.scene_theme + "_preedit", got.full_w, got.full_h, got.pbgra.data());
    c.vertical = true;
    CHECK(preview(c, got) && !got.scene_failed);
    Dump(c.scene_theme + "_vertical", got.full_w, got.full_h, got.pbgra.data());
  }

  // 用户的调整：关掉自定义配色时颜色不起作用；打开后只影响改过的颜色；速度为 0 时不再出动画帧
  {
    AppearanceConfig c;
    c.scene_theme = "frosted_glass";
    Preview own, ignored, tinted, still;
    c.scene_speed = 0;   // 逐像素比较要停住动画，否则两次出图的时刻不同
    CHECK(preview(c, own));
    c.theme = tip::ThemeMode::kCustom;
    c.highlight_text = 0xFF0000FF;
    CHECK(preview(c, ignored) && ignored.pbgra == own.pbgra);
    c.scene_speed = 1;
    c.scene_custom_colors = true;
    c.panel_bg = 0x208020FF;
    CHECK(preview(c, tinted) && tinted.pbgra != own.pbgra && tinted.animated);
    CHECK(Panel(tinted).g > Panel(own).g + 5 && Panel(tinted).b < Panel(own).b);
    c.scene_speed = 0;
    CHECK(preview(c, still) && !still.animated);
    Dump("adjusted", tinted.full_w, tinted.full_h, tinted.pbgra.data());
  }

  // 改了文件就重读；写坏时保留上一次的样子并报告；用户目录优先于安装目录
  ap.scene_theme = "live";
  const std::string body = R"({"version":1,"name":"t","materials":{"a":{"base":"#%"}},"slots":{"panel":{"material":"a"}},
    "ambient":{"color":"#FFFFFF","intensity":0.6}})";
  auto write = [&](const char* color) {
    std::string s = body;
    s.replace(s.find('%'), 1, color);
    WriteText(scenes / "live.json", s);
  };
  write("803010");
  Preview red, blue, broken;
  CHECK(preview(ap, red) && !red.scene_failed && !red.animated);
  Sleep(300);
  write("103080");
  CHECK(preview(ap, blue) && !blue.scene_failed);
  CHECK(Panel(red).r > Panel(red).b + 20 && Panel(blue).b > Panel(blue).r + 20);
  Sleep(300);
  WriteText(scenes / "live.json", "{\"version\":1,");
  CHECK(preview(ap, broken) && broken.scene_failed && broken.pbgra == blue.pbgra);

  // 编辑中的草稿代替文件，立即生效；取消后回到文件
  {
    AppearanceConfig c;
    c.scene_theme = "draft_only";
    Preview none, drafted, moved, back;
    CHECK(preview(c, none) && none.scene_failed);
    auto draft = [](const char* light, const char* hidden) {
      return std::string(R"({"version":1,"name":"d","materials":{"a":{"base":"#803010"}},"slots":{"panel":{"material":"a"}},)") +
             R"("ambient":{"intensity":0.4},"models":[{"file":"crystal.glb","position":[0.5,0],"size":30,"hidden":)" + hidden +
             R"(}],"lights":[{"position":[)" + light + R"(,0.5,60]}]})";
    };
    cache->scenes.SetDraft("draft_only", draft("0", "false"));
    CHECK(preview(c, drafted) && !drafted.scene_failed && drafted.scene_parts.size() == 2);
    cache->scenes.SetDraft("draft_only", draft("1", "true"));
    CHECK(preview(c, moved) && !moved.scene_failed && moved.pbgra != drafted.pbgra && moved.scene_parts.size() == 1);
    if (moved.scene_parts.size() == 1) {
      const suzu::render::ScenePart& p = moved.scene_parts[0];
      CHECK(p.x == moved.panel_x + moved.panel_w && std::fabs(p.y - (moved.panel_y + moved.panel_h * 0.5f)) < 0.01f);
    }
    cache->scenes.SetDraft("", "");
    CHECK(preview(c, back) && back.scene_failed);

    // 由内置场景改来的主题放在用户目录，模型还在安装目录：两种读法都找得到
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    const fs::path shared = fs::path(exe).parent_path() / "share" / "scenes";
    fs::create_directories(shared);
    const fs::path model = shared / "only_shared.glb";
    fs::copy_file(themes / "crystal.glb", model, fs::copy_options::overwrite_existing);
    std::string own = draft("0", "false");
    own.replace(own.find("crystal.glb"), 11, "only_shared.glb");
    c.scene_theme = "my-own-abc123";
    Preview unsaved, saved;
    cache->scenes.SetDraft(c.scene_theme, own);
    CHECK(preview(c, unsaved) && !unsaved.scene_failed && unsaved.scene_parts.size() == 2);
    cache->scenes.SetDraft("", "");
    WriteText(scenes / "my-own-abc123.json", own);
    CHECK(preview(c, saved) && !saved.scene_failed && saved.pbgra == unsaved.pbgra);
    fs::remove(model, ec);
  }

  // 箭头间距按看得见的边算；像素化只改场景的画法，不动排版
  {
    AppearanceConfig c;
    Preview a, b;
    protocol::SnapshotResponse more = Sample();
    more.is_last_page = false;   // 只有一页时不画箭头
    auto paged = [&](Preview& out) {
      CandidateRenderer r(L"", cache);
      return r.RenderPreview(c, user, 144, false, more, out);
    };
    c.pager_gap = 4;
    CHECK(paged(a));
    c.pager_gap = 14;
    CHECK(paged(b) && b.panel_w > a.panel_w);
    auto pixels = [](const char* more) {
      return std::string(R"({"version":1,"name":"p","materials":{"a":{"base":"#203040"}},"slots":{"panel":{"material":"a"}},"ambient":{"intensity":1},"text":{"text":"#FFFFFF"})") + more + "}";
    };
    AppearanceConfig s;
    s.scene_theme = "pixels";
    cache->scenes.SetDraft("pixels", pixels(""));
    CHECK(preview(s, a) && !a.scene_failed);
    cache->scenes.SetDraft("pixels", pixels(R"(,"pixelate":{"cell":2,"levels":8,"text":16})"));
    CHECK(preview(s, b) && !b.scene_failed && b.panel_w == a.panel_w && b.panel_h == a.panel_h && b.pbgra != a.pbgra);
    CHECK(Panel(b).range > 90);
    Dump("pixelate", b.full_w, b.full_h, b.pbgra.data());
  }

  // 编辑状态机时停在指定的状态；放开后回到起始状态；播放一次换选会走到另一个状态
  {
    AppearanceConfig c;
    c.scene_theme = "states";
    cache->scenes.SetDraft("states", R"({"version":1,"name":"s","materials":{"a":{"base":"#203040"}},"slots":{"panel":{"material":"a"}},"ambient":{"intensity":1},
      "sprites":[{"palette":{"a":"#FF0000","b":"#00FF00"},"unit":4,"frames":[["aaaa","aaaa"],["bbbb","bbbb"]],"position":[0.5,0],
        "states":[{"name":"x","frames":[0],"ease":0},{"name":"y","frames":[1],"ease":0}],"next":[{"from":"x","on":"select","to":"y"}]}]})");
    auto green = [](const Preview& p) {
      int n = 0;
      for (size_t i = 0; i < p.pbgra.size(); i += 4) n += p.pbgra[i + 1] > 150 && p.pbgra[i + 2] < 80 && p.pbgra[i] < 80;
      return n;
    };
    CandidateRenderer r(L"", cache);
    Preview p;
    auto draw = [&] { return r.RenderPreview(c, user, 144, false, Sample(), p) && !p.scene_failed; };
    CHECK(draw() && green(p) == 0);
    r.HoldPreview(1, 0, 1);
    CHECK(draw() && green(p) > 50);
    r.HoldPreview(1, 0, -1);
    CHECK(draw() && green(p) == 0);
    r.PlayPreview(1);
    CHECK(draw());
    Sleep(60);
    CHECK(draw() && green(p) > 50);
    cache->scenes.SetDraft("", "");
  }

  // 空白场景：颜色跟随配色和深浅色，底板和选中框与普通样式相同；改了配色立即跟上
  {
    const std::string blank = R"({"version":1,"name":"b","colors":"user","materials":{"a":{"base":"#FCFCFD","roughness":1},"b":{"base":"#E0EEFF","roughness":1}},
      "slots":{"panel":{"material":"a","elevation":5},"selected":{"material":"b"}},"ambient":{"intensity":1}})";
    cache->scenes.SetDraft("my-blank-abc123", blank);
    AppearanceConfig c;
    c.theme = tip::ThemeMode::kCustom;
    c.panel_bg = 0x406040FF, c.highlight_bg = 0xA04020FF, c.text = 0xFFF0E0FF, c.highlight_text = 0x102030FF;
    AppearanceConfig light, dark, custom = c;
    light.theme = tip::ThemeMode::kLight, dark.theme = tip::ThemeMode::kDark;
    for (AppearanceConfig v : {light, dark, custom, light}) {
      Preview flat, scene;
      v.shadow_mode = tip::ShadowMode::kNone;
      CHECK(preview(v, flat));
      v.scene_theme = "my-blank-abc123";
      CHECK(preview(v, scene) && !scene.scene_failed && !scene.animated);
      CHECK(scene.panel_w == flat.panel_w && scene.panel_h == flat.panel_h);
      int off = 0, total = 0;
      for (int y = 3; y < flat.panel_h - 3; ++y) {
        for (int x = 3; x < flat.panel_w - 3; ++x, ++total) {
          const uint8_t* a = &flat.pbgra[(static_cast<size_t>(y + flat.panel_y) * flat.full_w + x + flat.panel_x) * 4];
          const uint8_t* b = &scene.pbgra[(static_cast<size_t>(y + scene.panel_y) * scene.full_w + x + scene.panel_x) * 4];
          for (int k = 0; k < 4; ++k) {
            if (std::abs(a[k] - b[k]) > 2) { ++off; break; }
          }
        }
      }
      std::printf("blank vs plain: %d of %d px differ\n", off, total);
      CHECK(off * 200 < total);  // 只有选中框圆角的边缘可以略有出入
    }
    cache->scenes.SetDraft("", "");
  }

  // 光影超出画面上限：裁掉外圈，候选框本身照样完整画出来
  auto surface = std::make_unique<render::Surface>();
  {
    protocol::SnapshotResponse nine = Sample();
    for (int i = 5; i < 9; ++i) {
      nine.candidates.push_back(nine.candidates[static_cast<size_t>(i) - 4]);
      nine.candidates.back().label = std::to_string(i + 1);
    }
    const std::string start = R"({"version":1,"name":"big","materials":{"a":{"base":"#305080"},"b":{"base":"#C0D0E0"}},
      "slots":{"panel":{"material":"a","elevation":5},"selected":{"material":"b"}},"ambient":{"intensity":0.8})";
    WriteText(scenes / "small.json", start + "}");
    WriteText(scenes / "big.json", start + R"(,"halos":[{"size":[2.5,2.5],"color":"#FFFFFF","opacity":0.5}],"rings":[{"size":[1.1,1.3],"color":"#FFFFFF"}]})");
    for (UINT dpi : {96u, 240u, 384u}) {
      Preview bare, big;
      AppearanceConfig c;
      c.vertical = true;
      CandidateRenderer r(L"", cache);
      c.scene_theme = "small";
      CHECK(r.RenderPreview(c, user, dpi, false, nine, bare) && !bare.scene_failed && !bare.clipped);
      c.scene_theme = "big";
      CHECK(r.RenderPreview(c, user, dpi, false, nine, big) && !big.scene_failed && regions_ok(big));
      CHECK(big.panel_w == bare.panel_w && big.panel_h == bare.panel_h);
      CHECK(static_cast<size_t>(big.full_w) * big.full_h <= render::kPixels);
      CHECK(big.clipped == (dpi == 384));
      std::printf("big halo %u dpi: %dx%d panel %dx%d clipped=%d\n", dpi, big.full_w, big.full_h, big.panel_w, big.panel_h, big.clipped);
      Dump("big_" + std::to_string(dpi), big.full_w, big.full_h, big.pbgra.data());
    }
    WriteText(temp / "suzu_appearance.json", R"({"layout":"vertical","scene_theme":"big"})");
    CandidateRenderer r(user, cache);
    render::Layout big{};
    std::vector<uint8_t> shown;
    CHECK(r.Draw(*surface, 5, {384, 0, 3840}, nine));
    DWORD last = 0;
    CHECK(render::Copy(*surface, last, 5, big, [&](UINT w, UINT h) {
      shown.resize(static_cast<size_t>(w) * h * 4);
      return static_cast<void*>(shown.data());
    }));
    CHECK(big.width * big.height > render::kPixels * 9 / 10 && big.width * big.height <= render::kPixels);
  }

  // 候选窗的绘制入口：共享内存、中英提示、动画定时器、跨连接复用
  auto write_config = [&](const std::string& id) {
    WriteText(temp / "suzu_appearance.json", "{\"theme\":\"light\",\"scene_theme\":\"" + id + "\"}");
  };
  auto read = [&](uint32_t id, std::vector<uint8_t>& px, render::Layout& l) {
    DWORD last = 0;
    return render::Copy(*surface, last, id, l, [&](UINT w, UINT h) {
      px.resize(static_cast<size_t>(w) * h * 4);
      return static_cast<void*>(px.data());
    });
  };
  std::vector<uint8_t> px;
  render::Layout l{};
  for (const char* id : {"paper_light", "crystal", "celestial_orrery", "liquid_prism"}) {
    write_config(id);
    CandidateRenderer r(user, cache);
    CHECK(r.Draw(*surface, 9, {144, 1, 3840}, {}) && read(9, px, l));
    Dump(std::string("toast_") + id, l.width, l.height, px.data());
  }
  // 浅色字配浅色底：候选字照背景图配的颜色搬到提示框上会看不见，这里要换成深色
  for (const char* scene_id : {"", "paper_light"}) {
    WriteText(temp / "suzu_appearance.json", std::string(R"({"theme":"custom","scene_theme":")") + scene_id +
              R"(","color_panel_bg":"#FFFFFF","color_text":"#FAFAFA","color_highlight_text":"#FFFFFF","color_preedit":"#FFFFFF"})");
    CandidateRenderer r(user, cache);
    for (UINT mode : {1u, 2u}) {
      CHECK(r.Draw(*surface, 20 + mode, {144, mode, 3840}, {}) && read(20 + mode, px, l));
      int dark = 0;
      for (UINT y = l.top + 4; y < l.height - l.bottom - 4; ++y) {
        for (UINT x = l.left + 4; x < l.width - l.right - 4; ++x) {
          const uint8_t* p = &px[(static_cast<size_t>(y) * l.width + x) * 4];
          dark += p[3] > 200 && p[0] < 110 && p[1] < 110 && p[2] < 110;
        }
      }
      std::printf("toast contrast [%s] mode %u: %d dark px\n", scene_id, mode, dark);
      CHECK(dark > 20);
    }
  }
  // 用背景图的皮肤：提示框也画背景图，浅色字留在深色图上，不会变成白板
  {
    static const unsigned char kNavy[] = {  // 8×8 的 #101850
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x08, 0x08, 0x02, 0x00, 0x00, 0x00, 0x4b, 0x6d, 0x29,
        0xdc, 0x00, 0x00, 0x00, 0x11, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0x10, 0x90, 0x08, 0xc0,
        0x8a, 0x18, 0x86, 0x96, 0x04, 0x00, 0xa9, 0x6d, 0x1e, 0x01, 0xa2, 0xf6, 0xff, 0x6e, 0x00, 0x00,
        0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
    fs::create_directories(temp / "skins");
    std::ofstream(temp / "skins" / "navy.png", std::ios::binary)
        .write(reinterpret_cast<const char*>(kNavy), sizeof(kNavy));
    WriteText(temp / "suzu_appearance.json", R"({"theme":"custom","color_panel_bg":"#FFFFFF","color_text":"#FAFAFA",
      "background_image":"navy.png","background_fit":"fill"})");
    CandidateRenderer r(user, cache);
    int navy = 0, light = 0;
    for (int tries = 0; tries < 100 && navy == 0; ++tries) {  // 图片在后台解码
      CHECK(r.Draw(*surface, 30 + tries, {144, 2, 3840}, {}) && read(30 + tries, px, l));
      navy = light = 0;
      for (size_t i = 0; i < px.size(); i += 4) {
        navy += px[i + 3] == 255 && px[i] == 0x50 && px[i + 1] == 0x18 && px[i + 2] == 0x10;
        light += px[i + 3] == 255 && px[i] > 200 && px[i + 1] > 200 && px[i + 2] > 200;
      }
      MSG msg;
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
      if (navy == 0) Sleep(10);
    }
    Dump("toast_image", l.width, l.height, px.data());
    const int area = static_cast<int>((l.width - l.left - l.right) * (l.height - l.top - l.bottom));
    std::printf("toast image: navy %d light %d of %d\n", navy, light, area);
    CHECK(navy > area / 2 && light > 20 && light < area / 4);
  }
  // 中英提示的字在面板正中：两次绘制只有字不同，不同的像素就是笔画。
  // 没有整块底板的主题把提示画成选中卡片，字要随卡片一起抬起
  WriteText(scenes / "lifted.json", R"({"version":1,"name":"lifted","materials":{"a":{"base":"#305080"}},
    "slots":{"selected":{"material":"a","lift":4}},"ambient":{"intensity":0.8}})");
  for (const auto& [id, lift_dp] : {std::pair{"paper_light", 0.0}, std::pair{"lifted", 4.0}}) {
    write_config(id);
    for (uint32_t dpi : {96u, 144u, 192u}) {
      CandidateRenderer r(user, cache);
      std::vector<uint8_t> zh, en;
      CHECK(r.Draw(*surface, 11, {dpi, 1, 3840}, {}) && read(11, zh, l));
      CHECK(r.Draw(*surface, 12, {dpi, 2, 3840}, {}) && read(12, en, l) && zh.size() == en.size());
      int x0 = 1 << 20, y0 = x0, x1 = -1, y1 = -1;
      for (int y = 0; y < static_cast<int>(l.height); ++y) {
        for (int x = 0; x < static_cast<int>(l.width); ++x) {
          const size_t i = (static_cast<size_t>(y) * l.width + x) * 4;
          if (std::abs(zh[i] - en[i]) + std::abs(zh[i + 1] - en[i + 1]) + std::abs(zh[i + 2] - en[i + 2]) < 90) continue;
          x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
      }
      const double dx = (x0 + x1 + 1) * 0.5 - (l.left + (l.width - l.left - l.right) * 0.5);
      const double dy = (y0 + y1 + 1) * 0.5 - (l.top + (l.height - l.top - l.bottom) * 0.5 - std::round(lift_dp * dpi / 96.0));
      std::printf("toast %s %u dpi: ink offset %.1f, %.1f px\n", id, dpi, dx, dy);
      CHECK(x1 > x0 && std::fabs(dx) <= 1.0 && std::fabs(dy) <= 1.0);
    }
  }
  write_config("frosted_glass");
  {
    CandidateRenderer r(user, cache);
    CHECK(r.Draw(*surface, 1, {192, 0, 3840}, Sample()) && r.MayAnimate());
    CHECK(read(1, px, l));
    // 会动的主题由定时器继续出帧，画布大小不变
    const DWORD seq = surface->sequence;
    const auto start = std::chrono::steady_clock::now();
    while (Ms(start) < 1000) {
      MsgWaitForMultipleObjectsEx(0, nullptr, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
      MSG m;
      while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    }
    const double fps = (surface->sequence - seq) / 2 * 1000.0 / Ms(start);
    std::printf("animation %.1f fps\n", fps);
    CHECK(fps > 24 && fps < 40);
    render::Layout l2{};
    CHECK(read(1, px, l2) && l2.width == l.width && l2.height == l.height && l2.left == l.left && l2.top == l.top);
    CHECK(r.Draw(*surface, 2, {192, 1, 3840}, {}) && !r.MayAnimate());
    CHECK(read(2, px, l));
    Dump("toast_frosted_glass", l.width, l.height, px.data());
  }
  // 候选窗大小：放大 1.5 倍与屏幕缩放大 1.5 倍画得一样，中英提示也跟着；改了文件下一次画就生效；预览不受影响
  for (const char* id : {"", "paper_light"}) {
    write_config(id);
    const std::wstring prefs = (temp / "input_prefs.json").wstring();
    std::vector<uint8_t> zoomed, bigger;
    render::Layout a{}, b{};
    WriteText(prefs, R"({"windowScale":1.5})");
    CandidateRenderer r(user, cache, prefs), same(user, cache);
    for (UINT toast : {0u, 1u}) {
      CHECK(r.Draw(*surface, 90, {96, toast, 3840}, Sample()) && read(90, zoomed, a));
      CHECK(same.Draw(*surface, 91, {144, toast, 3840}, Sample()) && read(91, bigger, b));
      CHECK(a.width == b.width && a.height == b.height && zoomed == bigger);
    }
    Sleep(300);
    WriteText(prefs, R"({"windowScale":0.7})");
    CHECK(r.Draw(*surface, 92, {96, 0, 3840}, Sample()) && read(92, zoomed, a));
    CHECK(same.Draw(*surface, 93, {96, 0, 3840}, Sample()) && read(93, bigger, b));
    const double ratio = double(a.width - a.left - a.right) / (b.width - b.left - b.right);
    std::printf("window scale 0.7 [%s]: panel width ratio %.3f\n", id, ratio);
    CHECK(ratio > 0.67 && ratio < 0.74);
    Preview mine, normal;
    CHECK(r.RenderPreview({}, user, 96, false, Sample(), mine) && same.RenderPreview({}, user, 96, false, Sample(), normal));
    CHECK(mine.panel_w == normal.panel_w && mine.pbgra == normal.pbgra);
  }
  // 自定义文字标记：候选窗缩到 0.7 倍时字还是原来的大小，内置标记之外的字才走这条路
  {
    write_config("");
    const std::wstring prefs = (temp / "input_prefs.json").wstring();
    protocol::SnapshotResponse s = Sample();
    s.preedit.clear();
    s.candidates.resize(1);
    s.candidates[0].comment = "AI";
    // 标记画出的墨迹高度：与没有标记的同一画面相比，右侧多出来的部分
    auto ink = [&](const char* scale, bool known) {
      WriteText(prefs, scale);
      suzu::win::CustomMarks::Set(known ? std::vector<std::string>{"AI"} : std::vector<std::string>{});
      std::vector<uint8_t> px2;
      render::Layout a{};
      CandidateRenderer r(user, cache, prefs);
      if (!r.Draw(*surface, 94, {192, 0, 3840}, s) || !read(94, px2, a)) return -1;
      const int left = a.left, right = a.width - a.right, top = a.top, bottom = a.height - a.bottom;
      // 从右往左找第一段有字的列（标记的最后一个字母 I），量它的高度
      const auto bg = [&](int x, int y) { return &px2[(static_cast<size_t>(y) * a.width + x) * 4]; };
      int y0 = 1 << 20, y1 = -1, seen = 0;
      for (int x = right - 8; x > (left + right) / 2; --x) {
        bool any = false;
        const uint8_t* base = bg(x, top + (bottom - top) / 6 + 4);
        for (int y = top + (bottom - top) / 6 + 4; y < bottom - (bottom - top) / 6 - 4; ++y) {
          const uint8_t* p = bg(x, y);
          if (std::abs(p[0] - base[0]) + std::abs(p[1] - base[1]) + std::abs(p[2] - base[2]) > 90) {
            any = true, y0 = std::min(y0, y), y1 = std::max(y1, y);
          }
        }
        if (any) ++seen;
        else if (seen > 0) break;
      }
      return y1 - y0 + 1;
    };
    const int full = ink(R"({"windowScale":1})", true), kept = ink(R"({"windowScale":0.7})", true),
              shrunk = ink(R"({"windowScale":0.7})", false);
    suzu::win::CustomMarks::Set({});
    std::printf("custom mark ink: 1.0 %d, 0.7 %d, 0.7 as plain comment %d px\n", full, kept, shrunk);
    CHECK(full > 8 && std::abs(kept - full) <= 1 && shrunk < full * 0.85);
  }
  // 发光只加在字的周围，字本身不变；选中的候选用自己的一组。场景接管文字时也一样
  for (const char* id : {"", "still_glow"}) {
    WriteText(scenes / "still_glow.json", R"({"version":1,"name":"s","transitions":{"select":{"style":"slide"}},"materials":{"a":{"base":"#101010"},"b":{"base":"#000000"}},
      "slots":{"panel":{"material":"a"},"selected":{"material":"b"}},"text":{"text":"#FFFFFF","selected":"#FFFFFF"},"ambient":{"intensity":1}})");
    auto draw = [&](const std::string& more, std::vector<uint8_t>& out) {
      WriteText(temp / "suzu_appearance.json", std::string(R"({"theme":"dark","scene_theme":")") + id + "\"" + more + "}");
      CandidateRenderer r(user, cache);
      return r.Draw(*surface, 80, {144, 0, 3840}, Sample(1)) && read(80, out, l);
    };
    std::vector<uint8_t> bare, both;
    CHECK(draw("", bare) && draw(R"(,"highlight_text_glow_color":"#FF0000","highlight_text_glow_strength":2)", both));
    CHECK(bare.size() == both.size());
    int glowing = 0, dimmed = 0, first = 1 << 20, last = -1;
    for (size_t i = 0; i < both.size(); i += 4) {
      if (std::memcmp(&bare[i], &both[i], 4) == 0) continue;
      const int x = static_cast<int>(i / 4 % l.width);
      first = std::min(first, x), last = std::max(last, x);
      glowing += both[i + 2] > bare[i + 2] + 40;
      dimmed += bare[i] > 250 && bare[i + 1] > 250 && both[i + 1] < 230;  // 笔画中间仍是白的
    }
    std::printf("glow [%s] red %d dimmed %d x %d..%d of %u\n", id, glowing, dimmed, first, last, l.width);
    Dump(std::string("glow_") + (*id ? "scene" : "plain"), l.width, l.height, both.data());
    CHECK(glowing > 200 && dimmed == 0 && last - first < static_cast<int>(l.width) / 3);
  }

  // 换选动画：炼金工坊自己会灌液，另外两套和一套静止的底板配上动效
  {
    auto pump = [&](int ms) {
      const DWORD seq = surface->sequence;
      const auto start = std::chrono::steady_clock::now();
      while (Ms(start) < ms) {
        MsgWaitForMultipleObjectsEx(0, nullptr, 5, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
      }
      return static_cast<int>((surface->sequence - seq) / 2);
    };
    auto with = [&](const char* from, const char* id, const char* select) {
      std::ifstream f(scenes / (std::string(from) + ".json"), std::ios::binary);
      std::string s{std::istreambuf_iterator<char>(f), {}};
      s.insert(s.find('{') + 1, std::string(R"("transitions":{"select":)") + select + "},");
      WriteText(scenes / (std::string(id) + ".json"), s);
    };
    WriteText(scenes / "still_base.json", R"({"version":1,"name":"s","materials":{"a":{"base":"#203040"},"b":{"base":"#F0E0A0"}},
      "slots":{"panel":{"material":"a"},"selected":{"material":"b"}},"text":{"text":"#FFFFFF","selected":"#000000"},"ambient":{"intensity":1}})");
    with("still_base", "still_jump", R"({"style":"jump"})");
    with("still_base", "still_slide", R"({"style":"slide","duration":0.4})");
    with("celestial_orrery", "orrery_glow", R"({"style":"glow","rise":0.2,"fade":0.4})");
    with("frosted_glass", "glass_slide", R"({"style":"slide","duration":0.4})");
    struct Case { const char* id; bool settles, live; };
    for (const Case& c : {Case{"alchemy", false, true}, {"orrery_glow", true, true}, {"glass_slide", true, true},
                          {"still_slide", true, false}, {"still_jump", false, false}}) {
      WriteText(temp / "suzu_appearance.json", std::string(R"({"theme":"light","decorations_enabled":false,"scene_theme":")") + c.id + "\"}");
      CandidateRenderer r(user, cache);
      std::vector<uint8_t> still, first, mid, end;
      render::Layout a{};
      CHECK(r.Draw(*surface, 60, {144, 0, 3840}, Sample(0)) && read(60, still, a) && r.MayAnimate() == c.live);
      Dump(std::string("move_") + c.id + "_0", a.width, a.height, still.data());
      if (!c.live) CHECK(pump(100) == 0);
      const render::Reach reach = surface->reach;
      std::printf("%-12s reach %d,%d,%d,%d\n", c.id, reach.left, reach.top, reach.right, reach.bottom);
      const bool juts = reach.left > 0 || reach.top > 0 || reach.right > 0 || reach.bottom > 0;
      if (std::string(c.id) == "alchemy") CHECK(juts);
      if (!c.live) CHECK(!juts);
      CHECK(r.Draw(*surface, 61, {144, 0, 3840}, Sample(2)) && read(61, first, l));
      CHECK(r.MayAnimate() == (c.settles || c.live));
      const int frames = pump(150);
      CHECK(read(61, mid, l) && l.width == a.width && l.height == a.height);
      Dump(std::string("move_") + c.id + "_1", l.width, l.height, mid.data());
      pump(600);
      CHECK(read(61, end, l));
      Dump(std::string("move_") + c.id + "_2", l.width, l.height, end.data());
      std::printf("%-12s %d frames in 150 ms\n", c.id, frames);
      if (c.settles) {
        CHECK(frames >= 6 && mid != first && mid != end);
        CHECK(r.MayAnimate() == c.live);
      }
      if (!c.live) CHECK(pump(150) == 0);  // 到位后停表
    }
    // 到位后，滑动与直接跳过去的画面只在文字边缘略有出入：文字颜色、位置都没变
    std::vector<uint8_t> px2[2];
    for (int i : {0, 1}) {
      WriteText(temp / "suzu_appearance.json", std::string(R"({"theme":"light","scene_theme":")") + (i ? "still_slide" : "still_jump") + "\"}");
      CandidateRenderer r(user, cache);
      CHECK(r.Draw(*surface, 70 + i, {144, 0, 3840}, Sample(1)) && read(70 + i, px2[i], l));
    }
    CHECK(px2[0].size() == px2[1].size());
    int off = 0;  // 交给场景的文字没有 ClearType 彩边，只比亮度
    const auto luma = [](const uint8_t* c) { return 0.0722 * c[0] + 0.7152 * c[1] + 0.2126 * c[2]; };
    for (size_t i = 0; i < px2[0].size(); i += 4) off += std::fabs(luma(&px2[0][i]) - luma(&px2[1][i])) > 48;
    std::printf("slide at rest vs jump: %d of %zu px differ\n", off, px2[0].size() / 4);
    CHECK(static_cast<size_t>(off) * 200 < px2[0].size() / 4);
  }
  write_config("live_none");
  {
    CandidateRenderer r(user, cache);
    CHECK(r.Draw(*surface, 3, {192, 0, 3840}, Sample()) && !r.MayAnimate());
  }

  // 收起不久又弹出（新连接）时部件接着上次的状态，换过主题就从头来
  WriteText(scenes / "keeps.json", R"({"version":1,"name":"接续","materials":{"a":{"base":"#101014","lit":false}},"slots":{"panel":{"material":"a"}},
    "halos":[{"color":"#00FF00","position":[0.5,0.5],"diameter":60,"opacity":1,"states":[{"name":"a","opacity":0},{"name":"b"}],"next":[{"from":"a","on":"select","to":"b"}]}]})");
  {
    uint32_t req = 80;
    auto green = [&](std::initializer_list<int> picks) {
      CandidateRenderer r(user, cache);
      for (int k : picks) {
        if (!r.Draw(*surface, ++req, {144, 0, 3840}, Sample(k))) return -1;
      }
      Sleep(300);
      if (!r.Draw(*surface, ++req, {144, 0, 3840}, Sample(*(picks.end() - 1))) || !read(req, px, l)) return -1;
      int n = 0;
      for (size_t i = 0; i < px.size(); i += 4) n += px[i + 1] > px[i] + 60 && px[i + 1] > px[i + 2] + 60;
      return n;
    };
    write_config("keeps");
    const int before = green({0}), fired = green({0, 1}), resumed = green({1});
    std::printf("resume: %d, %d, %d green px\n", before, fired, resumed);
    CHECK(before == 0 && fired > 100 && resumed > 100);
    write_config("live_none");
    CHECK(green({0}) == 0);
    write_config("keeps");
    CHECK(green({1}) == 0);
  }

  // 耗时：200% 缩放，每次换选中项（几何重算）；含文字绘制与写入共享内存
  std::vector<std::string> ids{""};
  for (const auto& e : fs::directory_iterator(themes)) {
    if (e.path().extension() == ".json") ids.push_back(e.path().stem().string());
  }
  for (const std::string& id : ids) {
    write_config(id);
    std::vector<double> open, move;
    uint32_t req = 100;
    for (int i = 0; i < 12; ++i) {  // 每次上屏后重新打开候选窗都是新连接
      CandidateRenderer r(user, cache);
      auto t = std::chrono::steady_clock::now();
      CHECK(r.Draw(*surface, ++req, {192, 0, 3840}, Sample()));
      open.push_back(Ms(t));
      for (int k = 1; k < 5; ++k) {
        t = std::chrono::steady_clock::now();
        CHECK(r.Draw(*surface, ++req, {192, 0, 3840}, Sample(k)));
        move.push_back(Ms(t));
      }
    }
    CHECK(read(req, px, l));
    std::sort(open.begin(), open.end());
    std::sort(move.begin(), move.end());
    std::printf("%-14s %4ux%-3u open p50=%.1fms max=%.1fms  select p50=%.1fms p95=%.1fms\n",
                id.empty() ? "(plain)" : id.c_str(), l.width, l.height, open[6], open.back(),
                move[move.size() / 2], move[move.size() * 95 / 100]);
  }
  fs::remove_all(temp, ec);
  return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc < 3) return 2;
  if (argc > 3) g_dump = argv[3];
  if (FAILED(CoInitialize(nullptr))) return 2;
  const int rc = Run(argv[1], argv[2]);
  CoUninitialize();
  return rc;
}
