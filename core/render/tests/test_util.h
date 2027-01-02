#pragma once

#include <cstddef>
#include <cstdint>
#include <iostream>

#include "suzu/render/c_api.h"

extern int g_failed;

#define CHECK(cond)                                                              \
  do {                                                                           \
    if (!(cond)) {                                                               \
      std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " #cond << "\n"; \
      ++g_failed;                                                                \
    }                                                                            \
  } while (0)

// 每个字节半个字号宽
inline SuzuRenderTextMetrics CMeasure(void*, const char*, size_t len, uint8_t, float px, int32_t) {
  return SuzuRenderTextMetrics{static_cast<float>(len) * px * 0.5f, px * 1.2f, px * 0.9f};
}

void RunSceneTests();
void RunSceneGlowTests();
void RunSurroundingsTests();
void RunRefractionTests();
void RunTextureTests();
void RunRayShadowTests();
void RunGroupTests();
void RunDynamicRangeTests();
void RunParticleTests();
void RunPixelTests();
void RunStrokeTests();
void RunTextStyleTests();
void RunAppearanceTests();
