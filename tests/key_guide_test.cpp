#include "runtime/key_guide.h"

#include <cmath>
#include <cstdio>
#include <limits>

#include "common/ini.h"
#include "common/settings_file.h"
#include "runtime/config.h"
#include "runtime/game/key_assign.h"
#include "runtime/game/key_guide.h"
#include "runtime/game/menu_mouse.h"
#include "runtime/input.h"
#include "runtime/log.h"

// Use the real settings reader and sampler without a window, a guest or a controller.
namespace rt {
Config& cfg() {
  static Config config;
  return config;
}
Level log_level() { return Level::Fatal; }
void log_write(Level, const char*, const std::string&) {}
bool input_has_focus() { return true; }
static u32 pressed = 0;
bool input_key_down(u32 code) { return code == pressed; }
void input_taps_take(std::array<bool, 256>*, u32*) {}
bool input_mouse_button(int) { return false; }
s32 input_mouse_wheel_take() { return 0; }
namespace game {
InputContext input_context() { return InputContext::Menu; }
bool start_screen() { return false; }
void note_menu_key() {}
bool key_assignment(u8[kSlotCount]) { return false; }
}  // namespace game
}  // namespace rt

namespace {

using namespace rt::keyguide;
using enum Control;
using rt::pads::Setup;
namespace bindings = rt::bindings;
using Icons = std::vector<Icon>;

int checks = 0, failed = 0;
void check(bool ok, int line, const char* what) {
  ++checks;
  if (!ok) {
    std::printf("FAIL line %d: %s\n", line, what);
    ++failed;
  }
}
#define CHECK(...) check((__VA_ARGS__), __LINE__, #__VA_ARGS__)

Icon key(const char* name) { return {Kind::Key, 0, 0, false, {}, name}; }
Icon game(Control c) { return {Kind::Game, 0, 0, false, c}; }

acfa::Ini defaults() {
  return acfa::Ini::parse(std::string("[keyboard]\n") + acfa::settings::default_keyboard_text() +
                          "[menu]\n" + acfa::settings::default_menu_text() +
                          "[gamepad]\n" + acfa::settings::default_gamepad_text());
}

Source load(const acfa::Ini& ini, u32 device = 0) {
  bindings::load(ini);
  Source source;
  source.device = device;
  source.layout = bindings::menu_layout(device != 0);
  return source;
}

void glyphs() {
  constexpr Control expected[] = {Up, Down, Left, Right, Circle, Cross, Triangle, Square, R1, R2,
                                  L1, L2, RightStick, LeftStick, Start, Select, R3, L3};
  for (size_t i = 0; i < std::size(expected); ++i) CHECK(from_glyph(char16_t(u'a' + i)) == expected[i]);
  for (char16_t c : {u'`', u's', u'z', u'x', u'\0', u'\u2190'}) CHECK(!from_glyph(c));
}

void keyboard() {
  auto ini = defaults();
  auto s = load(ini);
  Icon left{Kind::MouseButton, 0}, right{Kind::MouseButton, 1};
  Icon wheel_up{Kind::Wheel, 0, 1}, wheel_down{Kind::Wheel, 0, -1};
  CHECK(resolve(Up, s) == Icons{key("UP"), key("W"), wheel_up});
  CHECK(resolve(Down, s) == Icons{key("DOWN"), key("S"), wheel_down});
  CHECK(resolve(Left, s) == Icons{key("LEFT"), key("A")});
  CHECK(resolve(Right, s) == Icons{key("RIGHT"), key("D")});
  CHECK(resolve(Cross, s) == Icons{key("ENTER"), key("SPACE"), left});
  CHECK(resolve(Circle, s) == Icons{key("ESCAPE"), key("BACKSPACE"), key("C"), right});
  CHECK(resolve(Start, s) == Icons{key("TAB")});
  CHECK(resolve(Select, s) == Icons{});
  CHECK(resolve(Square, s) == Icons{});
  CHECK(resolve(L2, s) == Icons{});
  CHECK(resolve(LeftStick, s) == Icons{});
  CHECK(resolve(RightStick, s) == Icons{});
  auto row = display_row(u"abcd", s);
  CHECK(row.size() == 10);
  const char* order[] = {"UP", "DOWN", "LEFT", "RIGHT", "W", "S", "A", "D"};
  for (size_t i = 0; i < 8; ++i) CHECK(row.size() > i && row[i].key == order[i] && row[i].rank == i / 4);
  CHECK(row.size() == 10 && row[8].kind == Kind::Wheel && row[8].direction == 1 && row[8].rank == 2 &&
        row[9].kind == Kind::Wheel && row[9].direction == -1 && row[9].rank == 2);
  CHECK(display_row(u"p", s) == Icons{{Kind::Dash}});
  CHECK(!resolve_row(u"dzc", s));
  CHECK(!resolve_row(std::u16string_view(u"o\0a", 3), s));

  s.mouse = Mouse::Off;
  CHECK(resolve(Cross, s) == Icons{key("ENTER"), key("SPACE")});
  CHECK(resolve(Circle, s) == Icons{key("ESCAPE"), key("BACKSPACE"), key("C")});
  CHECK(resolve(Up, s) == Icons{key("UP"), key("W")});

  ini.set("menu", "cross", "Num7");
  ini.set("keyboard", "cross", "P, W, Mouse2");
  auto changed = load(ini);
  CHECK(resolve(Cross, changed) == Icons{key("NUMPAD 7"), key("P"), left});
  CHECK(resolve(Select, changed) == Icons{key("ENTER")});
  CHECK(resolve(L2, changed) == Icons{key("SPACE")});
  CHECK(resolve(Cross, s) == Icons{key("ENTER"), key("SPACE")});  // snapshot survived the reload
  // Check fresh presses against the independent path that generates cellPad's digital words.
  for (auto code : {"Enter", "Space", "W", "P", "Num7"}) {
    rt::pressed = bindings::key_code(code);
    auto pad = bindings::sample(true);
    CHECK(bool(pad.d2 & 0x40) == (rt::pressed == 'P' || rt::pressed == 0x67));
    rt::pressed = 0;
    bindings::sample(true);
  }

  ini.set("menu", "cross", "Mouse3, Mouse4, Mouse5, WheelDown");
  changed = load(ini);
  CHECK(resolve(Cross, changed) == Icons{key("P"), left});
  changed.mouse = Mouse::Captured;
  CHECK(resolve(Cross, changed) == Icons{{Kind::MouseButton, 2}, {Kind::MouseButton, 3},
                                         {Kind::MouseButton, 4}, wheel_down, key("P"), right});
}

void joystick() {
  const std::string guid = "030000004f04000008b1000010010000";
  Setup setup({}, guid, guid + ",Stick,a:b1,b:b2,x:b6,dpup:h1.8,lefttrigger:-a3~,leftx:a4~,lefty:a2,righttrigger:+a0,",
              "a:b6,");
  CHECK(setup.done());
  auto s = load(defaults(), 42);
  s.labels.style = PadStyle::Joystick;
  s.setup = {setup.menu_layout(), setup.mission()};
  CHECK(resolve(Cross, s) == Icons{{Kind::Button, 6}});
  CHECK(resolve(Triangle, s) == Icons{});
  CHECK(resolve(Square, s) == Icons{});  // b6 taken by Cross
  CHECK(resolve(Up, s) == Icons{{Kind::Hat, 1, 8}});
  CHECK(resolve(L2, s) == Icons{{Kind::Axis, 3, -1, true}});
  CHECK(resolve(R2, s) == Icons{{Kind::Axis, 0, 1}});
  CHECK(resolve(LeftStick, s) == Icons{{Kind::Axis, 4, 0, true}, {Kind::Axis, 2}});
  auto stick = display_row(u"n", s);
  CHECK(stick.size() == 1 && stick[0].key == "AXES 4 / 2");
  CHECK(display_row(u"l", s).at(0).key == "AXIS 3 -");
  CHECK(display_row(u"j", s).at(0).key == "AXIS 0 +");
  CHECK(display_row(u"a", s).at(0).key == "1");
  CHECK(display_row(u"f", s).at(0).key == "6");
  CHECK(resolve(RightStick, s) == Icons{});
  CHECK(resolve_row(u"fea", s) == Icons{{Kind::Button, 6}, {Kind::Button, 2}, {Kind::Hat, 1, 8}});

  auto ini = defaults();
  ini.set("gamepad", "cross", "B, DpadUp");
  ini.set("gamepad", "rstick", "left");
  ini.set("gamepad", "lstick", "none");
  ini.set("gamepad", "lstick_up", "A");
  s = load(ini, 42);
  s.labels.style = PadStyle::Joystick;
  s.setup = {setup.menu_layout(), setup.mission()};
  CHECK(resolve(Cross, s) == Icons{{Kind::Button, 2}, {Kind::Hat, 1, 8}});
  CHECK(resolve(RightStick, s) == Icons{{Kind::Axis, 4, 0, true}, {Kind::Axis, 2}});
  CHECK(resolve(LeftStick, s) == Icons{{Kind::Button, 6}});
  s.setup->menu = Setup({}, guid, guid + ",Stick,a:b1,b:b1,").menu_layout();
  CHECK(!resolve(Circle, s));
}

void pictures_for_pads() {
  using enum PadStyle;
  CHECK(pictures(PS3) == Glyphs::PlayStation);
  CHECK(pictures(PS4) == Glyphs::PlayStation);
  CHECK(pictures(PS5) == Glyphs::PlayStation);
  CHECK(pictures(Xbox360) == Glyphs::Xbox);
  CHECK(pictures(Xbox) == Glyphs::Xbox);
  CHECK(pictures(Switch) == Glyphs::Nintendo);
  CHECK(pictures(Snes) == Glyphs::Nintendo);
  CHECK(pictures(Snes, Glyphs::Xbox) == Glyphs::Xbox);
  CHECK(snes_named("NEXT SNES Controller"));
  CHECK(snes_named("8BitDo SN30 Gamepad"));
  CHECK(snes_named("Super Famicom pad"));
  CHECK(!snes_named("Xbox 360 Controller"));
  CHECK(!snes_named("Nintendo Switch Pro Controller"));
  CHECK(pictures(Standard) == Glyphs::Xbox);
  CHECK(pictures(Unknown) == Glyphs::Xbox);
  CHECK(pictures(Joystick) == Glyphs::Numbers);
  CHECK(pictures(PS5, Glyphs::Nintendo) == Glyphs::Nintendo);
  CHECK(pictures(Joystick, Glyphs::PlayStation) == Glyphs::PlayStation);

  auto s = load(defaults(), 9);
  s.extras = 0;
  auto pills = [&](PadStyle style, const char* start, const char* select) {
    s.labels.style = style;
    auto row = display_row(u"op", s);
    CHECK(row.size() == 2 && row[0].key == start && row[1].key == select);
  };
  pills(PS3, "START", "SELECT");
  pills(PS4, "OPTIONS", "SHARE");
  pills(PS5, "OPTIONS", "CREATE");
  pills(Xbox360, "START", "BACK");
  pills(Xbox, "MENU", "VIEW");
  pills(Switch, "+", "-");
  pills(Snes, "START", "SELECT");
  {
    // A SNES pad: letters as printed (B south, A east, Y west, X north), L and R, and nothing
    // for the triggers, sticks and stick clicks it does not have.
    auto pad = s;
    pad.labels = {Snes};
    using namespace bindings;
    pad.missing = u64(1) << kPadLT | u64(1) << kPadRT | u64(1) << kPadLS | u64(1) << kPadRS |
                  u64(1) << kPadLeftX | u64(1) << kPadLeftY | u64(1) << kPadRightX | u64(1) << kPadRightY;
    CHECK(display_row(u"f", pad).at(0).key == "B");
    CHECK(display_row(u"e", pad).at(0).key == "A");
    CHECK(display_row(u"g", pad).at(0).key == "X");
    CHECK(display_row(u"h", pad).at(0).key == "Y");
    CHECK(display_row(u"i", pad).at(0).key == "R");
    CHECK(display_row(u"k", pad).at(0).key == "L");
    for (auto control : {R2, L2, R3, L3, RightStick, LeftStick}) {
      auto r = resolve(control, pad);
      CHECK(r && r->empty());
    }
    CHECK(display_row(u"j", pad).at(0).kind == Kind::Dash);
    auto full = pad;
    full.missing = 0;
    CHECK(resolve(R2, full) == Icons{game(R2)});
  }
  s.labels.face = {"B", "A", "Y", "X"};
  auto east = display_row(u"e", s).at(0);
  CHECK(east.key == "A" && east.glyphs == Glyphs::Nintendo);
  s.choice = Glyphs::Xbox;
  CHECK(display_row(u"e", s).at(0).key == "B");
  s.choice = Glyphs::Numbers;
  east = display_row(u"e", s).at(0);
  CHECK(east.key == "A" && east.glyphs == Glyphs::Numbers);

  const std::string guid = "030000004f04000008b1000010010000";
  Setup setup({}, guid, guid + ",Stick,a:b1,righttrigger:b6,dpdown:h0.4,dpup:h0.1,"
              "lefttrigger:-a3~,leftshoulder:+a3,rightx:a4,righty:a2,",
              "a:b6,b:b7,x:h0.4,y:-a3,leftx:a4~,lefty:a2,");
  s.setup = {setup.menu_layout(), setup.mission()};
  s.labels = {Joystick};
  s.choice = Glyphs::Xbox;
  auto row = display_row(u"fehgn", s);
  CHECK(row.size() == 5);
  CHECK(row[0].kind == Kind::Game && row[0].control == R2 && row[0].key == "RT" && row[0].glyphs == Glyphs::Xbox);
  CHECK(row[1].kind == Kind::Button && row[1].key == "7");
  CHECK(row[2].kind == Kind::Game && row[2].control == Down);
  CHECK(row[3].kind == Kind::Game && row[3].control == L2 && row[3].key == "LT");
  CHECK(row[4].kind == Kind::Game && row[4].control == RightStick);
  s.choice = Glyphs::Numbers;
  CHECK(resolve(Cross, s) == Icons{{Kind::Button, 6}});
  CHECK(resolve(Square, s) == Icons{{Kind::Hat, 0, 4}});
  s.choice = Glyphs::Auto;
  CHECK(resolve(Cross, s) == Icons{{Kind::Button, 6}});
  s.labels = {PS5};
  CHECK(resolve(Cross, s) == Icons{game(R2)});
  CHECK(display_row(u"f", s).at(0).key == "R2");
  s.extras = 1u << bindings::kPadTouchpad;
  CHECK(display_row(u"p", s).at(0).key == "TOUCHPAD");
  Setup split({}, guid, guid + ",Stick,lefttrigger:-a1,righttrigger:+a1,dpright:h0.2,", "a:a1,b:h0.8,");
  s.setup = {split.menu_layout(), split.mission()};
  CHECK(resolve(Cross, s) == Icons{{Kind::Axis, 1}});  // no single position owns the whole axis
  CHECK(resolve(Circle, s) == Icons{{Kind::Hat, 0, 8}});  // same hat, different direction
  s.choice = Glyphs::PlayStation;
  s.labels = {Standard, {"A", "B", "X", "Y"}};
  s.setup.reset();
  CHECK(display_row(u"f", s).at(0).key == "CROSS");
  CHECK(display_row(u"o", s).at(0).key == "START");
}

void ordinary() {
  auto ini = defaults();
  auto s = load(ini, 7);
  CHECK(resolve(Cross, s) == Icons{game(Cross)});
  CHECK(resolve(LeftStick, s) == Icons{game(LeftStick)});
  CHECK(!resolve(Select, s));  // touchpad availability unknown
  s.extras = 1u << bindings::kPadTouchpad;
  CHECK(display_row(u"p", s).at(1).key == "TOUCHPAD");
  s.extras = 0;
  CHECK(resolve(Select, s) == Icons{game(Select)});
  CHECK(display_row(u"f", s).at(0).key == "A");
  s.labels = {PadStyle::PS5};
  CHECK(display_row(u"fo", s).at(0).key == "CROSS");
  CHECK(display_row(u"fo", s).at(1).key == "OPTIONS");
  s.labels.touchpad_back = true;
  auto select = display_row(u"p", s);
  CHECK(select.size() == 2 && select[0].key == "CREATE" && select[1].key == "TOUCHPAD");
  s.labels = {PadStyle::Switch, {"X", "Y", "A", "B"}};
  CHECK(display_row(u"f", s).at(0).key == "X");  // reported label wins over family
  CHECK(display_row(u"j", s).at(0).key == "ZR");
  ini.set("gamepad", "cross", "B");
  ini.set("gamepad", "circle", "A, LT");
  ini.set("gamepad", "lstick", "right");
  ini.set("gamepad", "square", "Paddle1");
  s = load(ini, 7);
  CHECK(resolve(Cross, s) == Icons{game(Circle)});
  CHECK(resolve(Circle, s) == Icons{game(Cross), game(L2)});
  CHECK(resolve(LeftStick, s) == Icons{game(RightStick)});
  CHECK(!resolve(Square, s));
  s.extras = 1u << bindings::kPadPaddle1;
  CHECK(display_row(u"h", s).at(0).key == "PADDLE1");
  s.extras = 0;
  CHECK(resolve(Square, s) == Icons{});
  CHECK(resolve_row(u"fo", s) == Icons{game(Circle), game(Start)});
  auto trigger = game(L2);
  trigger.rank = 1;
  CHECK(resolve_row(u"fe", s) == Icons{game(Circle), game(Cross), trigger});
  CHECK(display_row(u"f", s).at(0).key == "B");
  Source missing;
  missing.device = 71;
  CHECK(!resolve(Cross, missing));
  CHECK(!resolve(RightStick, missing));
  s.layout.inputs["cross"] = {'Z'};
  CHECK(!resolve(Cross, s));
  auto fallback = display_row(u"ef", s);
  CHECK(fallback.size() == 2 && fallback[0].key == "CIRCLE" && fallback[1].key == "CROSS");
}

void placement() {
  // At 345, two 30-wide icons plus 3, a rank gap of 9 and a 50-wide alternate
  // end at 467. With the gutter, a 452-wide description on another row just fits.
  RowSize rows[] = {{{{30, 0}, {30, 0}, {50, 1}, {24, 1}}, 80}, {{{19, 0}}, 452}};
  auto p = layout(Guide::Panel, rows);
  CHECK(p[0].x == std::vector<float>{345, 378, 417});
  CHECK(p[0].text == 493 && p[1].text == 493 && p[0].y == 154 && p[1].y == 184);
  rows[1].description = 453;
  p = layout(Guide::Panel, rows);
  CHECK(p[0].x == std::vector<float>{345, 378});
  CHECK(p[0].text == 468 && p[1].text == 468);
  rows[1].description = 100;
  p = layout(Guide::Strip, rows);
  // 1197 - 80 - 3 - (30+3+30+9+50+3+24) = 965. Next edge is 955.
  CHECK(p[0].x == std::vector<float>{965, 998, 1037, 1090});
  CHECK(p[0].text == 1117 && p[1].text == 855 && p[1].x == std::vector<float>{833});
  CHECK(p[0].y == 57 && p[1].y == 57);
}

void fade() {
  // Opening spans 100.02 to 166.70 ms. At 100.2 ms the excess is only
  // 0.18 / 66.68, below one alpha step. Closing spans 90 to 150 ms.
  constexpr double opening[] = {0.0172, 0.0335, 0.0503, 0.0669, 0.0835, 0.1002,
                                0.1171, 0.1338, 0.1505, 0.1671, 0.1838};
  constexpr double closing[] = {0.1333, 0.1164, 0.0996, 0.0830, 0.0662, 0.0496,
                                0.0329, 0.0162, -0.0006, -0.0172, -0.0338};
  for (size_t i = 0; i < 6; ++i) CHECK(panel_opacity(opening[i], 1) == 0);
  CHECK(std::abs(panel_opacity(opening[6], 1) - 0.256) < 0.001);
  CHECK(std::abs(panel_opacity(opening[7], 1) - 0.507) < 0.001);
  CHECK(std::abs(panel_opacity(opening[8], 1) - 0.757) < 0.001);
  for (size_t i = 9; i < std::size(opening); ++i) CHECK(panel_opacity(opening[i], 1) == 1);
  CHECK(std::abs(panel_opacity(closing[0], -1) - 0.722) < 0.001);  // 43.3 / 60
  CHECK(std::abs(panel_opacity(closing[1], -1) - 0.440) < 0.001);
  CHECK(std::abs(panel_opacity(closing[2], -1) - 0.160) < 0.001);
  for (size_t i = 3; i < std::size(closing); ++i) CHECK(panel_opacity(closing[i], -1) == 0);
  CHECK(panel_opacity(std::numeric_limits<double>::quiet_NaN(), 1) == 1);
  CHECK(panel_opacity(-std::numeric_limits<double>::infinity(), -1) == 1);
  CHECK(panel_opacity(0, std::numeric_limits<double>::quiet_NaN()) == 1);
  CHECK(panel_opacity(0, 0) == 1);

  rt::game::Guides frame;
  frame.panel.push_back({u"f", "Confirm"});
  CHECK(frame.visible());
  frame.panel_opacity = 0;
  CHECK(!frame.visible());
  frame.strip.push_back({u"e", "Back"});
  CHECK(frame.visible());
}

void setting() {
  auto ini = defaults();
  auto g = acfa::settings::read_game(ini);
  CHECK(g.key_guide);
  g.key_guide = false;
  acfa::settings::write_game(ini, g);
  CHECK(ini.get("game", "key_guide") == "false");
  CHECK(!acfa::settings::read_game(acfa::Ini::parse(ini.text())).key_guide);
}

void devices() {
  // Times in ms. The keyboard holds the guide for kKeyboardHoldMs after its last press.
  Activity stick, pad;
  s64 t0 = 1000000;
  note_keyboard_mouse(t0);
  rt::pads::RawState raw{{32000}, {0}, {0}};
  stick.sample(17, raw, t0 + 20000);
  raw.axes[0] = 31990;
  stick.sample(17, raw, t0 + 20000);
  CHECK(last_device() == 0);  // a throttle resting at its end is not a press
  raw.buttons[0] = 1;
  stick.sample(17, raw, t0 + 20000);
  CHECK(last_device() == 17);
  note_keyboard_mouse(t0 + 30000);
  raw.axes[0] = 32000;
  stick.sample(17, raw, t0 + 50000);
  raw.buttons[0] = 0;
  stick.sample(17, raw, t0 + 50000);
  CHECK(last_device() == 0);
  pad.sample(23, {{0}, {}, {}}, t0 + 50000);
  pad.sample(23, {{-8000}, {}, {}}, t0 + 50000);
  CHECK(last_device() == 0);
  pad.sample(23, {{-18000}, {}, {}}, t0 + 50000);
  CHECK(last_device() == 23);
  raw.hats[0] = 1;
  stick.sample(17, raw, t0 + 50001);  // controller to controller: at once
  pad.sample(23, {{-20000}, {}, {}}, t0 + 50001);
  CHECK(last_device() == 17);
  pad.sample(23, {{0}, {}, {}}, t0 + 50002);
  pad.sample(23, {{19000}, {}, {}}, t0 + 50002);
  CHECK(last_device() == 23);
  raw.hats[0] = 3;  // up to up-right, still held
  stick.sample(17, raw, t0 + 50003);
  CHECK(last_device() == 23);
  raw.hats[0] = 0;
  stick.sample(17, raw, t0 + 50004);
  raw.hats[0] = 2;
  stick.sample(17, raw, t0 + 50004);
  CHECK(last_device() == 17);

  // A stick beside the keyboard: the keyboard keeps the guide while it is in use.
  s64 k = t0 + 100000;
  note_keyboard_mouse(k);
  auto press = [&](Activity& a, u32 device, s64 at) {
    a.sample(device, {{0}, {}, {0}}, at);
    a.sample(device, {{0}, {}, {1}}, at);
  };
  Activity thumb;
  press(thumb, 31, k + 5000);
  CHECK(last_device() == 0);  // five seconds after a key: held
  press(thumb, 31, k + 9999);
  CHECK(last_device() == 0);
  press(thumb, 31, k + 10000);
  CHECK(last_device() == 31);  // ten seconds of quiet keys: the stick takes it
  note_mouse_motion(k + 10500);  // moving the mouse does not take it back
  CHECK(last_device() == 31);
  press(pad, 23, k + 10600);  // nor does it make another controller wait
  CHECK(last_device() == 23);
  note_keyboard_mouse(k + 20000);
  note_mouse_motion(k + 29000);  // but it counts as use while the keyboard has the guide
  press(thumb, 31, k + 31000);
  CHECK(last_device() == 0);
  press(thumb, 31, k + 38999);
  CHECK(last_device() == 0);
  press(thumb, 31, k + 39000);
  CHECK(last_device() == 31);

  // Someone who never touches the keyboard: a nudged mouse does not make the controller wait.
  DeviceChoice fresh;
  fresh.mouse_moved(5000);
  fresh.controller(23, 5100);
  CHECK(fresh.device() == 23);
  DeviceChoice typed;
  typed.keys(1000);
  typed.mouse_moved(5000);
  typed.controller(23, 12000);  // seven seconds after the mouse moved
  CHECK(typed.device() == 0);
  typed.controller(23, 15000);
  CHECK(typed.device() == 23);
}

}  // namespace

int main() {
  glyphs();
  keyboard();
  joystick();
  pictures_for_pads();
  ordinary();
  placement();
  fade();
  setting();
  devices();
  std::printf("%d checks, %d failed\n", checks, failed);
  return failed ? 1 : 0;
}
