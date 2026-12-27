// Controls for the game's own fragment programs, before the PC colour grade.
#pragma once
#include <cmath>
#include <span>

#include "common/bytes.h"

namespace rt::gpu::game_look {

// The composite variants put the same BT.601 dot products (Cb, Cr, Y) just
// before the scale. Only xyz enter the dots. Return a float4 slot as in fp-*.txt.
inline int find_color_scale(std::span<const float> fc) {
  auto row = [&](size_t i, float x, float y, float z) {
    return std::fabs(fc[i] - x) <= 0.002f && std::fabs(fc[i + 1] - y) <= 0.002f && std::fabs(fc[i + 2] - z) <= 0.002f;
  };
  for (size_t i = 0; i + 16 <= fc.size(); i += 4)
    if (row(i, -0.169f, -0.332f, 0.5f) && row(i + 4, 0.5f, -0.419f, -0.081f) && row(i + 8, 0.299f, 0.587f, 0.114f))
      return int(i / 4) + 3;
  return -1;
}

inline void restore_color(std::span<float, 4> scale, int percent) {
  if (percent == 0) return;
  for (int i = 1; i <= 2; ++i)
    scale[i] = percent == 100 ? 1.0f : scale[i] + (1.0f - scale[i]) * (percent / 100.0f);
}

struct Haze {
  u64 program;
  u32 slot, component;
};

inline const Haze* find_haze(u64 program) {
  static constexpr Haze targets[] = {
      {0x133155fcf1181893ull, 20, 3},  // fc[20].w blends the scattered light over the scene
  };
  for (const auto& target : targets)
    if (target.program == program) return &target;
  return nullptr;
}

inline void scale_haze(float& blend, int percent) {
  if (percent != 100) blend *= percent / 100.0f;
}

}  // namespace rt::gpu::game_look
