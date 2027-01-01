#include "candidate_renderer.h"

// 听写提示：名字左边是图标，右边是声波。安静时是一排小点，说话时点按音量拉成竖条，从右往左走。

#include <d2d1.h>

#include <algorithm>
#include <cmath>

#include "voice_meter.h"

namespace suzu::win::tip {

void CandidateRenderer::DrawVoice(ID2D1SolidColorBrush* brush, float lift) {
  const float s = scale_, middle = height_ * 0.5f - lift, pad = 12.0f * s;
  const D2D1_COLOR_F ink = brush->GetColor();

  // 图标：直角引号里的声音，说的话变成文字。按 24 格画板画
  const float icon = 18.0f * s, k = icon / 24.0f;
  ID2D1StrokeStyle* round = nullptr;
  d2d_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                      D2D1_LINE_JOIN_ROUND), nullptr, 0, &round);
  const auto line = [&](float x0, float y0, float x1, float y1, float width) {
    const auto at = [&](float x, float y) { return D2D1::Point2F(pad + x * k, middle - icon * 0.5f + y * k); };
    rt_->DrawLine(at(x0, y0), at(x1, y1), brush, width * k, round);
  };
  line(2.5f, 10.0f, 2.5f, 2.5f, 2.0f);
  line(2.5f, 2.5f, 9.0f, 2.5f, 2.0f);
  line(21.5f, 14.0f, 21.5f, 21.5f, 2.0f);
  line(21.5f, 21.5f, 15.0f, 21.5f, 2.0f);
  line(7.5f, 10.0f, 7.5f, 14.0f, 2.2f);
  line(12.0f, 6.5f, 12.0f, 17.5f, 2.2f);
  line(16.5f, 9.0f, 16.5f, 15.0f, 2.2f);
  if (round != nullptr) round->Release();

  // 声波
  const VoiceMeter::View view = VoiceMeter::Get().Now();
  const double since = view.changed_ms == 0 ? 0.0 : static_cast<double>(GetTickCount64() - view.changed_ms);
  const bool live = view.mode == VoiceMeter::Mode::kLive, settling = view.mode == VoiceMeter::Mode::kSettling;
  const float thick = 2.5f * s, pitch = 5.0f * s, wide = (render::kVoiceWave - 8.0f) * s;
  const float right = width_ - pad, left = right - wide, reach = height_ * 0.56f - thick;
  // 两块录音之间匀速移动，不一格一格地跳
  const float moved = live ? static_cast<float>(std::clamp(since / VoiceMeter::kBlockMs, 0.0, 1.0)) : 1.0f;
  const float fall = settling ? static_cast<float>(std::pow(0.86, since / 16.0)) : 1.0f;
  for (int i = 0; i < VoiceMeter::kCount; ++i) {
    const float x = right - thick * 0.5f + pitch * (1.0f - moved) - i * pitch;
    if (x < left + thick * 0.5f) break;
    if (x > right) continue;
    const float level = view.levels[i] * fall * (i == 0 ? moved : 1.0f);
    const float along = (x - left) / wide;
    float light = 0.35f;
    if (live) light += 0.65f * std::min(1.0f, level * 2.5f);
    if (settling) light += 0.325f * (1.0f + std::sin(along * 7.0f - static_cast<float>(since) * 0.0055f));
    brush->SetColor(D2D1::ColorF(ink.r, ink.g, ink.b, ink.a * light * std::min(1.0f, along / 0.3f)));
    const float half = (thick + reach * level) * 0.5f;
    rt_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x - thick * 0.5f, middle - half, x + thick * 0.5f, middle + half),
                                                thick * 0.5f, thick * 0.5f), brush);
  }
}

}  // namespace suzu::win::tip
