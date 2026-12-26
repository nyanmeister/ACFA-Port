#include "runtime/bindings.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include "runtime/linux/virtual_keys.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>

#include "common/ini.h"
#include "common/settings_file.h"
#include "runtime/config.h"
#include "runtime/game/key_assign.h"
#include "runtime/game/menu_mouse.h"
#include "runtime/input.h"
#include "runtime/log.h"

namespace rt::bindings {
namespace {

// cellPad digital words.
constexpr u16 SELECT = 0x1, L3 = 0x2, R3 = 0x4, START = 0x8, UP = 0x10, RIGHT = 0x20, DOWN = 0x40, LEFT = 0x80;
constexpr u16 L2 = 0x1, R2 = 0x2, L1 = 0x4, R1 = 0x8, TRIANGLE = 0x10, CIRCLE = 0x20, CROSS = 0x40, SQUARE = 0x80;

enum class Kind { D1, D2, Axis, Macro };
// Sequences of the key-only controls (macros): quick turns, their two-stage variants, the
// two-stage quick boost, the quick boost held half pressed, assault armor.
enum Macro { kQuickTurnLeft, kQuickTurnRight, kTwoStageTurnLeft, kTwoStageTurnRight, kTwoStageBoost, kHalfBoost, kAssaultArmor };
struct Control {
  ControlText text;
  Kind kind;
  u16 bit;
  int axis;       // 0 lx, 1 ly, 2 rx, 3 ry
  bool positive;
  int slot;       // REGULAR-A KeySlot, -1 for no action, or the Macro for Kind::Macro

  // Only button keys follow KEY ASSIGN. Stick keys always drive their own direction.
  bool button_action() const { return (kind == Kind::D1 || kind == Kind::D2) && slot >= 0; }
};
using namespace rt::game;
const Control kControls[] = {
    {{"lstick_up", "MOVE FORWARD", "L STICK UP"}, Kind::Axis, 0, 1, false, kSlotMoveForward},
    {{"lstick_down", "MOVE BACK", "L STICK DOWN"}, Kind::Axis, 0, 1, true, kSlotMoveBack},
    {{"lstick_left", "MOVE LEFT", "L STICK LEFT"}, Kind::Axis, 0, 0, false, kSlotStrafeLeft},
    {{"lstick_right", "MOVE RIGHT", "L STICK RIGHT"}, Kind::Axis, 0, 0, true, kSlotStrafeRight},
    {{"rstick_up", "LOOK UP", "R STICK UP"}, Kind::Axis, 0, 3, false, kSlotLookUp},
    {{"rstick_down", "LOOK DOWN", "R STICK DOWN"}, Kind::Axis, 0, 3, true, kSlotLookDown},
    {{"rstick_left", "TURN LEFT", "R STICK LEFT"}, Kind::Axis, 0, 2, false, kSlotRotateLeft},
    {{"rstick_right", "TURN RIGHT", "R STICK RIGHT"}, Kind::Axis, 0, 2, true, kSlotRotateRight},
    {{"cross", "RIGHT ARM WEAPON", "CROSS"}, Kind::D2, CROSS, 0, false, kSlotRightWeapon},
    {{"square", "LEFT ARM WEAPON", "SQUARE"}, Kind::D2, SQUARE, 0, false, kSlotLeftWeapon},
    {{"r1", "SHOULDER WEAPON", "R1"}, Kind::D2, R1, 0, false, kSlotShoulder},
    {{"circle", "SWITCH RIGHT WEAPON", "CIRCLE"}, Kind::D2, CIRCLE, 0, false, kSlotSwitchRight},
    {{"triangle", "SWITCH LEFT WEAPON", "TRIANGLE"}, Kind::D2, TRIANGLE, 0, false, kSlotSwitchLeft},
    {{"l2", "BOOST", "L2"}, Kind::D2, L2, 0, false, kSlotBoost},
    {{"r2", "QUICK BOOST", "R2"}, Kind::D2, R2, 0, false, kSlotQuickBoost},
    {{"l1", "OVERED BOOST", "L1"}, Kind::D2, L1, 0, false, kSlotOveredBoost},
    {{"r3", "RESET VIEW", "R3"}, Kind::D1, R3, 0, false, kSlotResetView},
    {{"l3", "L3 BUTTON", "L3"}, Kind::D1, L3, 0, false, kSlotLock},
    {{"start", "PAUSE", "START"}, Kind::D1, START, 0, false, kSlotPause},
    {{"select", "SELECT BUTTON", "SELECT"}, Kind::D1, SELECT, 0, false, -1},
    {{"up", "MENU UP", "D-PAD UP"}, Kind::D1, UP, 0, false, -1},
    {{"down", "MENU DOWN", "D-PAD DOWN"}, Kind::D1, DOWN, 0, false, -1},
    {{"left", "MENU LEFT", "D-PAD LEFT"}, Kind::D1, LEFT, 0, false, -1},
    {{"right", "MENU RIGHT", "D-PAD RIGHT"}, Kind::D1, RIGHT, 0, false, -1},
    {{"quick_turn_left", "QUICK TURN LEFT", "R STICK + QB"}, Kind::Macro, 0, 0, false, kQuickTurnLeft},
    {{"quick_turn_right", "QUICK TURN RIGHT", "R STICK + QB"}, Kind::Macro, 0, 0, false, kQuickTurnRight},
    {{"two_stage_turn_left", "2-STAGE QUICK TURN LEFT", "R STICK + QB 2-STAGE"}, Kind::Macro, 0, 0, false, kTwoStageTurnLeft},
    {{"two_stage_turn_right", "2-STAGE QUICK TURN RIGHT", "R STICK + QB 2-STAGE"}, Kind::Macro, 0, 0, false, kTwoStageTurnRight},
    {{"two_stage_boost", "2-STAGE QUICK BOOST", "QB HALF, THEN FULL"}, Kind::Macro, 0, 0, false, kTwoStageBoost},
    {{"half_boost", "QUICK BOOST HALF PRESS", "QB HALF (HOLD)"}, Kind::Macro, 0, 0, false, kHalfBoost},
    {{"assault_armor", "ASSAULT ARMOR", "SWITCHES + OB"}, Kind::Macro, 0, 0, false, kAssaultArmor},
};
constexpr size_t kControlCount = std::size(kControls);

// The MENU KEYS page: what the controls do in the game's menus.
const ControlText kMenuText[] = {
    {"up", "UP", "D-PAD UP"},           {"down", "DOWN", "D-PAD DOWN"},        {"left", "LEFT", "D-PAD LEFT"},
    {"right", "RIGHT", "D-PAD RIGHT"},  {"cross", "CHOOSE", "CROSS"},          {"circle", "BACK", "CIRCLE"},
    {"start", "START / KEY GUIDE", "START"}, {"l1", "PREVIOUS PAGE", "L1"},    {"r1", "NEXT PAGE", "R1"},
    {"triangle", "TRIANGLE BUTTON", "TRIANGLE"}, {"square", "SQUARE BUTTON", "SQUARE"}, {"select", "SELECT BUTTON", "SELECT"},
};

// What an input code of the game's assignment (key_assign.h) presses on the pad.
struct PadElem {
  bool valid = false;
  Kind kind = Kind::D1;
  u16 bit = 0;
  int axis = 0;
  bool positive = false;
};
PadElem elem_of_code(u8 code) {
  static const PadElem kSticks[8] = {
      {true, Kind::Axis, 0, 1, false}, {true, Kind::Axis, 0, 1, true}, {true, Kind::Axis, 0, 0, true}, {true, Kind::Axis, 0, 0, false},
      {true, Kind::Axis, 0, 3, false}, {true, Kind::Axis, 0, 3, true}, {true, Kind::Axis, 0, 2, true}, {true, Kind::Axis, 0, 2, false},
  };
  if (code < 8) return kSticks[code];
  switch (code) {
    case 0x08: return {true, Kind::D2, CIRCLE};
    case 0x09: return {true, Kind::D2, TRIANGLE};
    case 0x0a: return {true, Kind::D2, SQUARE};
    case 0x0b: return {true, Kind::D2, CROSS};
    case 0x0c: return {true, Kind::D2, L1};
    case 0x0d: return {true, Kind::D2, L2};
    case 0x0e: return {true, Kind::D2, R1};
    case 0x0f: return {true, Kind::D2, R2};
    case 0x10: return {true, Kind::D1, L3};
    case 0x11: return {true, Kind::D1, R3};
    case 0x12: return {true, Kind::D1, SELECT};
    case 0x13: return {true, Kind::D1, START};
    // The D-pad in the stick codes' order (the operator's button bits 0x1, 0x2, 0x8, 0x4: the
    // Xbox 360 layout of up, down, right, left; GAME_NOTES "Input mechanics measured").
    case 0x14: return {true, Kind::D1, UP};
    case 0x15: return {true, Kind::D1, DOWN};
    case 0x16: return {true, Kind::D1, RIGHT};
    case 0x17: return {true, Kind::D1, LEFT};
    default: return {};  // none (0xfe; SIMPLE's strafe slots hold 0xff)
  }
}
// The REGULAR-A assignment: the meaning of the buttons when the game's is not known yet.
constexpr u8 kDefaultCodes[kSlotCount] = {0x00, 0x01, 0x02, 0x03, 0x06, 0x07, 0x04, 0x05, 0x11, 0x10,
                                          0x0d, 0x0c, 0x0f, 0x0b, 0x0a, 0x0e, 0x08, 0x09, 0x13};

bool mission_codes(u8 (&codes)[kSlotCount]) {
  if (game::key_assignment(codes)) return true;
  std::memcpy(codes, kDefaultCodes, sizeof codes);
  return false;
}

struct KeyName {
  const char* name;
  u32 code;
};
const KeyName kKeys[] = {
    {"Space", VK_SPACE},        {"Enter", VK_RETURN},       {"Escape", VK_ESCAPE},      {"Tab", VK_TAB},
    {"Backspace", VK_BACK},     {"Shift", VK_SHIFT},        {"Ctrl", VK_CONTROL},       {"Alt", VK_MENU},
    {"Up", VK_UP},              {"Down", VK_DOWN},          {"Left", VK_LEFT},          {"Right", VK_RIGHT},
    {"Home", VK_HOME},          {"End", VK_END},            {"PageUp", VK_PRIOR},       {"PageDown", VK_NEXT},
    {"Insert", VK_INSERT},      {"Delete", VK_DELETE},      {"CapsLock", VK_CAPITAL},   {"Semicolon", VK_OEM_1},
    {"Equals", VK_OEM_PLUS},    {"Comma", VK_OEM_COMMA},    {"Minus", VK_OEM_MINUS},    {"Period", VK_OEM_PERIOD},
    {"Slash", VK_OEM_2},        {"Backquote", VK_OEM_3},    {"LBracket", VK_OEM_4},     {"Backslash", VK_OEM_5},
    {"RBracket", VK_OEM_6},     {"Quote", VK_OEM_7},        {"NumAdd", VK_ADD},         {"NumSubtract", VK_SUBTRACT},
    {"NumMultiply", VK_MULTIPLY}, {"NumDivide", VK_DIVIDE}, {"NumDecimal", VK_DECIMAL}, {"Mouse1", kMouse + 0},
    {"Mouse2", kMouse + 1},     {"Mouse3", kMouse + 2},     {"Mouse4", kMouse + 3},     {"Mouse5", kMouse + 4},
    {"WheelUp", kWheelUp},      {"WheelDown", kWheelDown},
};

// Controller inputs as in the file, in PadInput's order.
const char* const kPadNames[kPadInputCount] = {
    "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS", "Back", "Start", "DpadUp", "DpadDown",
    "DpadLeft", "DpadRight", "Guide", "Misc1", "Paddle1", "Paddle2", "Paddle3", "Paddle4", "Touchpad", "Misc2",
    "Misc3", "Misc4", "Misc5", "Misc6",
};
// [gamepad] entries that are not controls.
const char* const kPadSettings[] = {"lstick", "rstick", "background", "settings_combo", "ignore"};

std::mutex g_mu;  // bindings change on the window thread (PC SETTINGS) while pads are read
std::vector<u32> g_bind[kControlCount];
std::vector<u32> g_menu[kControlCount];  // [menu]: in the game's menus first
std::vector<u32> g_pad[kControlCount];   // [gamepad]: the controller's buttons
// The controller's stick that drives the game's left / right stick: 0 its left, 1 its right, -1 none.
std::atomic<int> g_lstick_from{0}, g_rstick_from{1};
std::atomic<int> g_deadzones[kPadRightY + 1]{};
std::atomic<double> g_sensitivity_x{1.0}, g_sensitivity_y{1.0};
std::atomic<bool> g_invert_x{false}, g_invert_y{false};
std::atomic<MouseMode> g_mouse_mode{MouseMode::Stick};
std::chrono::steady_clock::time_point g_wheel_up_until, g_wheel_down_until;

// Key sequences (sample(), on the thread reading the pad). Times in seconds from the first data the
// game got with the key down. Quick turn: the quick boost pressed with the right stick sideways
// and the left stick at rest (with it pushed the boost goes that way instead), the stick held as
// long as the key (the turn is the boost's ~60 degrees plus the stick's own; run 20261024-174951).
// Two-stage: the quick boost half pressed for kStage, then fully: the boost's second stage (113
// units instead of ~50 alone; a quick turn ~118 degrees instead of ~75) needs the half press
// held between about 0.37 and 0.40 s, as measured at 60 fps (GAME_NOTES "Input mechanics
// measured"); switching at the first data at least kStage in lands on 0.367 s at 30, 60 and 120
// frames per second.
constexpr double kQbPress = 0.1, kStage = 0.36, kStickLead = 0.035, kMinHold = 0.15;
constexpr int kHalfPressure = 180;  // QB held half: below its firing point (208-230), in the charge range (160-208)
struct MacroState {
  bool down = false;  // a bound input is down (as of the last delivered sample)
  double t0 = -1;     // the sequence's start (-1: idle)
};
MacroState g_macro[7];
double now_s() {
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(u8(s.back()))) s.pop_back();
  size_t b = 0;
  while (b < s.size() && std::isspace(u8(s[b]))) ++b;
  return s.substr(b);
}

bool equal_ci(const std::string& a, const char* b) {
  size_t n = std::strlen(b);
  if (a.size() != n) return false;
  for (size_t i = 0; i < n; ++i)
    if (std::tolower(u8(a[i])) != std::tolower(u8(b[i]))) return false;
  return true;
}

// A control's inputs: keys and mouse inputs, or (`pad`) a controller's.
std::vector<u32> parse_list(const std::string& value, const char* section, const char* control, bool pad) {
  std::vector<u32> out;
  std::istringstream items(value);
  for (std::string item; std::getline(items, item, ',');) {
    item = trim(item);
    if (item.empty()) continue;
    u32 code = pad ? pad_code(item) : key_code(item);
    if (!code) LOG_W("input", "settings [%s] %s: unknown input '%s'", section, control, item.c_str());
    else if (!bindable(code)) LOG_W("input", "settings [%s] %s: '%s' is reserved by the window", section, control, item.c_str());
    else if (std::find(out.begin(), out.end(), code) == out.end()) out.push_back(code);
  }
  return out;
}

void parse_section(const acfa::Ini& ini, const char* section, std::vector<u32>* bind) {
  const bool pad = bind == g_pad;
  std::lock_guard lk(g_mu);
  for (size_t c = 0; c < kControlCount; ++c) bind[c].clear();
  for (const auto& [name, value] : ini.entries(section)) {
    size_t c = 0;
    while (c < kControlCount && !equal_ci(name, kControls[c].text.control)) ++c;
    if (c == kControlCount) {
      const bool setting = pad && std::any_of(std::begin(kPadSettings), std::end(kPadSettings), [&](const char* s) { return equal_ci(name, s); });
      if (pad && std::ranges::find(acfa::settings::kDeadzoneKeys, name) != std::end(acfa::settings::kDeadzoneKeys)) continue;
      if (!setting) LOG_W("input", "settings [%s]: unknown pad control '%s'", section, name.c_str());
      continue;
    }
    bind[c] = parse_list(value, section, kControls[c].text.control, pad);
  }
}
void parse_keyboard(const acfa::Ini& ini) {
  parse_section(ini, "keyboard", g_bind);
  parse_section(ini, "menu", g_menu);
}
// [gamepad]: the buttons' controls, the sticks, whether the controllers count in the background.
void parse_gamepad(const acfa::Ini& ini) {
  if (ini.has_section("gamepad")) parse_section(ini, "gamepad", g_pad);
  else reset_defaults(Layer::Pad);
  auto stick = [&](const char* key, int fallback) {
    auto v = ini.get("gamepad", key);
    if (!v) return fallback;
    std::string s = trim(*v);
    if (equal_ci(s, "left")) return 0;
    if (equal_ci(s, "right")) return 1;
    if (equal_ci(s, "none") || s.empty()) return -1;
    LOG_W("input", "settings [gamepad] %s '%s' ignored (use left, right or none)", key, v->c_str());
    return fallback;
  };
  g_lstick_from = stick("lstick", 0);
  g_rstick_from = stick("rstick", 1);
  static_assert(std::size(kPadAxes) == std::size(acfa::settings::kDeadzoneKeys));
  for (size_t i = 0; i < std::size(kPadAxes); ++i) {
    auto key = acfa::settings::kDeadzoneKeys[i];
    auto s = ini.get_or("gamepad", key, "0");
    int percent = 0;
    auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), percent);
    if (error != std::errc{} || end != s.data() + s.size()) {
      LOG_W("input", "settings [gamepad] %s '%s' ignored (use 0 to 50)", key, s.c_str());
      percent = 0;
    }
    set_deadzone(kPadAxes[i], percent);
  }
  cfg().pad_ignore.clear();
  std::istringstream ignored(ini.get_or("gamepad", "ignore", ""));
  for (std::string item; std::getline(ignored, item, ',');) {
    item = trim(item);
    for (char& ch : item) ch = char(std::tolower(u8(ch)));
    if (!item.empty()) cfg().pad_ignore.push_back(item);
  }
  cfg().settings_combo = !equal_ci(trim(ini.get_or("gamepad", "settings_combo", "on")), "off");
  if (auto v = ini.get("gamepad", "background")) {
    std::string s = trim(*v);
    cfg().pad_background = !(equal_ci(s, "false") || s == "0" || equal_ci(s, "off") || equal_ci(s, "no"));
  }
}

}  // namespace

int deadzone(PadInput input) { return g_deadzones[input].load(std::memory_order_relaxed); }

void set_deadzone(PadInput input, int percent) {
  g_deadzones[input].store(std::clamp(percent, 0, 50), std::memory_order_relaxed);
}

int apply_deadzone(int value, int percent, int full) {
  if (!percent || value == -32768) return value;  // the extra negative stick endpoint stays full
  // Keep the edge fractional until the last division. Round both sides symmetrically.
  int beyond = std::abs(value) * 100 - full * percent;
  if (beyond <= 0) return 0;
  int span = 100 - percent;
  int scaled = (beyond + span / 2) / span;
  return value < 0 ? -scaled : scaled;
}

size_t control_count() { return kControlCount; }
const char* control_name(size_t c) { return c < kControlCount ? kControls[c].text.control : ""; }

u32 pad_code(const std::string& n) {
  for (u32 i = 0; i < kPadInputCount; ++i)
    if (equal_ci(n, kPadNames[i])) return kPad + i;
  return 0;
}

u32 key_code(const std::string& n) {
  for (const KeyName& k : kKeys)
    if (equal_ci(n, k.name)) return k.code;
  if (n.size() == 1 && std::isalnum(u8(n[0]))) return u32(std::toupper(u8(n[0])));  // 'A'-'Z', '0'-'9'
  if (n.size() >= 2 && (n[0] == 'F' || n[0] == 'f') && std::isdigit(u8(n[1]))) {
    int f = std::atoi(n.c_str() + 1);
    if (f >= 1 && f <= 24) return u32(VK_F1 + f - 1);
  }
  if (n.size() == 4 && equal_ci(n.substr(0, 3), "Num") && std::isdigit(u8(n[3]))) return u32(VK_NUMPAD0 + (n[3] - '0'));
  return 0;
}

std::string input_name(u32 code) {
  if (code >= kPad) return code - kPad < kPadInputCount ? kPadNames[code - kPad] : "";
  for (const KeyName& k : kKeys)
    if (k.code == code) return k.name;
  if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) return std::string(1, char(code));
  if (code >= VK_F1 && code <= VK_F24) return "F" + std::to_string(code - VK_F1 + 1);
  if (code >= VK_NUMPAD0 && code <= VK_NUMPAD9) return "Num" + std::to_string(code - VK_NUMPAD0);
  return "";
}

bool bindable(u32 code) { return code != VK_F1 && code != VK_F2 && code != VK_F11 && !input_name(code).empty(); }

void load(const acfa::Ini& ini) {
  parse_keyboard(ini);
  parse_gamepad(ini);
  MouseSettings m;
  auto sens = [&](const char* key, double* out) {
    if (auto v = ini.get("mouse", key)) {
      double s = std::atof(v->c_str());
      if (s > 0 && s <= 100) *out = s;
      else LOG_W("input", "settings [mouse] %s '%s' ignored (use a number above 0)", key, v->c_str());
    }
  };
  sens("sensitivity", &m.sensitivity_x);  // the earlier single setting: both axes
  m.sensitivity_y = m.sensitivity_x;
  sens("sensitivity_x", &m.sensitivity_x);
  sens("sensitivity_y", &m.sensitivity_y);
  if (auto v = ini.get("mouse", "invert_x")) m.invert_x = equal_ci(*v, "true") || *v == "1";
  if (auto v = ini.get("mouse", "invert_y")) m.invert_y = equal_ci(*v, "true") || *v == "1";
  if (auto v = ini.get("mouse", "mode")) {
    if (equal_ci(trim(*v), "camera")) m.mode = MouseMode::Camera;
    else if (!equal_ci(trim(*v), "stick")) LOG_W("input", "settings [mouse] mode '%s' ignored (use stick or camera)", v->c_str());
  }
  set_mouse(m);
  size_t bound = 0;
  {
    std::lock_guard lk(g_mu);
    for (const auto& b : g_bind) bound += !b.empty();
  }
  LOG_I("input", "keyboard/mouse: %zu of %zu controls bound; mouse as the %s, sensitivity %.3f x, %.3f y%s%s", bound, kControlCount,
        m.mode == MouseMode::Camera ? "camera" : "right stick", m.sensitivity_x, m.sensitivity_y, m.invert_x ? ", X inverted" : "",
        m.invert_y ? ", Y inverted" : "");
  {
    std::lock_guard lk(g_mu);
    bound = 0;
    for (const auto& b : g_pad) bound += !b.empty();
  }
  auto stick_name = [](int from) { return from == 0 ? "left" : from == 1 ? "right" : "no"; };
  LOG_I("input", "controller: %zu of %zu controls bound; its %s stick moves, its %s stick turns and looks; %s", bound, kControlCount,
        stick_name(g_lstick_from), stick_name(g_rstick_from),
        cfg().pad_background ? "listened to in the background too" : "ignored while another window has the focus");
}

const char* mouse_mode_name(MouseMode m) { return m == MouseMode::Camera ? "camera" : "stick"; }

void store(acfa::Ini& ini) {
  std::lock_guard lk(g_mu);
  for (size_t c = 0; c < kControlCount; ++c) {
    std::string v;
    for (u32 code : g_bind[c]) v += (v.empty() ? "" : ", ") + input_name(code);
    ini.set("keyboard", kControls[c].text.control, v);
    std::string m;
    for (u32 code : g_menu[c]) m += (m.empty() ? "" : ", ") + input_name(code);
    if (!m.empty() || ini.get("menu", kControls[c].text.control)) ini.set("menu", kControls[c].text.control, m);
  }
  ini.remove("mouse", "sensitivity");  // the earlier single setting
  ini.set("mouse", "sensitivity_x", acfa::strprintf("%.2f", g_sensitivity_x.load()));
  ini.set("mouse", "sensitivity_y", acfa::strprintf("%.2f", g_sensitivity_y.load()));
  ini.set("mouse", "invert_x", g_invert_x.load() ? "true" : "false");
  ini.set("mouse", "invert_y", g_invert_y.load() ? "true" : "false");
  ini.set("mouse", "mode", mouse_mode_name(g_mouse_mode.load()));
}

static std::vector<u32>* layer(Layer l) { return l == Layer::Menu ? g_menu : l == Layer::Pad ? g_pad : g_bind; }

std::vector<u32> get(size_t c, Layer l) {
  std::lock_guard lk(g_mu);
  return c < kControlCount ? layer(l)[c] : std::vector<u32>{};
}

void set(size_t c, const std::vector<u32>& codes, Layer l) {
  if (c >= kControlCount) return;
  std::lock_guard lk(g_mu);
  layer(l)[c] = codes;
}

void reset_defaults(Layer l) {
  if (l == Layer::Pad)
    parse_section(acfa::Ini::parse(std::string("[gamepad]\n") + acfa::settings::default_gamepad_text()), "gamepad", g_pad);
  else if (l == Layer::Menu)
    parse_section(acfa::Ini::parse(std::string("[menu]\n") + acfa::settings::default_menu_text()), "menu", g_menu);
  else
    parse_section(acfa::Ini::parse(std::string("[keyboard]\n") + acfa::settings::default_keyboard_text()), "keyboard", g_bind);
}

static bool in_menu_layer(u32 code) {
  for (const auto& m : g_menu)
    if (std::find(m.begin(), m.end(), code) != m.end()) return true;
  return false;
}

MenuLayout menu_layout(bool controller) {
  std::lock_guard lk(g_mu);
  MenuLayout layout;
  for (size_t c = 0; c < kControlCount; ++c) {
    if (kControls[c].kind == Kind::Macro) continue;
    auto& inputs = layout.inputs[control_name(c)];
    inputs = controller ? g_pad[c] : g_menu[c];
    if (!controller)
      for (u32 code : g_bind[c])
        if (!in_menu_layer(code)) inputs.push_back(code);
  }
  layout.sticks[0] = g_lstick_from.load();
  layout.sticks[1] = g_rstick_from.load();
  return layout;
}

PadOut sample(bool deliver, const PadIn* pad, u16* combo) {
  PadOut o;
  if (combo) *combo = 0;
  // The keyboard and mouse count while the window has the focus; whether the controllers do
  // without it is the caller's matter (gamepads.h).
  const bool focus = input_has_focus();
  if (!focus && !pad) return o;
  auto now = std::chrono::steady_clock::now();
  if (s32 w = focus ? input_mouse_wheel_take() : 0) {  // one notch: a press of 0.1 s
    (w > 0 ? g_wheel_up_until : g_wheel_down_until) = now + std::chrono::milliseconds(100);
  }
  // Presses since the game's last data count as down once, however short (a tap between two reads).
  std::array<bool, 256> tap{};
  u32 mouse_tap = 0;
  if (deliver && focus) input_taps_take(&tap, &mouse_tap);
  auto down = [&](u32 code) {
    if (code >= kPad) return pad && ((pad->down >> (code - kPad)) & 1) != 0;
    if (!focus) return false;
    if (code < kMouse) return input_key_down(code) || tap[code];
    if (code < kWheelUp) return input_mouse_button(int(code - kMouse)) || ((mouse_tap >> (code - kMouse)) & 1) != 0;
    return now < (code == kWheelUp ? g_wheel_up_until : g_wheel_down_until);
  };
  bool neg[4] = {}, pos[4] = {};
  std::lock_guard lk(g_mu);
  // Outside gameplay (menus, and the screens without one: title, briefings, movies, the mission
  // report) an input listed in [menu] drives its menu control only; where Start moves on (the title,
  // movies: game::start_screen) the menu's confirm and back keys press Start as well. Until 0.7.3
  // the screens without a menu took the [keyboard] controls (Enter SELECT, Escape START) and the
  // confirm and back keys pressed Start: a briefing (it waits for Cross) could not be skipped with
  // Enter, and a menu taken for such a screen while it opened got Start, which opens the hub's KEY
  // GUIDE (GitHub issue #6; run 20261029-165204). An input keeps the meaning it had when it went
  // down until it is released: Escape closing the pause menu (Circle there) does not become Start
  // once gameplay resumes under the still pressed key.
  const game::InputContext where = game::input_context();
  struct Held {
    u32 code;
    game::InputContext at;  // the context at the press
    bool start;             // pressed where Start moves on
  };
  static std::vector<Held> held;  // inputs down
  auto press_of = [&](u32 code) {
    for (const Held& h : held)
      if (h.code == code) return h;
    held.push_back({code, where, where == game::InputContext::Screen && game::start_screen()});
    if (where == game::InputContext::Menu && code < kMouse) game::note_menu_key();  // keys, not the mouse's buttons
    return held.back();
  };
  auto context_of = [&](u32 code) { return press_of(code).at; };
  held.erase(std::remove_if(held.begin(), held.end(), [&](const Held& h) { return !down(h.code); }), held.end());
  // Whether input `code` (down) drives control c in the context it was pressed in.
  auto drives = [&](u32 code, size_t c) {
    game::InputContext at = context_of(code);
    bool game = std::find(g_bind[c].begin(), g_bind[c].end(), code) != g_bind[c].end();
    if (at == game::InputContext::Gameplay) return game;
    return std::find(g_menu[c].begin(), g_menu[c].end(), code) != g_menu[c].end() || (game && !in_menu_layer(code));
  };
  // In missions a button control stands for its action (Control::slot) and presses the button the
  // game's assignment gives that action (SIMPLE / REGULAR-A / REGULAR-B / a custom KEY ASSIGN);
  // elsewhere the buttons themselves.
  u8 codes[kSlotCount];
  mission_codes(codes);
  auto apply = [&](const PadElem& e) {
    if (!e.valid) return;
    if (e.kind == Kind::D1) o.d1 |= e.bit;
    else if (e.kind == Kind::D2) o.d2 |= e.bit;
    else (e.positive ? pos : neg)[e.axis] = true;
  };
  auto action = [&](u32 slot) { return elem_of_code(codes[slot]); };
  bool r2_full = false, l2_full = false;
  for (size_t c = 0; c < kControlCount; ++c) {
    const Control& k = kControls[c];
    if (k.kind == Kind::Macro) continue;
    bool on = false, mission = false;
    auto check = [&](u32 code) {
      if (!down(code) || !drives(code, c)) return;
      on = true;
      mission = mission || context_of(code) == game::InputContext::Gameplay;
    };
    for (u32 code : g_bind[c]) check(code);
    for (u32 code : g_menu[c]) check(code);
    // The title and movies: the menu's confirm and back keys press Start as well.
    if (k.kind == Kind::D2 && (k.bit == CROSS || k.bit == CIRCLE))
      for (u32 code : g_menu[c])
        if (down(code) && press_of(code).start) o.d1 |= START;
    if (on) {
      PadElem e = mission && k.button_action() ? action(u32(k.slot)) : PadElem{true, k.kind, k.bit, k.axis, k.positive};
      apply(e);
      r2_full = r2_full || (e.valid && e.kind == Kind::D2 && e.bit == R2);
      l2_full = l2_full || (e.valid && e.kind == Kind::D2 && e.bit == L2);
    }
    // The controller's buttons: the control itself, in any context. A trigger on L2 or R2 hands
    // over its travel (the quick boost's half press), which presses the button past its threshold.
    const bool is_l2 = k.kind == Kind::D2 && k.bit == L2, is_r2 = k.kind == Kind::D2 && k.bit == R2;
    for (u32 code : g_pad[c]) {
      const bool trigger = code == kPad + kPadLT || code == kPad + kPadRT;
      if ((is_l2 || is_r2) && trigger) {
        const int travel = code == kPad + kPadLT ? pad ? pad->lt : 0 : pad ? pad->rt : 0;
        if (travel > 0) (is_l2 ? o.l2p : o.r2p) = std::max(is_l2 ? o.l2p : o.r2p, travel);
        continue;
      }
      if (combo && k.kind == Kind::D1 && (k.bit == START || k.bit == SELECT)) {
        if (pad && ((pad->down | pad->suppressed) & (1u << (code - kPad)))) *combo |= k.bit;
        continue;
      }
      if (!down(code)) continue;
      apply({true, k.kind, k.bit, k.axis, k.positive});
      l2_full = l2_full || is_l2;
      r2_full = r2_full || is_r2;
    }
  }
  // Key sequences, in missions only.
  const double t = now_s();
  int boost_pressure = -1;  // the quick boost's pressure a sequence asks for (-1: none)
  bool boost_press = false, lstick_rest = false;
  for (size_t c = 0; c < kControlCount; ++c) {
    const Control& k = kControls[c];
    if (k.kind != Kind::Macro) continue;
    MacroState& m = g_macro[k.slot];
    bool held = false;
    for (const auto* list : {&g_bind[c], &g_pad[c]})
      for (u32 code : *list)
        if (down(code) && context_of(code) == game::InputContext::Gameplay) held = true;
    if (deliver) {
      if (held && !m.down && m.t0 < 0) m.t0 = t;  // a new press starts the sequence
      m.down = held;
    }
    if (m.t0 < 0) continue;
    const double e = t - m.t0;
    const bool turn = k.slot <= kTwoStageTurnRight;
    const bool two = k.slot == kTwoStageTurnLeft || k.slot == kTwoStageTurnRight || k.slot == kTwoStageBoost;
    const bool right = k.slot == kQuickTurnRight || k.slot == kTwoStageTurnRight;
    const double fire = two ? kStage : 0;  // when the quick boost fires
    bool done;
    switch (k.slot) {
      case kHalfBoost:
        if (held) boost_pressure = std::max(boost_pressure, kHalfPressure);
        done = !held;
        break;
      case kAssaultArmor:
        if (held || e < kMinHold) {
          apply(action(kSlotSwitchRight));
          apply(action(kSlotSwitchLeft));
          apply(action(kSlotOveredBoost));
        }
        done = !held && e >= kMinHold;
        break;
      default:
        if (e < fire) boost_pressure = std::max(boost_pressure, kHalfPressure);
        else if (e < fire + kQbPress) boost_press = true;
        if (turn && e >= fire - kStickLead && (held || e < fire + kMinHold)) apply(action(right ? kSlotRotateRight : kSlotRotateLeft));
        if (turn && e >= fire - kStickLead && e < fire + kQbPress) lstick_rest = true;
        done = e >= fire + (turn ? kMinHold : kQbPress) && !held;
        break;
    }
    if (done && deliver) m.t0 = -1;
  }
  // The quick boost's button: its pressure where it has one (L2 / R2), else a press at full.
  const PadElem qb = action(kSlotQuickBoost);
  if (boost_press) apply(qb);
  const bool qb_r2 = qb.valid && qb.kind == Kind::D2 && qb.bit == R2, qb_l2 = qb.valid && qb.kind == Kind::D2 && qb.bit == L2;
  if (boost_press || boost_pressure >= 0) {
    const int p = boost_press ? 255 : boost_pressure;
    if (qb_r2) o.r2p = r2_full ? 255 : std::max(o.r2p, p);
    else if (qb_l2) o.l2p = l2_full ? 255 : std::max(o.l2p, p);
  }
  if (l2_full) o.l2p = 255;  // a button on L2 / R2 presses it fully, whatever a trigger's travel says
  if (r2_full) o.r2p = 255;
  o.lstick_rest = lstick_rest;
  // The controller's sticks; a key or button on an axis overrides them there.
  if (pad) {
    const int from[2] = {g_lstick_from.load(std::memory_order_relaxed), g_rstick_from.load(std::memory_order_relaxed)};
    const u8 sticks[2][2] = {{pad->lx, pad->ly}, {pad->rx, pad->ry}};
    if (from[0] >= 0) o.lx = sticks[from[0]][0], o.ly = sticks[from[0]][1];
    if (from[1] >= 0) o.rx = sticks[from[1]][0], o.ry = sticks[from[1]][1];
  }
  int* axes[4] = {&o.lx, &o.ly, &o.rx, &o.ry};
  for (int a = 0; a < 4; ++a)
    if (neg[a] || pos[a]) *axes[a] = neg[a] && pos[a] ? 128 : neg[a] ? 0 : 255;
  return o;
}

static bool matches(const Control& k, PadElem e) {
  return e.valid && k.kind == e.kind && k.bit == e.bit && k.axis == e.axis && k.positive == e.positive;
}

std::string mission_button(size_t c) {
  if (c >= kControlCount || !kControls[c].button_action()) return "";
  u8 codes[kSlotCount];
  if (!game::key_assignment(codes)) return "";
  PadElem e = elem_of_code(codes[kControls[c].slot]);
  for (const auto& k : kControls)
    if (matches(k, e)) return k.text.pad;
  return "NONE";
}

std::span<const ControlText> menu_controls() { return kMenuText; }

const ControlText* text_for(size_t c, bool menu) {
  if (c >= kControlCount) return nullptr;
  if (!menu) return &kControls[c].text;
  for (const auto& t : kMenuText)
    if (!std::strcmp(t.control, control_name(c))) return &t;
  return nullptr;
}

PadDescription describe_pad(PadInput input, bool positive) {
  u8 codes[kSlotCount];
  bool fallback = !mission_codes(codes);
  struct List {
    std::string words;
    int count = 0;
    void add(const char* name) {
      if (++count > 3) {
        if (count == 4) words += " and more";
        return;
      }
      if (count > 1) words += ", ";
      words += name;
    }
    std::string actions() {
      for (size_t i = 0; i < words.size(); ++i)
        if (!std::isdigit(u8(words[i + 1]))) words[i] = char(std::tolower(u8(words[i])));
      return words.empty() ? "nothing" : words;
    }
  } pad, mission, menu;

  std::lock_guard lk(g_mu);
  const int from[] = {g_lstick_from.load(), g_rstick_from.load()};
  auto drives = [&](size_t c) {
    const auto& k = kControls[c];
    if (input < kPadInputCount) return std::find(g_pad[c].begin(), g_pad[c].end(), kPad + input) != g_pad[c].end();
    if (input < kPadLeftX || input > kPadRightY || k.kind != Kind::Axis) return false;
    int axis = int(input - kPadLeftX);
    return from[k.axis / 2] == axis / 2 && k.axis % 2 == axis % 2 && k.positive == positive;
  };
  for (size_t c = 0; c < kControlCount; ++c) {
    if (!drives(c)) continue;
    const auto& k = kControls[c];
    if (k.kind == Kind::Macro) {
      mission.add(k.text.action);
      continue;
    }
    pad.add(k.text.pad);
    if (const auto* t = text_for(c, true)) menu.add(t->action);
    // KEY ASSIGN maps actions to pad elements. Several actions can share one element.
    for (const auto& action : kControls)
      if (action.kind != Kind::Macro && action.slot >= 0 && matches(k, elem_of_code(codes[action.slot])))
        mission.add(action.text.action);
  }
  return {pad.words, mission.actions(), menu.actions(), fallback};
}

MouseSettings mouse() {
  return {g_sensitivity_x.load(std::memory_order_relaxed), g_sensitivity_y.load(std::memory_order_relaxed),
          g_invert_x.load(std::memory_order_relaxed), g_invert_y.load(std::memory_order_relaxed),
          g_mouse_mode.load(std::memory_order_relaxed)};
}

void set_mouse(const MouseSettings& m) {
  g_sensitivity_x = m.sensitivity_x;
  g_sensitivity_y = m.sensitivity_y;
  g_invert_x = m.invert_x;
  g_invert_y = m.invert_y;
  g_mouse_mode = m.mode;
}

}  // namespace rt::bindings
