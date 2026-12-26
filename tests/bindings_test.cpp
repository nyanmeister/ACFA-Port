// The controller layer of the bindings (runtime/bindings.h) against expected pad words worked out
// from the PS3's button bits and the game's REGULAR-A assignment, not from the code under test.
// The runtime around bindings.cpp (window input, the game's state, the log) is replaced by the
// stubs below. Run: acfa-bindings-test (exit status 0: all passed).
#include <windows.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "common/ini.h"
#include "common/settings_file.h"
#include "runtime/bindings.h"
#include "runtime/config.h"
#include "runtime/game/key_assign.h"
#include "runtime/game/menu_mouse.h"
#include "runtime/gamepads.h"
#include "runtime/input.h"
#include "runtime/log.h"

namespace {
bool g_focus = true;
bool g_keys[256] = {};
rt::game::InputContext g_context = rt::game::InputContext::Menu;
bool g_have_assignment = false;
u8 g_assignment[rt::game::kSlotCount];
}  // namespace

namespace rt {
Config& cfg() {
  static Config c;
  return c;
}
bool input_has_focus() { return g_focus; }
bool input_key_down(u32 vk) { return vk < 256 && g_keys[vk]; }
void input_taps_take(std::array<bool, 256>* keys, u32* mouse_buttons) {
  keys->fill(false);
  *mouse_buttons = 0;
}
bool input_mouse_button(int) { return false; }
s32 input_mouse_wheel_take() { return 0; }
Level log_level() { return Level::Warn; }
void log_write(Level, const char* chan, const std::string& msg) { std::printf("  [%s] %s\n", chan, msg.c_str()); }
namespace game {
InputContext input_context() { return g_context; }
bool start_screen() { return false; }
void note_menu_key() {}
bool key_assignment(u8 codes[kSlotCount]) {
  if (g_have_assignment) std::memcpy(codes, g_assignment, kSlotCount);
  return g_have_assignment;
}
}  // namespace game
}  // namespace rt

namespace {

using namespace rt::bindings;

// cellPad's digital words.
constexpr u16 SELECT = 0x1, L3 = 0x2, R3 = 0x4, START = 0x8, UP = 0x10, RIGHT = 0x20, DOWN = 0x40, LEFT = 0x80;
constexpr u16 R2 = 0x2, L1 = 0x4, R1 = 0x8, TRIANGLE = 0x10, CIRCLE = 0x20, CROSS = 0x40, SQUARE = 0x80;

int g_failed = 0, g_checked = 0;
void expect(const char* what, long got, long want) {
  ++g_checked;
  if (got == want) return;
  ++g_failed;
  std::printf("FAIL %s: got %ld (0x%lx), expected %ld (0x%lx)\n", what, got, got, want, want);
}

// The default settings with the given [gamepad] lines changed or added.
void load_with(const std::string& gamepad_changes) {
  acfa::Ini ini = acfa::Ini::parse(std::string("[keyboard]\n") + acfa::settings::default_keyboard_text() + "[menu]\n" +
                                   acfa::settings::default_menu_text() + "[gamepad]\nlstick = left\nrstick = right\nbackground = true\n" +
                                   acfa::settings::default_gamepad_text());
  acfa::Ini changes = acfa::Ini::parse("[gamepad]\n" + gamepad_changes);
  for (const auto& [k, v] : changes.entries("gamepad")) ini.set("gamepad", k, v);
  load(ini);
}

PadIn pressed(PadInput i) {
  PadIn in;
  in.down = 1u << i;
  return in;
}

// A new press each time: the sample before it sees everything released, so the bindings' record of
// held inputs (and the context each was pressed in) starts empty.
PadOut press(const PadIn& in, bool deliver = true) {
  PadIn rest;
  bool keys[256];
  std::memcpy(keys, g_keys, sizeof keys);
  std::memset(g_keys, 0, sizeof g_keys);
  sample(true, &rest);
  std::memcpy(g_keys, keys, sizeof keys);
  return sample(deliver, &in);
}

// A sequence holds its buttons for at least 0.15 s after the press (bindings.cpp kMinHold): wait
// it out, so the next check starts from rest.
void let_sequences_end() {
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  PadIn rest;
  sample(true, &rest);
}

void dead_zones() {
  expect("zero zone preserves a signed sample", apply_deadzone(-12345, 0), -12345);
  // 20% of 32767 is 6553.4. The next count is 0.6 / 0.8 = 0.75, rounded to 1.
  expect("stick inside", apply_deadzone(6553, 20), 0);
  expect("stick just outside", apply_deadzone(6554, 20), 1);
  expect("negative edge", apply_deadzone(-6554, 20), -1);
  expect("full stick", apply_deadzone(32767, 50), 32767);
  expect("negative limit", apply_deadzone(-32768, 50), -32768);
  // 25% of 32767 is 8191.75. (16384 - 8191.75) / 0.75 = 10923.
  expect("rescaled stick", apply_deadzone(16384, 25), 10923);
  expect("negative stick mirrors", apply_deadzone(-16384, 25), -10923);
  // 20% of 255 is 51. 153 is halfway from 51 to 255.
  expect("trigger edge", apply_deadzone(51, 20, 255), 0);
  expect("trigger just outside", apply_deadzone(52, 20, 255), 1);
  expect("trigger half", apply_deadzone(153, 20, 255), 128);
  expect("trigger full", apply_deadzone(255, 20, 255), 255);

  load_with("deadzone.leftx = 20\ndeadzone.lefty = 25\ndeadzone.rightx = 60\ndeadzone.righty = -3\n"
            "deadzone.l2 = 20\ndeadzone.r2 = 12x\n");
  XINPUT_GAMEPAD p{0x1000, 153, 101, 6553, -16384, 12000, 4444};
  rt::pads::apply_deadzones(p);
  expect("LX rests", p.sThumbLX, 0);
  expect("LY rescales", p.sThumbLY, -10923);
  expect("RX capped at 50%", deadzone(kPadRightX), 50);
  expect("RX rests", p.sThumbRX, 0);
  expect("RY clamped to zero percent", p.sThumbRY, 4444);
  expect("L2 rescales", p.bLeftTrigger, 128);
  expect("malformed R2 uses default", p.bRightTrigger, 101);
  expect("digital buttons unchanged", p.wButtons, 0x1000);
  load_with("");
  for (auto axis : kPadAxes) expect("missing zone is zero", deadzone(axis), 0);
}

void defaults_are_the_console_layout() {
  load_with("");
  g_context = rt::game::InputContext::Menu;
  const struct {
    PadInput in;
    u16 d1, d2;
    const char* name;
  } kCases[] = {
      {kPadA, 0, CROSS, "A"},         {kPadB, 0, CIRCLE, "B"},       {kPadX, 0, SQUARE, "X"},       {kPadY, 0, TRIANGLE, "Y"},
      {kPadLB, 0, L1, "LB"},          {kPadRB, 0, R1, "RB"},         {kPadLS, L3, 0, "LS"},         {kPadRS, R3, 0, "RS"},
      {kPadBack, SELECT, 0, "Back"},  {kPadStart, START, 0, "Start"}, {kPadTouchpad, SELECT, 0, "Touchpad"},
      {kPadDpadUp, UP, 0, "DpadUp"},  {kPadDpadDown, DOWN, 0, "DpadDown"}, {kPadDpadLeft, LEFT, 0, "DpadLeft"},
      {kPadDpadRight, RIGHT, 0, "DpadRight"}, {kPadGuide, 0, 0, "Guide"}, {kPadPaddle1, 0, 0, "Paddle1"}, {kPadMisc1, 0, 0, "Misc1"},
  };
  for (rt::game::InputContext at : {rt::game::InputContext::Menu, rt::game::InputContext::Gameplay, rt::game::InputContext::Screen}) {
    g_context = at;
    for (const auto& c : kCases) {
      PadOut o = press(pressed(c.in));
      expect((std::string("default d1 of ") + c.name).c_str(), o.d1, c.d1);
      expect((std::string("default d2 of ") + c.name).c_str(), o.d2, c.d2);
    }
  }
}

void triggers_pass_their_travel() {
  load_with("");
  PadIn in;
  in.lt = 200;
  in.down = 1u << kPadLT;  // past the threshold
  in.rt = 20;              // below it: no button, but the travel still counts (the half press)
  PadOut o = press(in);
  expect("LT travel on l2", o.l2p, 200);
  expect("RT travel on r2", o.r2p, 20);
  expect("no digital press from the triggers", o.d2, 0);
  PadOut rest = press(PadIn{});
  expect("resting trigger: no pressure asked", rest.l2p, -1);
  // A trigger on another control is a button.
  load_with("cross = RT\nr2 =\n");
  expect("RT as a button", press(in).d2, 0);  // travel 20: not down
  in.rt = 90;
  in.down |= 1u << kPadRT;
  expect("RT as cross", press(in).d2, CROSS);
  // A button on r2 presses it fully, whatever the trigger says.
  load_with("r2 = RT, Paddle2\n");
  PadIn both;
  both.rt = 50;
  both.down = (1u << kPadRT) | (1u << kPadPaddle2);
  o = press(both);
  expect("button on r2: full pressure", o.r2p, 255);
  expect("button on r2: the button", o.d2, R2);
}

void sticks_follow_their_setting() {
  PadIn in;
  in.lx = 10, in.ly = 200, in.rx = 128, in.ry = 0;
  load_with("");
  PadOut o = press(in);
  expect("lx", o.lx, 10), expect("ly", o.ly, 200), expect("rx", o.rx, 128), expect("ry", o.ry, 0);
  load_with("lstick = right\nrstick = left\n");
  o = press(in);
  expect("swapped lx", o.lx, 128), expect("swapped ly", o.ly, 0), expect("swapped rx", o.rx, 10), expect("swapped ry", o.ry, 200);
  load_with("rstick = none\n");
  o = press(in);
  expect("no right stick: rx", o.rx, -1), expect("no right stick: ry", o.ry, -1), expect("left stays", o.lx, 10);
  // A button on a stick direction overrides the stick on that axis only.
  load_with("lstick_up = DpadUp\n");
  in.down = 1u << kPadDpadUp;
  o = press(in);
  expect("button up: ly", o.ly, 0), expect("button up: lx stays", o.lx, 10), expect("button up: the D-pad too", o.d1, UP);
}

void buttons_can_be_swapped() {
  load_with("cross = B\ncircle = A\n");
  expect("A as circle", press(pressed(kPadA)).d2, CIRCLE);
  expect("B as cross", press(pressed(kPadB)).d2, CROSS);
  load_with("cross =\n");
  expect("unbound A", press(pressed(kPadA)).d2, 0);
}

void descriptions_follow_the_pad() {
  auto words = [](const char* what, const std::string& got, const char* want) {
    ++g_checked;
    if (got == want) return;
    ++g_failed;
    std::printf("FAIL %s: got '%s', expected '%s'\n", what, got.c_str(), want);
  };
  load_with("");
  // REGULAR-A before the first mission, in setup order. Menu actions are independent of KEY ASSIGN.
  const struct {
    PadInput input;
    const char *pad, *mission, *menu;
  } questions[] = {
      {kPadA, "CROSS", "right arm weapon", "choose"}, {kPadB, "CIRCLE", "switch right weapon", "back"},
      {kPadX, "SQUARE", "left arm weapon", "square button"}, {kPadY, "TRIANGLE", "switch left weapon", "triangle button"},
      {kPadLB, "L1", "overed boost", "previous page"}, {kPadRB, "R1", "shoulder weapon", "next page"},
      {kPadLT, "L2", "boost", "nothing"}, {kPadRT, "R2", "quick boost", "nothing"},
      {kPadLeftX, "L STICK LEFT", "move left", "nothing"}, {kPadLeftY, "L STICK UP", "move forward", "nothing"},
      {kPadRightX, "R STICK LEFT", "turn left", "nothing"}, {kPadRightY, "R STICK UP", "look up", "nothing"},
      {kPadDpadUp, "D-PAD UP", "nothing", "up"}, {kPadDpadDown, "D-PAD DOWN", "nothing", "down"},
      {kPadDpadLeft, "D-PAD LEFT", "nothing", "left"}, {kPadDpadRight, "D-PAD RIGHT", "nothing", "right"},
      {kPadStart, "START", "pause", "start / key guide"}, {kPadBack, "SELECT", "nothing", "select button"},
      {kPadLS, "L3", "L3 button", "nothing"}, {kPadRS, "R3", "reset view", "nothing"},
  };
  for (auto q : questions) {
    auto d = describe_pad(q.input);
    words(q.pad, d.pad, q.pad);
    words(q.pad, d.mission, q.mission);
    words(q.pad, d.menu, q.menu);
  }
  expect("before a mission", describe_pad(kPadA).using_default, true);
  load_with("cross = B\ncircle = A\nlstick = right\nrstick = left\n");
  auto a = describe_pad(kPadA);
  words("A moved", a.pad, "CIRCLE");
  words("A mission", a.mission, "switch right weapon");
  words("A menu", a.menu, "back");
  words("B mission", describe_pad(kPadB).mission, "right arm weapon");
  words("left stick up", describe_pad(kPadLeftY).mission, "look up");
  words("right stick right", describe_pad(kPadRightX, true).mission, "move right");
  load_with("cross =\nrstick = none\nassault_armor = Paddle1\nlstick_up = DpadUp\n");
  words("unbound A", describe_pad(kPadA).mission, "nothing");
  words("disabled stick", describe_pad(kPadRightY).mission, "nothing");
  words("paddle", describe_pad(kPadPaddle1).mission, "assault armor");
  words("menu paddle", describe_pad(kPadPaddle1).menu, "nothing");
  words("button as stick", describe_pad(kPadDpadUp).mission, "move forward");
  load_with("l2 = A\nr2 = A\nassault_armor = A\n");
  words("four actions", describe_pad(kPadA).mission, "right arm weapon, boost, quick boost and more");
}

void sequences_run_from_buttons_in_missions_only() {
  load_with("assault_armor = Paddle1\nhalf_boost = Paddle3\n");
  g_context = rt::game::InputContext::Gameplay;
  // REGULAR-A: weapon switches on Circle and Triangle, overed boost on L1, quick boost on R2.
  expect("assault armor", press(pressed(kPadPaddle1)).d2, CIRCLE | TRIANGLE | L1);
  PadOut half = press(pressed(kPadPaddle3));
  expect("half boost: pressure below the firing point", half.r2p, 180);
  expect("half boost: R2 not pressed by the bindings", half.d2 & R2, 0);
  let_sequences_end();
  g_context = rt::game::InputContext::Menu;
  expect("assault armor in a menu", press(pressed(kPadPaddle1)).d2, 0);
  let_sequences_end();
}

void buttons_are_buttons_keys_are_actions() {
  // A KEY ASSIGN that puts the shoulder weapon on Cross: the keyboard's r1 key (E) follows the
  // action, the controller's RB stays R1 (the game's assignment then gives it its meaning).
  load_with("");
  const u8 regular_a[rt::game::kSlotCount] = {0x00, 0x01, 0x02, 0x03, 0x06, 0x07, 0x04, 0x05, 0x11, 0x10,
                                              0x0d, 0x0c, 0x0f, 0x0b, 0x0a, 0x0e, 0x08, 0x09, 0x13};
  std::memcpy(g_assignment, regular_a, sizeof regular_a);
  g_assignment[rt::game::kSlotShoulder] = 0x0b;  // Cross
  g_have_assignment = true;
  g_context = rt::game::InputContext::Gameplay;
  g_keys['E'] = true;
  expect("key E: the shoulder weapon's button", press(PadIn{}).d2, CROSS);
  g_keys['E'] = false;
  expect("RB: R1 itself", press(pressed(kPadRB)).d2, R1);
  auto cross = describe_pad(kPadA);
  expect("live assignment", cross.using_default, false);
  expect("both Cross actions", cross.mission == "right arm weapon, shoulder weapon", true);
  expect("Cross still chooses", cross.menu == "choose", true);
  expect("R1 lost its action", describe_pad(kPadRB).mission == "nothing", true);
  g_assignment[rt::game::kSlotBoost] = 0x14;
  g_assignment[rt::game::kSlotStrafeLeft] = 0xff;
  expect("boost on D-pad", describe_pad(kPadDpadUp).mission == "boost", true);
  expect("unassigned strafe", describe_pad(kPadLeftX).mission == "nothing", true);
  g_have_assignment = false;
}

void focus_gates_the_keyboard_not_the_controller() {
  load_with("");
  g_context = rt::game::InputContext::Menu;
  g_focus = false;
  g_keys[VK_RETURN] = true;  // [menu] cross
  PadIn a = pressed(kPadA);
  expect("without focus: the controller counts", sample(true, &a).d2, CROSS);
  PadIn rest;
  expect("without focus: the keyboard does not", sample(true, &rest).d2, 0);
  expect("without focus or controller: nothing", sample(true, nullptr).d2, 0);
  g_focus = true;
  expect("with focus: the keyboard counts", sample(true, &rest).d2, CROSS);
  g_keys[VK_RETURN] = false;
}

void settings_shortcut() {
  expect("F2 is reserved", bindable(key_code("F2")), 0);
  expect("F3 can be bound", bindable(key_code("F3")), 1);
  load_with("settings_combo = off\n");
  expect("combo off", rt::cfg().settings_combo, 0);
  load_with("start = Paddle1\nselect = Touchpad\n");
  expect("combo defaults on", rt::cfg().settings_combo, 1);
  g_context = rt::game::InputContext::Menu;
  g_keys[VK_TAB] = true;
  PadIn pad = pressed(kPadTouchpad);
  u16 controller;
  auto keys = sample(true, &pad, &controller);
  expect("keyboard START stays separate", keys.d1, START);
  expect("only SELECT on the controller", controller, SELECT);
  pad.down |= 1u << kPadPaddle1;
  keys = sample(true, &pad, &controller);
  expect("both mapped buttons", controller, START | SELECT);
  expect("same START on keyboard too", keys.d1, START);
  g_keys[VK_TAB] = false;
  pad.down = 0;
  pad.suppressed = 1u << kPadPaddle1;
  expect("closing button stays away from play", sample(true, &pad).d1, 0);
  sample(true, &pad, &controller);
  expect("combo still sees held START", controller, START);
}

void names_round_trip() {
  for (u32 i = 0; i < kPadInputCount; ++i) {
    std::string name = input_name(kPad + i);
    expect(("name of pad input " + std::to_string(i)).c_str(), !name.empty(), 1);
    expect(("code of " + name).c_str(), pad_code(name), kPad + i);
  }
  expect("a key name is not a pad input", pad_code("Space"), 0);
  expect("Paddle1 is the first paddle bit", pad_code("Paddle1") - kPad, kPadPaddle1);
}

}  // namespace

int main() {
  dead_zones();
  defaults_are_the_console_layout();
  triggers_pass_their_travel();
  sticks_follow_their_setting();
  buttons_can_be_swapped();
  descriptions_follow_the_pad();
  sequences_run_from_buttons_in_missions_only();
  buttons_are_buttons_keys_are_actions();
  focus_gates_the_keyboard_not_the_controller();
  names_round_trip();
  settings_shortcut();
  std::printf("%d checks, %d failed\n", g_checked, g_failed);
  return g_failed ? 1 : 0;
}
