// g++ -std=c++20 -Isrc tests/game_look_test.cpp -o /tmp/game_look_test && /tmp/game_look_test
#include "runtime/gpu/game_look.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace {
using namespace rt::gpu::game_look;

int checks = 0, failures = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #expr); } } while (0)

bool near_value(float a, float b) { return std::fabs(a - b) < 0.000001f; }

// The four relevant constants from each composite, at their original slots.
constexpr float rows[] = {
    -0.169f, -0.331999987f, 0.5f, 0,
    0.5f, -0.419f, -0.0810000002f, 0,
    0.298999995f, 0.587000012f, 0.114f, 0};

void composite() {
  float base[43 * 4] = {}, fbase[30 * 4] = {};
  std::copy_n(rows, 12, base + 34 * 4);
  std::copy_n(rows, 12, fbase + 21 * 4);
  const float a[] = {1, 0.4f, 0.4f, 1}, b[] = {0.7f, 0.4f, 0.4f, 1};
  std::copy_n(a, 4, base + 37 * 4);
  std::copy_n(b, 4, fbase + 24 * 4);
  CHECK(find_color_scale(base) == 37);
  CHECK(find_color_scale(fbase) == 24);
  CHECK(find_color_scale({}) == -1);
  CHECK(find_color_scale(rows) == -1);
  CHECK(find_color_scale(std::span(base).first(37 * 4)) == -1);

  float fc[16] = {};
  std::copy_n(rows, 12, fc);
  CHECK(find_color_scale(fc) == 3);
  std::swap_ranges(fc, fc + 4, fc + 4);
  CHECK(find_color_scale(fc) == -1);
  for (int i = 0; i < 12; ++i) {
    std::copy_n(rows, 12, fc);
    fc[i] += 0.01f;
    CHECK(find_color_scale(fc) == (i % 4 == 3 ? 3 : -1));
  }
  fc[0] += 0.0019f;
  CHECK(find_color_scale(fc) == 3);
  fc[0] = rows[0] - 0.0021f;
  CHECK(find_color_scale(fc) == -1);
  fc[0] = std::numeric_limits<float>::quiet_NaN();
  CHECK(find_color_scale(fc) == -1);

  auto first = std::span(base).subspan<37 * 4, 4>();
  auto second = std::span(fbase).subspan<24 * 4, 4>();
  restore_color(first, 0);
  CHECK(std::memcmp(first.data(), a, sizeof a) == 0);
  restore_color(first, 50);
  CHECK(first[0] == 1 && near_value(first[1], 0.7f) && near_value(first[2], 0.7f) && first[3] == 1);
  restore_color(second, 50);
  CHECK(second[0] == 0.7f && near_value(second[1], 0.7f) && near_value(second[2], 0.7f) && second[3] == 1);
  restore_color(second, 100);
  CHECK(second[0] == 0.7f && second[1] == 1 && second[2] == 1 && second[3] == 1);

  float varied[] = {0.8f, -0.0f, 0.6f, 0.3f};
  const float original[] = {0.8f, -0.0f, 0.6f, 0.3f};
  restore_color(varied, 0);
  CHECK(std::memcmp(varied, original, sizeof varied) == 0);
  restore_color(varied, 25);
  CHECK(varied[0] == 0.8f && near_value(varied[1], 0.25f) && near_value(varied[2], 0.7f) && varied[3] == 0.3f);
}

void atmosphere() {
  const auto* target = find_haze(0x133155fcf1181893ull);
  CHECK(target && target->slot == 20 && target->component == 3);
  CHECK(!find_haze(0x1c80823d8191b50dull));
  const float original = 0.9f;
  float blend = original;
  scale_haze(blend, 100);
  CHECK(std::memcmp(&blend, &original, sizeof blend) == 0);
  scale_haze(blend, 50);
  CHECK(near_value(blend, 0.45f));
  blend = 1;
  scale_haze(blend, 50);
  CHECK(blend == 0.5f);
  scale_haze(blend, 0);
  CHECK(blend == 0);
}
}  // namespace

int main() {
  composite();
  atmosphere();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
