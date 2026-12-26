#include "runtime/pad_setup.h"

#include <chrono>
#include <cstdio>
#include <string>

using namespace std::chrono_literals;
using rt::pads::RawState;
using rt::pads::RawUse;
using rt::pads::Setup;
using namespace rt::bindings;

namespace {

int checks = 0, failed = 0;
void check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    ++failed;
    std::printf("FAIL: %s\n", what);
  }
}

const std::string guid = "030000004f04000008b1000010010000";
const std::string prefix = guid + ",Flight stick,";
void expect(const Setup& s, const std::string& fields) {
  std::string got = s.mapping(guid, "Flight,stick");
  bool ok = got == prefix + fields;
  check(ok, "mapping");
  if (!ok) std::printf("  expected %s\n  got      %s\n", (prefix + fields).c_str(), got.c_str());
}

void buttons() {
  RawState raw{{0}, {0, 0, 1}, {0}};
  std::vector<RawUse> uses;
  Setup s(raw);
  auto t = Setup::Clock::time_point{};
  s.sample(raw, t);
  check(s.releasing(), "opening press must be released");
  raw.buttons[2] = 0;
  s.sample(raw, t);
  raw.axes[0] = -29000;
  s.sample(raw, t);
  raw.buttons[2] = 1;
  s.sample(raw, t + 30ms);
  s.uses(raw, uses);
  check(uses[3].target[1] == kPadA && !uses[3].conflict, "new CROSS awaiting release is not a duplicate");
  raw.buttons[2] = 0;
  s.sample(raw, t + 60ms);
  check(s.releasing(), "brush still off centre");
  raw.axes[0] = 0;
  s.sample(raw, t + 90ms);
  check(s.step() == 1 && !s.releasing(), "button beats brush");
  raw.buttons[2] = 1;
  s.sample(raw, t + 100ms);
  check(s.duplicate() == 0, "duplicate button");
  s.uses(raw, uses);
  check(uses[3].conflict && !uses[1].conflict, "only the button pressed again warns");
  raw.buttons[2] = 0;
  s.sample(raw, t + 110ms);
  check(s.step() == 1, "retry same question");
  s.uses(raw, uses);
  check(!uses[3].conflict && uses[3].target[1] == kPadA, "warning ends on release, assignment stays");
  raw.hats[0] = 8;
  s.sample(raw, t + 120ms);
  raw.hats[0] = 0;
  s.sample(raw, t + 130ms);
  raw.hats[0] = 9;
  s.sample(raw, t + 131ms);
  s.uses(raw, uses);
  check(uses[7].target[1] == kPadB && uses[7].conflict && uses[4].target[1] == kPadInputCount && !uses[4].conflict,
        "diagonal holds taken left and free up");
  raw.hats[0] = 0;
  s.sample(raw, t + 132ms);
  for (int i = 2; i < Setup::count; ++i) s.skip(raw);
  expect(s, "a:b2,b:h0.8,");
  s.back(raw);
  check(s.step() == 19, "back from review");
  raw.buttons[0] = 1;
  s.sample(raw, t + 140ms);
  raw.buttons[0] = 0;
  s.sample(raw, t + 150ms);
  expect(s, "a:b2,b:h0.8,rightstick:b0,");
  s.back(raw);
  s.uses(raw, uses);
  check(uses[1].target[1] == kPadInputCount, "back frees the last answer");
  s.skip(raw);
  expect(s, "a:b2,b:h0.8,");
}

void axes() {
  // Axis 2 starts at 80% of its physical travel. 10% is -26214 in signed units.
  RawState raw{{0, 0, 19660, 0}, {0}, {}};
  Setup s(raw);
  std::vector<RawUse> uses;
  auto t = Setup::Clock::time_point{};
  auto move = [&](int i, int value) {
    raw.axes[i] = int16_t(value);
    s.sample(raw, t += 40ms);
  };
  for (int i = 0; i < 6; ++i) s.skip(raw);
  move(2, -10000);
  s.sample(raw, t + 150ms);
  check(!s.releasing(), "short excursion still pending");
  s.sample(raw, t += 250ms);
  check(s.releasing(), "hold measured from throttle rest");
  move(2, -26214);
  move(2, 0);
  check(s.releasing(), "zero is not throttle rest");
  move(2, 19660);
  check(s.step() == 7 && !s.releasing(), "throttle released");
  raw.buttons[0] = 1;
  s.sample(raw, t);
  raw.buttons[0] = 0;
  s.sample(raw, t);
  move(0, -32768);
  move(0, 0);
  move(1, 31000);
  move(1, 0);
  move(0, 32000);
  s.uses(raw, uses);
  check(uses[0].conflict && uses[0].target[0] == kPadLeftX && uses[0].target[1] == kPadLeftX, "stick owns both halves");
  check(uses[2].rest == 19660 && uses[2].reversed && uses[2].target[1] == kPadLT, "reversed throttle keeps rest mark");
  move(0, 0);
  check(s.duplicate() == 8 && s.step() == 10, "whole stick owns both directions");
  s.skip(raw);
  s.skip(raw);
  move(3, 32000);
  move(3, 0);
  move(3, -32000);
  s.uses(raw, uses);
  check(uses[3].target[1] == kPadDpadUp && !uses[3].conflict, "free opposite half");
  move(3, 0);
  move(3, -32000);
  s.uses(raw, uses);
  check(uses[3].target[0] == kPadDpadDown && uses[3].conflict, "negative half warns while held");
  move(3, 0);
  s.uses(raw, uses);
  check(!uses[3].conflict, "no warning after duplicate axis is released");
  check(s.duplicate() == 13, "duplicate half axis");
  for (int i = 14; i < Setup::count; ++i) s.skip(raw);
  expect(s, "lefttrigger:a2~,righttrigger:b0,leftx:a0,lefty:a1~,dpup:+a3,dpdown:-a3,");
  move(0, 32000);
  s.uses(raw, uses);
  check(uses[0].target[1] == kPadLeftX && !uses[0].conflict, "review has assignments without warnings");
}

void triggers() {
  RawState raw{{0, -32768}, {}, {}};
  Setup s(raw);
  auto t = Setup::Clock::time_point{};
  for (int i = 0; i < 6; ++i) s.skip(raw);
  raw.axes[0] = -30000;
  s.sample(raw, t);
  raw.axes[0] = 0;
  s.sample(raw, t + 100ms);
  raw.axes[1] = 32767;
  s.sample(raw, t + 200ms);
  raw.axes[1] = -32768;
  s.sample(raw, t + 300ms);
  for (int i = 8; i < Setup::count; ++i) s.skip(raw);
  expect(s, "lefttrigger:-a0,righttrigger:a1,");
}

void questions() {
  RawState raw{{0}, {0}, {0}};
  Setup s(raw);
  auto t = Setup::Clock::time_point{};
  for (int i = 0; i < Setup::count; ++i) s.skip(raw);
  check(s.done() && s.mapping(guid, "Stick").empty(), "cannot save an empty setup");
  raw.axes[0] = -28000;
  s.back(raw);
  check(s.rest(0) == -28000, "back records the new rest");
  raw.axes[0] = -2500;
  s.sample(raw, t);
  s.sample(raw, t + 500ms);
  check(!s.releasing(), "25500 travel is below threshold");
  raw.axes[0] = -2000;
  s.sample(raw, t + 600ms);
  s.sample(raw, t + 819ms);
  check(!s.releasing(), "219 ms is below hold time");
  s.sample(raw, t + 820ms);
  check(s.releasing(), "26000 travel and 220 ms qualify");
  raw.axes[0] = -22999;
  s.sample(raw, t + 900ms);
  check(s.releasing(), "5001 from rest still held");
  raw.hats[0] = 4;
  raw.axes[0] = -23000;
  s.sample(raw, t + 950ms);
  check(s.releasing(), "wait for hat too");
  raw.hats[0] = 0;
  s.sample(raw, t + 1000ms);
  check(s.done(), "5000 from rest released");
  expect(s, "rightstick:+a0,");
}

}  // namespace

int main() {
  buttons();
  axes();
  triggers();
  questions();
  std::printf("pad setup: %d checks, %d failed\n", checks, failed);
  return failed != 0;
}
