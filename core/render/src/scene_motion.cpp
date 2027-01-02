#include "suzu/render/scene_motion.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string_view>

#include "json_reader.h"
#include "scene_linear.h"
#include "suzu/render/scene_clearance.h"
#include "suzu/render/pixel_rig.h"
#include "suzu/render/scene_theme.h"

namespace suzu::render {

float Ease(SceneSelectFeel feel, float t) noexcept {
  t = std::clamp(t, 0.0f, 1.0f);
  const float u = 1.0f - t;
  switch (feel) {
    case SceneSelectFeel::kSmooth:
      return 1.0f - u * u * u;
    case SceneSelectFeel::kSnappy:
      return 1.0f - u * u * u * u * u;
    case SceneSelectFeel::kBounce: {
      // 轻弹：末段极轻微过冲后回正
      constexpr float c1 = 1.1f;
      constexpr float c3 = c1 + 1.0f;
      const float x = t - 1.0f;
      return 1.0f + c3 * x * x * x + c1 * x * x;
    }
  }
  return t;
}

namespace {

using json::Value;

constexpr float kEps = 0.25f;
constexpr float kPartTurn = 0.5f;  // 部件响应一次换选用时，秒

bool SameRect(const RectF& a, const RectF& b) noexcept {
  return std::fabs(a.left - b.left) <= kEps && std::fabs(a.top - b.top) <= kEps &&
         std::fabs(a.right - b.right) <= kEps && std::fabs(a.bottom - b.bottom) <= kEps;
}

float Lerp(float a, float b, float t) noexcept { return a + (b - a) * t; }

// 亮一下的包络：前 25% 快速冲峰，后 75% 柔顺回落
float PulseEnvelope(float t) noexcept {
  t = std::clamp(t, 0.0f, 1.0f);
  if (t <= 0.0f || t >= 1.0f) return 0.0f;
  if (t < 0.25f) return t / 0.25f;
  const float u = (1.0f - t) / 0.75f;
  return u * std::sqrt(u);
}

void HashBytes(uint64_t& h, const void* data, size_t n) noexcept {
  const auto* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 1099511628211ULL;
  }
}

// 候选列表内容签名：只看候选文字和缩放（高亮加粗会微调画布宽度，不算换了一批候选）
uint64_t ContentHash(const DisplayList& list, float dpi_scale) noexcept {
  uint64_t h = 14695981039346656037ULL;
  const int scale_q = static_cast<int>(std::lround(dpi_scale * 100.0f));
  HashBytes(h, &scale_q, sizeof(scale_q));
  HashBytes(h, list.text_pool.data(), list.text_pool.size());
  return h;
}

const DrawCommand* FindHighlight(const DisplayList& list) noexcept {
  for (const DrawCommand& c : list.commands) {
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight && c.selected) {
      return &c;
    }
  }
  return nullptr;
}

bool CheckKeys(const Value& v, const std::string& where, std::initializer_list<const char*> allowed,
               std::string& error) {
  if (!v.Is(Value::Kind::kObject)) {
    error = where + ": expected object";
    return false;
  }
  for (const auto& kv : v.object) {
    if (std::none_of(allowed.begin(), allowed.end(), [&](const char* k) { return kv.first == k; })) {
      error = where + ": unknown key '" + kv.first + "'";
      return false;
    }
  }
  return true;
}

bool ReadNum(const Value& o, const std::string& where, const char* key, float lo, float hi, float& out,
             std::string& error) {
  const Value* v = o.Find(key);
  if (v == nullptr) return true;
  if (!v->Is(Value::Kind::kNumber)) {
    error = where + "." + key + ": expected number";
    return false;
  }
  const float n = static_cast<float>(v->number);
  if (n < lo || n > hi) {
    error = where + "." + key + ": out of range [" + std::to_string(lo) + ", " + std::to_string(hi) + "]";
    return false;
  }
  out = n;
  return true;
}

// 点 (px, py) 到圆角矩形的有符号距离：内部 < 0，边界 = 0，外部 > 0
float RoundedRectSdf(float px, float py, const RectF& r, float radius) noexcept {
  const float cx = (r.left + r.right) * 0.5f;
  const float cy = (r.top + r.bottom) * 0.5f;
  const float hx = std::max(0.0f, (r.right - r.left) * 0.5f);
  const float hy = std::max(0.0f, (r.bottom - r.top) * 0.5f);
  const float rad = std::clamp(radius, 0.0f, std::min(hx, hy));
  const float qx = std::fabs(px - cx) - (hx - rad);
  const float qy = std::fabs(py - cy) - (hy - rad);
  const float ox = std::max(qx, 0.0f);
  const float oy = std::max(qy, 0.0f);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rad;
}

void ScaleElementIntensity(SceneElement& e, float k) noexcept {
  k = std::clamp(k, 0.0f, 1.0f);
  e.presence = k;
  e.material.opacity *= k;
  EachGlow(e.material, [k](LinearColor& c) { c = LinearColor{c.r * k, c.g * k, c.b * k}; });
  e.outline.opacity *= k;
  e.outline.bloom *= k;
}

// 文字按哪个圆角分选中没选中：四角不同时取最小的，字不会在直角里被切掉
float TextCorner(const SceneElement& e) noexcept { return e.split ? *std::min_element(e.corners.begin(), e.corners.end()) : e.corner; }

void ApplyPulse(SceneElement& e, const SceneSelectPulse& p, float k) noexcept {
  if (!(k > 0.0f)) return;
  if (p.outline_bloom > 0.0f && (e.outline.width > 0.0f || e.outline.segmented)) {
    e.outline.bloom = std::min(8.0f, e.outline.bloom + p.outline_bloom * k);
  }
  if (p.glow > 0.0f) {
    const auto pick = [](const LinearColor& em, const LinearColor& base) {
      const float em_max = std::max({em.r, em.g, em.b});
      if (em_max > 1e-3f) return LinearColor{em.r / em_max, em.g / em_max, em.b / em_max};
      const float b_max = std::max({base.r, base.g, base.b});
      if (b_max > 1e-3f) return LinearColor{base.r / b_max, base.g / b_max, base.b / b_max};
      return LinearColor{1.0f, 1.0f, 1.0f};
    };
    const float add = p.glow * k;
    const LinearColor tint = pick(e.material.emission, e.material.base);
    e.material.emission.r += tint.r * add;
    e.material.emission.g += tint.g * add;
    e.material.emission.b += tint.b * add;
    if (e.material.gradient) {
      const LinearColor tint_end = pick(e.material.emission_end, e.material.base_end);
      e.material.emission_end.r += tint_end.r * add;
      e.material.emission_end.g += tint_end.g * add;
      e.material.emission_end.b += tint_end.b * add;
      for (size_t i = 0; i < static_cast<size_t>(e.material.stops); ++i) {
        LinearColor& glow = e.material.stop_glow[i];
        const LinearColor c = pick(glow, e.material.stop_base[i]);
        glow = LinearColor{glow.r + c.r * add, glow.g + c.g * add, glow.b + c.b * add};
      }
    }
  }
  if (p.scale > 0.0f) {
    const float s = p.scale * k;
    const float dx = e.rect.Width() * s * 0.5f;
    const float dy = e.rect.Height() * s * 0.5f;
    e.rect.left -= dx;
    e.rect.right += dx;
    e.rect.top -= dy;
    e.rect.bottom += dy;
    const float most = std::max(0.0f, e.rect.Height() * 0.5f);
    e.corner = std::min(e.corner, most);
    for (float& c : e.corners) c = std::min(c, most);
  }
}

// 过渡中的卡片次序：选中那格也垫一张普通底框（排版不画，选中框没到位时会空着），选中框最后画，
// 否则往左换时会被后面几格的底框盖住
void ArrangeCards(DisplayList& list) {
  const auto card = [](const DrawCommand& c) { return c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight; };
  auto& all = list.commands;
  const auto chosen = std::find_if(all.begin(), all.end(), [&](const DrawCommand& c) { return card(c) && c.selected; });
  const auto normal = std::find_if(all.begin(), all.end(), [&](const DrawCommand& c) { return card(c) && !c.selected; });
  if (chosen == all.end() || normal == all.end()) return;
  const DrawCommand top = *chosen;
  *chosen = *normal;
  chosen->rect = top.rect;
  const auto last = std::find_if(all.rbegin(), all.rend(), card);
  all.insert(last.base(), top);
}

}  // namespace

void SceneMotionState::Reset() noexcept {
  ResetSelect();
  reactions.Reset();
}

void SceneMotionState::Suspend(double now) noexcept {
  const double left = last_time_ >= 0.0 ? std::max(last_time_, now) : left_;
  const float turns = turns_to_;
  ResetSelect();
  turns_from_ = turns_ = turns_to_ = turns, left_ = left;
  reactions.Suspend(now);
}

void SceneMotionState::ResetSelect() noexcept {
  last_time_ = -1.0;
  content_hash_ = 0;
  has_rect_ = false;
  active_ = false;
  progress_ = 1.0f;
  glow_level_ = 1.0f;
  trail_count_ = 0;
  pulse_active_ = false;
  pulse_progress_ = 1.0f;
  turns_from_ = turns_ = turns_to_ = 0.0f, turns_progress_ = 1.0f;
  left_ = -1.0;
}

bool SceneMotionState::Step(const DisplayList& list, const SceneTheme& theme, float dpi_scale,
                            double elapsed_s, bool reduced_motion, Output& out) noexcept {
  out = Output{};
  const SceneSelectTransition& sel = theme.transitions.select;
  if (!sel.Active()) {
    ResetSelect();
    return false;
  }
  const DrawCommand* hl = FindHighlight(list);
  if (hl == nullptr) {
    active_ = false;
    has_rect_ = false;
    trail_count_ = 0;
    pulse_active_ = false;
    return false;
  }

  if (left_ >= 0.0) {
    if (elapsed_s < left_ || elapsed_s - left_ > kSceneKeep) turns_from_ = turns_ = turns_to_ = 0.0f;
    left_ = -1.0;
  }
  const uint64_t hash = ContentHash(list, dpi_scale);
  const double dt = last_time_ >= 0.0 ? (elapsed_s - last_time_) : 0.0;
  const bool typed = has_rect_ && hash != content_hash_;
  // 只有在过渡进行中卡住超过 snap_after 才直接到位；空闲很久后再换选仍应从当前位置起步
  const bool stalled = active_ && dt > static_cast<double>(sel.snap_after);
  const bool snap = !has_rect_ || reduced_motion || theme.transitions.speed <= 0.0f ||
                    !(dt > 0.0) || stalled || typed;

  bool style_active = false;
  if (snap) {
    from_rect_ = target_rect_ = current_rect_ = hl->rect;
    from_corner_ = target_corner_ = current_corner_ = hl->radius;
    progress_ = 1.0f;
    glow_level_ = 1.0f;
    trail_count_ = 0;
    pulse_active_ = false;
    pulse_progress_ = 1.0f;
  } else {
    const bool was_idle = !active_;
    const bool switched = !SameRect(target_rect_, hl->rect);
    const double step_dt = was_idle ? std::min(dt, 1.0 / 60.0) : dt;

    if (switched) {
      if (sel.style == SceneSelectStyle::kSlide) {
        from_rect_ = current_rect_;
        from_corner_ = current_corner_;
        target_rect_ = hl->rect;
        target_corner_ = hl->radius;
        progress_ = 0.0f;
      } else if (sel.style == SceneSelectStyle::kGlow) {
        // 把离开的旧选中框转入残辉列表
        if (glow_level_ > 0.001f) {
          int slot = -1;
          for (int i = 0; i < trail_count_; ++i) {
            if (SameRect(trails_[static_cast<size_t>(i)].rect, target_rect_)) {
              slot = i;
              break;
            }
          }
          if (slot < 0) {
            if (trail_count_ < kMaxTrails) {
              slot = trail_count_++;
            } else {
              // 覆盖最暗的一条残辉
              slot = 0;
              for (int i = 1; i < trail_count_; ++i) {
                if (trails_[static_cast<size_t>(i)].intensity < trails_[static_cast<size_t>(slot)].intensity) slot = i;
              }
            }
          }
          trails_[static_cast<size_t>(slot)] = Trail{target_rect_, target_corner_, glow_level_};
        }
        // 如果切回正在残辉中的旧候选，从它残留的亮度接着亮起，不跳黑
        float resume = 0.0f;
        for (int i = 0; i < trail_count_; ++i) {
          if (SameRect(trails_[static_cast<size_t>(i)].rect, hl->rect)) {
            resume = trails_[static_cast<size_t>(i)].intensity;
            trails_[static_cast<size_t>(i)] = trails_[static_cast<size_t>(--trail_count_)];
            break;
          }
        }
        target_rect_ = current_rect_ = hl->rect;
        target_corner_ = current_corner_ = hl->radius;
        glow_level_ = resume;
      } else {
        target_rect_ = current_rect_ = hl->rect;
        target_corner_ = current_corner_ = hl->radius;
      }
      if (sel.parts) turns_from_ = turns_, turns_to_ += 1.0f, turns_progress_ = 0.0f;
      if (sel.pulse.Active()) {
        pulse_active_ = true;
        pulse_progress_ = 0.0f;
      }
    } else if (target_corner_ != hl->radius) {  // 没换选，是设置里改了圆角
      target_corner_ = hl->radius;
      if (sel.style != SceneSelectStyle::kSlide || progress_ >= 1.0f) current_corner_ = target_corner_;
    }

    if (sel.style == SceneSelectStyle::kSlide) {
      if (progress_ < 1.0f) {
        const float dur = std::max(0.01f, sel.duration / theme.transitions.speed);
        progress_ = std::min(1.0f, progress_ + static_cast<float>(step_dt) / dur);
        if (progress_ >= 1.0f) {
          current_rect_ = target_rect_;
          current_corner_ = target_corner_;
        } else {
          const float e = Ease(sel.feel, progress_);
          current_rect_ = RectF{
              Lerp(from_rect_.left, target_rect_.left, e),
              Lerp(from_rect_.top, target_rect_.top, e),
              Lerp(from_rect_.right, target_rect_.right, e),
              Lerp(from_rect_.bottom, target_rect_.bottom, e),
          };
          const float max_r = std::max(0.0f, current_rect_.Height() * 0.5f);
          current_corner_ = std::clamp(Lerp(from_corner_, target_corner_, e), 0.0f, max_r);
          style_active = true;
        }
      }
    } else if (sel.style == SceneSelectStyle::kGlow) {
      if (glow_level_ < 1.0f) {
        const float rise = std::max(0.01f, sel.rise / theme.transitions.speed);
        glow_level_ = std::min(1.0f, glow_level_ + static_cast<float>(step_dt) / rise);
        if (glow_level_ < 1.0f) style_active = true;
      }
      const float fade = std::max(0.01f, sel.fade / theme.transitions.speed);
      int write = 0;
      for (int i = 0; i < trail_count_; ++i) {
        Trail t = trails_[static_cast<size_t>(i)];
        t.intensity -= static_cast<float>(step_dt) / fade;
        if (t.intensity > 0.001f) {
          trails_[static_cast<size_t>(write++)] = t;
          style_active = true;
        }
      }
      trail_count_ = write;
    }

    if (pulse_active_) {
      const float dur = std::max(0.01f, sel.pulse.duration / theme.transitions.speed);
      pulse_progress_ = std::min(1.0f, pulse_progress_ + static_cast<float>(step_dt) / dur);
      if (pulse_progress_ >= 1.0f) pulse_active_ = false;
    }
  }

  // 部件转到一半时接着打字也不跳，照样转完
  if (turns_progress_ < 1.0f) {
    const bool jump = reduced_motion || theme.transitions.speed <= 0.0f || stalled;
    turns_progress_ = jump ? 1.0f : std::min(1.0f, turns_progress_ + static_cast<float>(std::clamp(dt, 0.0, active_ ? 1.0 : 1.0 / 60.0)) * theme.transitions.speed / kPartTurn);
    turns_ = Lerp(turns_from_, turns_to_, Ease(sel.feel, turns_progress_));
  }

  active_ = style_active || pulse_active_ || turns_progress_ < 1.0f;
  has_rect_ = true;
  last_time_ = elapsed_s;
  content_hash_ = hash;

  out.has_highlight = true;
  out.rect = current_rect_;
  out.corner = current_corner_;
  out.intensity = sel.style == SceneSelectStyle::kGlow ? glow_level_ : 1.0f;
  out.pulse = pulse_active_ ? PulseEnvelope(pulse_progress_) : 0.0f;
  out.turns = turns_;
  out.trail_count = trail_count_;
  for (int i = 0; i < trail_count_; ++i) out.trails[static_cast<size_t>(i)] = trails_[static_cast<size_t>(i)];
  out.settling = active_;
  return true;
}

bool LoadSceneTransitions(const Value& root, SceneTransitions& out, std::string& error) {
  const Value* v = root.Find("transitions");
  if (v == nullptr) return true;
  if (!CheckKeys(*v, "transitions", {"select"}, error)) return false;
  out.present = true;
  const Value* sel = v->Find("select");
  if (sel == nullptr) return true;
  if (!CheckKeys(*sel, "transitions.select", {"style", "duration", "feel", "rise", "fade", "snap_after", "pulse", "tremor"}, error)) {
    return false;
  }
  if (const Value* st = sel->Find("style")) {
    if (!st->Is(Value::Kind::kString)) {
      error = "transitions.select.style: expected string";
      return false;
    }
    if (st->string == "jump") out.select.style = SceneSelectStyle::kJump;
    else if (st->string == "slide") out.select.style = SceneSelectStyle::kSlide;
    else if (st->string == "glow") out.select.style = SceneSelectStyle::kGlow;
    else {
      error = "transitions.select.style: expected 'jump', 'slide' or 'glow'";
      return false;
    }
  }
  if (const Value* fl = sel->Find("feel")) {
    if (!fl->Is(Value::Kind::kString)) {
      error = "transitions.select.feel: expected string";
      return false;
    }
    if (fl->string == "smooth") out.select.feel = SceneSelectFeel::kSmooth;
    else if (fl->string == "bounce") out.select.feel = SceneSelectFeel::kBounce;
    else if (fl->string == "snappy") out.select.feel = SceneSelectFeel::kSnappy;
    else {
      error = "transitions.select.feel: expected 'smooth', 'bounce' or 'snappy'";
      return false;
    }
  }
  if (!ReadNum(*sel, "transitions.select", "duration", 0.01f, 2.0f, out.select.duration, error) ||
      !ReadNum(*sel, "transitions.select", "rise", 0.01f, 2.0f, out.select.rise, error) ||
      !ReadNum(*sel, "transitions.select", "fade", 0.01f, 2.0f, out.select.fade, error) ||
      !ReadNum(*sel, "transitions.select", "snap_after", 0.0f, 5.0f, out.select.snap_after, error)) {
    return false;
  }
  if (const Value* p = sel->Find("pulse")) {
    if (!CheckKeys(*p, "transitions.select.pulse", {"duration", "outline_bloom", "glow", "scale"}, error)) {
      return false;
    }
    if (!ReadNum(*p, "transitions.select.pulse", "duration", 0.01f, 2.0f, out.select.pulse.duration, error) ||
        !ReadNum(*p, "transitions.select.pulse", "outline_bloom", 0.0f, 8.0f, out.select.pulse.outline_bloom, error) ||
        !ReadNum(*p, "transitions.select.pulse", "glow", 0.0f, 8.0f, out.select.pulse.glow, error) ||
        !ReadNum(*p, "transitions.select.pulse", "scale", 0.0f, 0.25f, out.select.pulse.scale, error)) {
      return false;
    }
  }
  if (const Value* q = sel->Find("tremor")) {
    if (!CheckKeys(*q, "transitions.select.tremor", {"amount", "flicker", "rate"}, error) ||
        !ReadNum(*q, "transitions.select.tremor", "amount", 0.0f, 4.0f, out.select.tremor.amount, error) ||
        !ReadNum(*q, "transitions.select.tremor", "flicker", 0.0f, 1.0f, out.select.tremor.flicker, error) ||
        !ReadNum(*q, "transitions.select.tremor", "rate", 0.5f, 20.0f, out.select.tremor.rate, error)) {
      return false;
    }
  }
  return true;
}

static bool BuildSelecting(const DisplayList& list, const SceneTheme& theme, float dpi_scale,
                          double elapsed_s, SceneMotionState& state, bool reduced_motion,
                          SceneFrame& out, size_t max_pixels, const SceneReactions* react) {
  const SceneSelectTransition& sel = theme.transitions.select;
  if (!sel.Active() || theme.pixel != nullptr) {
    state.ResetSelect();
    return BuildScene(list, theme, dpi_scale, elapsed_s, out, max_pixels, react);
  }
  SceneMotionState::Output m{};
  const bool moved = state.Step(list, theme, dpi_scale, elapsed_s, reduced_motion, m);
  const bool takes_text = sel.TakesText();
  if (!moved || !m.has_highlight) {
    if (!BuildScene(list, theme, dpi_scale, elapsed_s, out, max_pixels, react)) return false;
    out.settling = false;
    if (takes_text) {
      out.scene.text_slide.active = true;
      out.scene.text_slide.origin_x = out.origin_x;
      out.scene.text_slide.origin_y = out.origin_y;
      out.scene.text_slide.spot_count = 0;
    }
    return true;
  }

  DisplayList adjusted = list;
  if (m.settling) ArrangeCards(adjusted);
  float lift = 0.0f;
  for (DrawCommand& c : adjusted.commands) {
    if (c.kind == DrawOpKind::kFillRoundedRect && c.layer == RenderLayer::kHighlight && c.selected) {
      if (sel.style == SceneSelectStyle::kSlide) {
        c.rect = m.rect;
        c.radius = m.corner;
      }
      lift = SceneTextLift(theme, c, dpi_scale);
      break;
    }
  }
  if (!BuildScene(adjusted, theme, dpi_scale, elapsed_s, out, max_pixels, react)) return false;
  out.settling = m.settling;
  for (SceneModel& o : out.scene.models) o.rotation.y = std::fmod(o.rotation.y + o.react * m.turns, 6.2831853f);

  const RectF expected{
      m.rect.left + static_cast<float>(out.origin_x),
      m.rect.top - lift + static_cast<float>(out.origin_y),
      m.rect.right + static_cast<float>(out.origin_x),
      m.rect.bottom - lift + static_cast<float>(out.origin_y),
  };
  const int sel_idx = out.selected;
  if (sel_idx >= 0) {
    // 拷贝一份常态选中框作为残辉模板（在施加脉冲和缩放前）
    const SceneElement proto = out.scene.elements[static_cast<size_t>(sel_idx)];
    SceneElement& cur = out.scene.elements[static_cast<size_t>(sel_idx)];
    if (sel.style == SceneSelectStyle::kGlow && m.intensity < 1.0f) {
      ScaleElementIntensity(cur, m.intensity);
    }
    if (m.pulse > 0.0f) {
      ApplyPulse(cur, sel.pulse, m.pulse);
    }
    // 插入旧候选的残辉元素（放在当前选中框前面，不压过新选中）
    if (sel.style == SceneSelectStyle::kGlow && m.trail_count > 0) {
      std::vector<SceneElement> extras;
      extras.reserve(static_cast<size_t>(m.trail_count));
      for (int i = 0; i < m.trail_count; ++i) {
        const auto& tr = m.trails[static_cast<size_t>(i)];
        SceneElement e = proto;
        e.rect = RectF{
            tr.rect.left + static_cast<float>(out.origin_x),
            tr.rect.top - lift + static_cast<float>(out.origin_y),
            tr.rect.right + static_cast<float>(out.origin_x),
            tr.rect.bottom - lift + static_cast<float>(out.origin_y),
        };
        e.corner = tr.corner;
        ScaleElementIntensity(e, tr.intensity);
        extras.push_back(std::move(e));
      }
      out.scene.elements.insert(out.scene.elements.begin() + sel_idx, extras.begin(), extras.end());
    }
  }

  // 原地亮起时，跟着选中候选的灯和光晕与它一同亮起来，不抢在字的前面
  if (sel.style == SceneSelectStyle::kGlow && m.intensity < 1.0f) {
    for (SceneLight& l : out.scene.lights) {
      if (l.selected) l.color = LinearColor{l.color.r * m.intensity, l.color.g * m.intensity, l.color.b * m.intensity};
    }
    for (SceneHalo& h : out.scene.halos) {
      if (h.selected) h.opacity *= m.intensity, h.moving = true;
    }
  }

  // 微颤：选中框、里面的文字和跟着它的光晕一起动，一起明暗
  // 只有文字离开原处，底板、描边和光晕留在原地，跟着明暗
  TremorPose shake;
  int dx = 0, dy = 0;
  if (sel.tremor.Active() && !reduced_motion && theme.transitions.speed > 0.0f) {
    shake = TremorAt(sel.tremor, elapsed_s * theme.transitions.speed);
    dx = static_cast<int>(std::lround(shake.x * sel.tremor.amount * dpi_scale));
    dy = static_cast<int>(std::lround(shake.y * sel.tremor.amount * dpi_scale));
    if (sel_idx >= 0) {
      SceneElement& cur = out.scene.elements[static_cast<size_t>(sel_idx + (sel.style == SceneSelectStyle::kGlow ? m.trail_count : 0))];
      EachGlow(cur.material, [&](LinearColor& c) { c = LinearColor{c.r * shake.level, c.g * shake.level, c.b * shake.level}; });
      cur.outline.bloom *= shake.level;
    }
    for (SceneLight& l : out.scene.lights) {
      if (l.selected) l.color = LinearColor{l.color.r * shake.level, l.color.g * shake.level, l.color.b * shake.level};
    }
    for (SceneHalo& h : out.scene.halos) {
      if (h.selected) h.opacity *= shake.level, h.moving = true;
    }
  }

  if (takes_text) {
    SceneTextSlide& ts = out.scene.text_slide;
    ts.active = true;
    ts.origin_x = out.origin_x;
    ts.origin_y = out.origin_y;
    ts.spot_count = 0;
    // 没有找到选中框时，文字仍在原处
    const RectF cur_rect = sel_idx >= 0 ? out.scene.elements[static_cast<size_t>(sel_idx + (sel.style == SceneSelectStyle::kGlow ? m.trail_count : 0))].rect : expected;
    const float cur_corner = sel_idx >= 0 ? TextCorner(out.scene.elements[static_cast<size_t>(sel_idx + (sel.style == SceneSelectStyle::kGlow ? m.trail_count : 0))]) : m.corner;
    ts.spots[static_cast<size_t>(ts.spot_count++)] = SceneTextSpot{cur_rect, cur_corner, m.intensity * shake.level, dx, dy};
    if (sel.style == SceneSelectStyle::kGlow) {
      for (int i = 0; i < m.trail_count && ts.spot_count < SceneTextSlide::kMaxSpots; ++i) {
        const auto& tr = m.trails[static_cast<size_t>(i)];
        const RectF r{
            tr.rect.left + static_cast<float>(out.origin_x),
            tr.rect.top - lift + static_cast<float>(out.origin_y),
            tr.rect.right + static_cast<float>(out.origin_x),
            tr.rect.bottom - lift + static_cast<float>(out.origin_y),
        };
        ts.spots[static_cast<size_t>(ts.spot_count++)] = SceneTextSpot{r, tr.corner, tr.intensity};
      }
    }
  }
  return true;
}

void MeasureClearance(const DisplayList& list, const SceneTheme& theme, float dpi_scale, SceneMotionState& state, SceneFrame& out) {
  if (out.scene.pixel != nullptr) return;  // 像素装置自己记着范围
  if (state.clearance == nullptr) state.clearance = std::make_shared<SceneClearance>();
  const RectF &r = state.clearance->Measure(list, theme, dpi_scale), &was = out.solid;
  if (r.left < 0.0f || r.top < 0.0f || r.right > static_cast<float>(list.canvas_w) || r.bottom > static_cast<float>(list.canvas_h)) {
    out.solid = was.Empty() ? r : RectF{std::min(r.left, was.left), std::min(r.top, was.top), std::max(r.right, was.right), std::max(r.bottom, was.bottom)};
  }
}

bool BuildSceneWithMotion(const DisplayList& list, const SceneTheme& theme, float dpi_scale,
                          double elapsed_s, SceneMotionState& state, bool reduced_motion,
                          SceneFrame& out, size_t max_pixels) {
  const float tail = theme.ReactTail();
  const bool sparks = !theme.particles.empty(), reacts = tail > 0.0f || sparks;
  bool moving = reacts && state.reactions.Step(list, elapsed_s, theme.transitions.speed, tail, reduced_motion, theme.HasStates() ? &theme : nullptr, theme.serial);
  if (sparks) moving = state.reactions.Scatter(list, theme, dpi_scale) || moving;
  if (!BuildSelecting(list, theme, dpi_scale, elapsed_s, state, reduced_motion, out, max_pixels, reacts ? &state.reactions : nullptr)) return false;
  out.settling = out.settling || moving;
  MeasureClearance(list, theme, dpi_scale, state, out);
  return true;
}

void PixelInk::Measure() noexcept {
  left = width, top = height, right = bottom = 0;
  for (int y = 0; y < height; ++y) {
    const uint8_t *d = &dry[static_cast<size_t>(y) * static_cast<size_t>(stride)], *w = &wet[static_cast<size_t>(y) * static_cast<size_t>(stride)];
    for (int x = 0; x < width; ++x) {
      if (d[x * 4 + 3] == 0 && w[x * 4 + 3] == 0) continue;
      left = std::min(left, x), right = std::max(right, x + 1), top = std::min(top, y), bottom = y + 1;
    }
  }
}

template <class P>
void CompositeSlideText(const SceneTextSlide& slide, const PixelInk& ink, int width, int height,
                        std::vector<P>& out) {
  if (!slide.active || ink.dry.empty() || ink.wet.empty() ||
      out.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * kSpan<P>) {
    return;
  }
  const int m = ink.margin;
  const bool known = ink.right >= 0;
  int room = 0;
  for (int i = 0; i < slide.spot_count; ++i) room = std::max({room, std::abs(slide.spots[static_cast<size_t>(i)].dx), std::abs(slide.spots[static_cast<size_t>(i)].dy)});
  const int x0 = known ? std::max(0, ink.left - room) : 0, x1 = known ? std::min(ink.width, ink.right + room) : ink.width;
  const int y0 = known ? std::max(0, ink.top - room) : 0, y1 = known ? std::min(ink.height, ink.bottom + room) : ink.height;
  static constexpr uint8_t kNone[4] = {0, 0, 0, 0};
  const bool shifted = std::any_of(slide.spots.begin(), slide.spots.begin() + slide.spot_count,
                                   [](const SceneTextSpot& s) { return s.dx != 0 || s.dy != 0; });
  for (int y = y0; y < y1; ++y) {
    const int oy = y - m + slide.origin_y;
    if (oy < 0 || oy >= height) continue;
    const float py = static_cast<float>(oy) + 0.5f;
    for (int x = x0; x < x1; ++x) {
      const int ox = x - m + slide.origin_x;
      if (ox < 0 || ox >= width) continue;
      const uint8_t *dry = nullptr, *wet = nullptr;
      const auto pick = [&](int ix, int iy) {
        const bool inside = ix >= 0 && iy >= 0 && ix < ink.width && iy < ink.height;
        const size_t at = static_cast<size_t>(iy) * static_cast<size_t>(ink.stride) + static_cast<size_t>(ix) * 4;
        dry = inside ? &ink.dry[at] : kNone, wet = inside ? &ink.wet[at] : kNone;
        return dry[3] != 0 || wet[3] != 0;
      };
      if (!pick(x, y) && !shifted) continue;

      float w = 0.0f;
      const SceneTextSpot* from = nullptr;
      const float px = static_cast<float>(ox) + 0.5f;
      for (int i = 0; i < slide.spot_count; ++i) {
        const SceneTextSpot& sp = slide.spots[static_cast<size_t>(i)];
        if (sp.weight <= w) continue;
        const float sd = RoundedRectSdf(px, py, sp.rect, sp.corner);
        const float cover = std::clamp(0.5f - sd, 0.0f, 1.0f) * sp.weight;
        if (cover > w) w = cover, from = &sp;
      }
      if (from != nullptr && (from->dx != 0 || from->dy != 0)) pick(x - from->dx, y - from->dy);
      uint8_t src[4];
      if (w <= 0.0f) {
        for (int i = 0; i < 4; ++i) src[i] = dry[i];
      } else if (w >= 1.0f) {
        for (int i = 0; i < 4; ++i) src[i] = wet[i];
      } else {
        for (int i = 0; i < 4; ++i) {
          src[i] = static_cast<uint8_t>(std::lround(static_cast<float>(dry[i]) * (1.0f - w) + static_cast<float>(wet[i]) * w));
        }
      }
      if (src[3] == 0) continue;
      P* dst = &out[(static_cast<size_t>(oy) * static_cast<size_t>(width) + static_cast<size_t>(ox)) * kSpan<P>];
      if constexpr (std::is_same_v<P, float>) {
        const float v[3] = {src[0] / 255.0f, src[1] / 255.0f, src[2] / 255.0f};
        DisplayOver(dst, v, src[3] / 255.0f);
        continue;
      }
      const int inv = 255 - src[3];
      for (int i = 0; i < 4; ++i) {
        dst[i] = static_cast<uint8_t>(std::min(255, static_cast<int>(src[i]) + (static_cast<int>(dst[i]) * inv + 127) / 255));
      }
    }
  }
}

template void CompositeSlideText(const SceneTextSlide&, const PixelInk&, int, int, std::vector<uint8_t>&);
template void CompositeSlideText(const SceneTextSlide&, const PixelInk&, int, int, std::vector<float>&);

}  // namespace suzu::render
