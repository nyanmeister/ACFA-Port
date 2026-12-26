#include "runtime/pad_combo.h"

#include <chrono>
#include <cstdio>

namespace {

using rt::pads::Combo;
int checks = 0, failed = 0;

enum { Up = 0, Start = 1, Select = 2, Both = 3, Toggle = 4 };

void sample(Combo& combo, int ms, int down, int expected, bool enabled = true) {
  auto now = Combo::Clock::time_point{} + std::chrono::milliseconds(ms);
  auto out = combo.sample(now, down & Start, down & Select, enabled);
  int got = (out.start ? Start : Up) | (out.select ? Select : Up) | (out.toggle ? Toggle : Up);
  ++checks;
  if (got != expected) {
    ++failed;
    std::printf("FAIL at %d ms: buttons %d, expected %d, got %d\n", ms, down, expected, got);
  }
}

void together(int first) {
  Combo c;
  sample(c, 0, first, Up);
  sample(c, 149, Both, Toggle);
  sample(c, 150, Both, Up);
  sample(c, 400, first, Up);
  sample(c, 600, Both, Up);
  sample(c, 601, Both ^ first, Up);
  sample(c, 900, Up, Up);
  sample(c, 901, Both, Toggle);
  sample(c, 902, Up, Up);
  sample(c, 1100, Up, Up);
}

void apart() {
  Combo c;
  sample(c, 0, Start, Up);
  sample(c, 149, Start, Up);
  sample(c, 151, Both, Start);
  sample(c, 300, Both, Start);
  sample(c, 301, Both, Both);
  sample(c, 302, Select, Select);
  sample(c, 303, Up, Up);
}

void singles() {
  Combo c;
  sample(c, 0, Select, Up);
  sample(c, 30, Up, Up);
  sample(c, 149, Up, Up);
  sample(c, 150, Up, Select);
  sample(c, 199, Up, Select);
  sample(c, 200, Up, Up);
  sample(c, 500, Start, Up);
  sample(c, 649, Start, Up);
  sample(c, 650, Start, Start);
  sample(c, 2300, Start, Start);
  sample(c, 2301, Up, Up);
}

void releases() {
  Combo c;
  sample(c, 0, Start, Up);
  sample(c, 30, Up, Up);
  sample(c, 50, Select, Up);  // no overlap, even though the first tap is still pending
  sample(c, 150, Select, Start);
  sample(c, 200, Select, Select);
  sample(c, 201, Up, Up);
  sample(c, 300, Start, Up);
  sample(c, 320, Up, Up);
  sample(c, 410, Start, Up);
  sample(c, 450, Start, Start);  // the second press must not erase the first tap
  sample(c, 500, Start, Up);
  sample(c, 560, Start, Start);
  sample(c, 561, Up, Up);
  sample(c, 600, Select, Up);
  sample(c, 630, Up, Up);
  c.suppress();  // PC SETTINGS closed
  sample(c, 750, Up, Up);
  sample(c, 800, Both, Toggle);
  sample(c, 820, Both, Both, false);
}

void off() {
  Combo c;
  sample(c, 0, Select, Up);
  sample(c, 1, Select, Select, false);
  sample(c, 2, Both, Both, false);
  sample(c, 3, Start, Start, false);
  sample(c, 4, Up, Up, false);
  sample(c, 150, Up, Up);
}

}  // namespace

int main() {
  together(Start);
  together(Select);
  apart();
  singles();
  releases();
  off();
  std::printf("pad combo: %d checks, %d failed\n", checks, failed);
  return failed != 0;
}
