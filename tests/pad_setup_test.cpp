#include "runtime/pad_setup.h"

#include <chrono>
#include <cstdio>
#include <random>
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
const std::string after_faces = "leftshoulder:b4,rightshoulder:b5,lefttrigger:a2~,righttrigger:b6,leftx:a0,lefty:a1,"
                                "rightx:a3,righty:a4~,dpup:h0.1,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,start:b7,back:b8,rightstick:b9,";
const std::string fields = "a:b0,b:b1,x:b2,y:b3," + after_faces;
const std::string layout = guid + ",N," + fields;

void expect(const Setup& s, const std::string& fields) {
  std::string got = s.mapping(guid, "Flight,stick");
  bool ok = got == prefix + fields;
  check(ok, "mapping");
  if (!ok) std::printf("  expected %s\n  got      %s\n", (prefix + fields).c_str(), got.c_str());
}

void existing() {
  RawState raw{{0, 0, 30000, 0, 0}, {}, {0}};
  Setup s(raw, guid, layout);
  check(s.done() && s.mapping(guid, "N") == layout, "open the stored controls for review");
  check(s.describe(18) == "Unassigned", "missing L3 stays unassigned");
  std::vector<RawUse> uses;
  s.uses(raw, uses);
  check(uses[2].rest == 30000 && uses[2].reversed && uses[2].target[0] == kPadLT &&
        !uses[0].reversed && uses[4].reversed, "loaded axes keep their rest and orientation");
  auto extended = layout + "guide:b12,misc1:b11,platform:Linux,";
  check(Setup(raw, guid, extended).mapping(guid, "N") == extended, "keep extra controls and platform in order");
  Setup mixed(raw, guid, prefix + "guide:b12,x:+a5~,crc:abcd,a:+a5,y:-a5~,b:-a5,leftx:a5~,dpup:h1.2,future:foo,");
  expect(mixed, "a:+a5,b:-a5,x:+a5~,y:-a5~,leftx:a5~,dpup:h1.2,guide:b12,crc:abcd,future:foo,");
  check(Setup(raw, std::string(32, '1'), layout).step() == 0, "wrong device starts at CROSS");
  check(Setup(raw, guid, prefix).step() == 0, "no fields starts at CROSS");
  Setup bad(raw, guid, prefix + "a:b2,b:h1.16,");
  check(bad.step() == 0 && bad.describe(0) == "Unassigned", "bad hat leaves no partial answers");
  Setup hat(raw, guid, prefix + "a:h0.9,");
  hat.uses(raw, uses);
  check(uses[raw.hat(0, 0)].target[1] == kPadA && uses[raw.hat(0, 3)].target[1] == kPadA &&
        uses[raw.hat(0, 1)].target[1] == kPadInputCount, "hat mask includes up and left only");
  expect(hat, "a:h0.9,");
  hat.edit(1, raw);
  raw.hats[0] = 8;
  hat.sample(raw, {});
  raw.hats[0] = 0;
  hat.sample(raw, {});
  expect(hat, "b:h0.8,");
  auto empty_axis = guid + ",Board#1,a:b0,leftx:,platform:Linux,";
  check(Setup(raw, guid, empty_axis).mapping(guid, "Board#1") == empty_axis, "explicit empty axis and literal hash");
  check(Setup(raw, guid, layout).mapping(guid, "Pad #1") == guid + ",Pad  1," + fields,
        "name cannot start an INI comment");
}

void editing() {
  RawState raw{{0}, std::vector<uint8_t>(11), {0}};
  Setup s(raw, guid, layout);
  auto t = Setup::Clock::time_point{};
  auto button = [&](int i, bool down) {
    raw.buttons[i] = down;
    s.sample(raw, t += 20ms);
  };
  raw.buttons[1] = 1;
  s.edit(3, raw);
  button(1, false);
  check(s.editing() && s.step() == 3 && !s.releasing(), "release before editing TRIANGLE");
  button(10, true);
  check(s.releasing() && !s.done(), "one answer waits for release");
  button(10, false);
  check(s.done() && !s.editing() && s.mapping(guid, "N") == guid + ",N,a:b0,b:b1,x:b2,y:b10," + after_faces,
        "replace just TRIANGLE");
  s.edit(3, raw);
  button(0, true);
  s.cancel_edit();
  button(0, false);
  check(s.mapping(guid, "N") == guid + ",N,a:b0,b:b1,x:b2,y:b10," + after_faces, "cancel before release preserves both answers");
  s.clear(3);
  check(s.mapping(guid, "N") == guid + ",N,a:b0,b:b1,x:b2," + after_faces, "clear just TRIANGLE");
  s = Setup(raw, guid, layout);
  s.edit(3, raw);
  s.cancel_edit();
  check(s.mapping(guid, "N") == layout, "cancel without pressing anything");
  s.edit(3, raw);
  button(0, true);
  button(0, false);
  check(s.mapping(guid, "N") == guid + ",N,b:b1,x:b2,y:b0," + after_faces, "move CROSS to TRIANGLE");
  check(s.moved_from().size() == 1 && std::string(s.label(s.moved_from()[0])) == "CROSS", "name the displaced control");
  s.edit(0, raw);
  button(0, true);
  button(0, false);
  check(s.moved_from() == std::vector<int>{3} && s.mapping(guid, "N") == guid + ",N,a:b0,b:b1,x:b2," + after_faces,
        "move from a later row");
  s.edit(0, raw);
  button(0, true);
  button(0, false);
  check(s.moved_from().empty(), "choosing the same button is not a move");
}

void edit_axes() {
  RawState raw{{0}, {}, {}};
  Setup s(raw, guid, prefix + "a:-a0~,b:+a0,guide:b12,");
  auto t = Setup::Clock::time_point{};
  s.edit(3, raw);
  raw.axes[0] = -29000;
  s.sample(raw, t);
  raw.axes[0] = 0;
  s.sample(raw, t + 50ms);
  expect(s, "b:+a0,y:-a0,guide:b12,");
  s.edit(8, raw);
  raw.axes[0] = 30000;
  s.sample(raw, t + 60ms);
  s.sample(raw, t + 280ms);
  check(s.releasing() && s.editing(), "hold qualifies but waits for release");
  raw.axes[0] = 0;
  s.sample(raw, t + 300ms);
  check(s.moved_from() == std::vector<int>{1, 3}, "whole axis displaces both halves");
  expect(s, "leftx:a0~,guide:b12,");
  s.ask_all(raw);
  check(!s.editing() && s.step() == 0, "ask all starts at CROSS");
  for (int i = 0; i < Setup::count; ++i) s.skip(raw);
  expect(s, "guide:b12,");
  check(!s.has_answers(), "extra fields alone do not answer a question");
}

void generated_layouts() {
  std::mt19937 rng(std::random_device{}());
  const char* axes[] = {"a", "+a", "-a"};
  for (int i = 0; i < 64; ++i) {
    auto index = [&] { return std::to_string(rng() % 128); };
    auto axis = axes[rng() % 3] + index() + (rng() % 2 ? "~" : "");
    auto hat = "h" + index() + "." + std::to_string(1 << (rng() % 4));
    auto extra = "touchpad:b" + index() + ",platform:Linux,";
    auto controls = "a:b" + index() + ",lefttrigger:" + axis + ",dpup:" + hat + ",";
    Setup s({}, guid, prefix + extra + controls);
    expect(s, controls + extra);
    check(Setup({}, guid, layout, controls).menu_fields() == controls, "generated menu choices");
  }
}

void menus() {
  const auto mission = prefix + "a:b0,b:b1,x:b2,dpup:h0.1,";
  auto derive = [&](const char* choices) { return Setup({}, guid, mission, choices).menu_layout(); };
  auto m = derive("");
  check(m[0].describe() == "Button 0" && m[1].describe() == "Button 1" && m[2].describe() == "Button 2" &&
        m[12].describe() == "Hat 0 up", "no choices inherits the mission");
  m = derive("a:b1,");
  check(m[0].describe() == "Button 1" && !m[1].assigned() && m[2].describe() == "Button 2" &&
        m[12].describe() == "Hat 0 up", "CROSS displaces only CIRCLE");
  m = derive("a:b5,");
  check(m[0].describe() == "Button 5" && m[1].describe() == "Button 1" && m[2].describe() == "Button 2",
        "free input leaves the other controls alone");
  m = derive("a:b1,b:b0,");
  check(m[0].describe() == "Button 1" && m[1].describe() == "Button 0", "menu swap");
  m = Setup({}, guid, prefix + "leftx:a0~,x:-a1,y:+a1,", "a:+a0,b:-a1~,").menu_layout();
  check(!m[8].assigned() && !m[2].assigned() && m[3].assigned(), "half axis displaces whole and same half only");
  check(!derive("x:h0.9,")[12].assigned(), "overlapping hat mask displaces inherited direction");
  const std::string choices = "a:b1,dpup:h0.4,";
  Setup s({}, guid, mission, choices);
  check(s.menu_fields() == choices && s.mapping(guid, "Flight stick") == mission, "save only the menu choices separately");
  for (auto bad : {"guide:b0,", "x:,", "x:h0.16,", "x:a1~~,", "b:b2x,", "a:b2,", ",", "b"})
    check(Setup({}, guid, mission, choices + bad).menu_fields().empty(), "bad menu field discards all choices");
}

void edit_menus() {
  RawState raw{{}, {0, 0, 0}, {}};
  Setup s(raw, guid, layout);
  s.toggle_view();
  std::vector<RawUse> uses;
  auto press = [&](int step, int button) {
    s.edit(step, raw);
    raw.buttons[button] = 1;
    s.sample(raw, {});
    s.uses(raw, uses);
    raw.buttons[button] = 0;
    s.sample(raw, {});
  };
  press(0, 1);
  check(uses[1].target[1] == kPadB && uses[1].conflict && s.moved_from() == std::vector<int>{1},
        "warn and name the inherited control");
  s.uses(raw, uses);
  check(uses[1].target[1] == kPadA && uses[0].target[1] == kPadInputCount && !uses[1].conflict, "menu tiles after move");
  press(2, 1);
  check(uses[1].target[1] == kPadA && uses[1].conflict && s.moved_from() == std::vector<int>{0} &&
        s.menu_fields() == "x:b1," && s.describe(0) == "Button 0", "moving a menu choice restores inheritance");
  s.clear(2);
  check(s.menu_fields().empty() && s.describe(1) == "Button 1", "clear a choice restores the displaced input");
  press(0, 1);
  press(1, 0);
  s.edit(2, raw);
  raw.buttons[1] = 1;
  s.sample(raw, {});
  s.cancel_edit();
  raw.buttons[1] = 0;
  s.sample(raw, {});
  check(s.in_menus() && s.menu_fields() == "a:b1,b:b0,", "cancel a held menu choice before it moves");
  s.toggle_view();
  check(!s.mission_changed() && s.mapping(guid, "N") == layout && s.describe(0) == "Button 0", "menu edits leave mission alone");
  press(3, 2);
  s.toggle_view();
  check(s.mission_changed() && s.describe(3) == "Button 2" && s.menu_fields() == "a:b1,b:b0,", "inherit a changed mission input");
  s.clear_menu();
  check(s.menu_fields().empty() && s.describe(0) == "Button 0" && s.describe(1) == "Button 1", "clear every menu choice");
  press(0, 0);
  s.toggle_view();
  s.ask_all(raw);
  for (int i = 0; i < Setup::count; ++i) s.skip(raw);
  check(s.menu_fields() == "a:b0," && s.menu_layout()[0].assigned(), "an explicit choice survives replacing the mission layout");
}

void values() {
  auto value = [](const char* field, int step, int raw) {
    Setup::Input input;
    return input.parse(field) ? int(input.value(step, raw)) : -99999;
  };
  check(value("b3", 0, 1) == 1 && value("b3", 0, 0) == 0, "button to button");
  check(value("h0.4", 0, 6) == 1 && value("h0.4", 0, 1) == 0, "diagonal includes down");
  check(value("b3", 6, 1) == 32767 && value("h0.4", 8, 4) == 32767, "digital input gives full axis travel");
  check(value("a2~", 6, -32768) == 32767 && value("a2~", 6, 32767) == 0, "reversed trigger endpoints");
  check(value("+a2", 7, 16384) == 16384 && value("+a2", 7, -1) == 0, "positive half trigger");
  check(value("-a2", 6, -16384) == 16383 && value("-a2~", 6, 0) == 32767, "negative half trigger and reverse");
  check(value("a2", 8, -12345) == -12345 && value("a2~", 9, -32768) == 32767 &&
        value("a2~", 10, 12345) == -12346, "stick preserves or reflects the signed range");
  check(value("+a2", 8, 0) == -32768 && value("+a2", 8, -1) == 0, "stick starts at the edge of a half axis");
  check(value("-a2", 8, -16384) == -1, "halfway along 65535 stick units rounds down from the low endpoint");
  check(value("+a2", 1, 16382) == 0 && value("+a2", 1, 16383) == 1 &&
        value("-a2", 1, -16383) == 0 && value("-a2", 1, -16384) == 1, "half axis button thresholds");
  check(value("a2", 1, -2) == 0 && value("a2", 1, -1) == 1 && value("a2~", 1, 1) == 0, "whole axis button thresholds");
}

void context() {
  rt::pads::ContextGuard guard;
  constexpr unsigned cross = 1, start = 2, trigger = 1 << 16;
  check(!rt::pads::ContextGuard{}.blocked(true, 0, cross), "starting in menus is not a context change");
  check(!guard.blocked(false, trigger | start, 0), "first sample is live");
  check(guard.blocked(true, trigger | start, cross | start) == cross, "block new CROSS but keep START");
  check(guard.blocked(true, 0, cross) == cross, "held CROSS stays blocked");
  check(!guard.blocked(true, 0, 0) && !guard.blocked(true, trigger, cross), "release then press CROSS");
  check(guard.needs_menu(false) && guard.blocked(false, trigger, cross) == trigger, "return to mission blocks trigger");
  check(!guard.needs_menu(false) && guard.blocked(false, trigger, 0) == trigger, "held trigger stays blocked");
  check(!guard.blocked(false, 0, 0) && !guard.blocked(false, trigger, 0), "trigger works after release");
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
  existing();
  editing();
  edit_axes();
  generated_layouts();
  menus();
  edit_menus();
  values();
  context();
  std::printf("pad setup: %d checks, %d failed\n", checks, failed);
  return failed != 0;
}
