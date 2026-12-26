// Game controllers on SDL3 (Linux): every controller SDL knows, in XInput's layout (gamepads.h).
// The slots follow the order the controllers were connected in. While another window has the
// focus the controllers read as at rest, unless [gamepad] background is on (the default): SDL
// itself reports them either way (window_sdl.cpp sets the hint).
#include "runtime/gamepads.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "runtime/config.h"
#include "runtime/game/menu_mouse.h"
#include "runtime/input.h"
#include "runtime/key_guide.h"
#include "runtime/log.h"
#include "runtime/settings.h"

namespace rt::pads {
namespace {

using Clock = std::chrono::steady_clock;

struct MenuChange {
  int step;
  Setup::Input input;  // unassigned clears a displaced mission control
  WORD button;
};

struct Pad {
  SDL_Gamepad* gamepad = nullptr;
  std::vector<MenuChange> menu;
  ContextGuard guard;
  keyguide::Activity activity;
  RawState signals;
  std::vector<int> button_axes;
  std::optional<keyguide::SetupLayouts> guide;
  keyguide::PadLabels labels;
  bool guide_known = true;
  u32 extras = 0;  // available buttons in PadInput bits
  u64 missing = 0;  // PadInput bits SDL's layout for this pad has nothing for
  std::string name, guid;
  XINPUT_GAMEPAD first{};  // the state when it was found
  XINPUT_GAMEPAD last{};
  u32 extra_first = 0, extra_last = 0;  // the buttons beyond XInput's (gamepads.h Extra)
  DWORD packet = 0;        // state changes, as XInput's packet number
  bool active = false;     // changed since it was found
};

std::mutex g_mu;
std::map<SDL_JoystickID, Pad> g_pads;  // ordered by instance id: the connection order
std::set<SDL_JoystickID> g_ignored;     // connected, named in [gamepad] ignore
std::vector<XINPUT_STATE> g_snap;
std::vector<u32> g_snap_extra;
std::vector<const Pad*> g_snap_pads;
Clock::time_point g_snap_at;
std::string g_in_use;  // the controllers in use, as last logged
SDL_Joystick* g_raw = nullptr;
std::map<std::string, std::string> g_mappings, g_menus;
std::map<std::string, keyguide::PadStyle> g_original;
bool g_snap_menus = false;

std::string guid_for(SDL_JoystickID id) {
  char guid[33];
  SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), guid, sizeof guid);
  return guid;
}

bool add_mapping(const std::string& guid, const std::string& mapping) {
  // SDL accepts even an empty binding list. Check the envelope and leave the bindings to SDL.
  size_t name_end = mapping.find(',', 33);
  if (guid.size() != 32 || guid.find_first_not_of("0123456789abcdef") != std::string::npos ||
      guid.find_first_not_of('0') == std::string::npos || name_end == std::string::npos || name_end == 33 ||
      mapping[32] != ',' || SDL_strncasecmp(mapping.c_str(), guid.c_str(), 32) ||
      mapping.find(':', name_end + 1) == std::string::npos || mapping.find('\0') != std::string::npos) {
    LOG_W("pad", "ignoring invalid [gamepad] mapping.%s", guid.c_str());
    return false;
  }
  if (SDL_AddGamepadMapping(mapping.c_str()) < 0) {
    LOG_W("pad", "ignoring [gamepad] mapping.%s: %s", guid.c_str(), SDL_GetError());
    return false;
  }
  return true;
}

bool ignored(const char* device) {
  const auto& parts = cfg().pad_ignore;
  if (!device || parts.empty()) return false;
  std::string name = device;
  for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
  return std::any_of(parts.begin(), parts.end(), [&](const auto& p) { return name.find(p) != std::string::npos; });
}

// SDL's axes as XInput's: X right, Y up, -32768 to 32767; triggers 0 to 255.
SHORT axis_x(Sint16 v) { return SHORT(v); }
SHORT axis_y(Sint16 v) { return SHORT(std::min(32767, -int(v))); }
BYTE trigger(Sint16 v) { return BYTE(std::max(0, int(v)) >> 7); }

constexpr struct {
  SDL_GamepadButton button;
  WORD xinput;
} kButtons[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, XINPUT_GAMEPAD_A},
    {SDL_GAMEPAD_BUTTON_EAST, XINPUT_GAMEPAD_B},
    {SDL_GAMEPAD_BUTTON_WEST, XINPUT_GAMEPAD_X},
    {SDL_GAMEPAD_BUTTON_NORTH, XINPUT_GAMEPAD_Y},
    {SDL_GAMEPAD_BUTTON_BACK, XINPUT_GAMEPAD_BACK},
    {SDL_GAMEPAD_BUTTON_START, XINPUT_GAMEPAD_START},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, XINPUT_GAMEPAD_LEFT_THUMB},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, XINPUT_GAMEPAD_RIGHT_THUMB},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XINPUT_GAMEPAD_LEFT_SHOULDER},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, XINPUT_GAMEPAD_DPAD_UP},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_DOWN},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_LEFT},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_RIGHT},
};

XINPUT_GAMEPAD read(SDL_Gamepad* g) {
  XINPUT_GAMEPAD p{};
  for (const auto& b : kButtons)
    if (SDL_GetGamepadButton(g, b.button)) p.wButtons |= b.xinput;
  p.bLeftTrigger = trigger(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
  p.bRightTrigger = trigger(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
  p.sThumbLX = axis_x(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX));
  p.sThumbLY = axis_y(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));
  p.sThumbRX = axis_x(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX));
  p.sThumbRY = axis_y(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY));
  return p;
}

std::string mapping_for(u32 id, const std::string& guid) {
  auto saved = g_mappings.find(guid);
  if (saved != g_mappings.end()) return saved->second;
  char* mapping = SDL_GetGamepadMappingForID(id);
  if (!mapping) return {};
  std::string result(mapping);
  SDL_free(mapping);
  return result;
}

keyguide::PadStyle pad_style(u32 id, const std::string& guid) {
  using enum keyguide::PadStyle;
  if (auto it = g_original.find(guid); it != g_original.end()) return it->second;
  if (!SDL_IsGamepad(id)) return Joystick;
  switch (SDL_GetGamepadTypeForID(id)) {
    case SDL_GAMEPAD_TYPE_STANDARD: {
      const char* name = SDL_GetGamepadNameForID(id);
      return name && keyguide::snes_named(name) ? Snes : Standard;
    }
    case SDL_GAMEPAD_TYPE_XBOXONE: return Xbox;
    case SDL_GAMEPAD_TYPE_XBOX360: return Xbox360;
    case SDL_GAMEPAD_TYPE_PS3: return PS3;
    case SDL_GAMEPAD_TYPE_PS4: return PS4;
    case SDL_GAMEPAD_TYPE_PS5: return PS5;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return Switch;
    default: return Unknown;
  }
}

// What the pad's layout cannot produce (a SNES pad: triggers, sticks, stick clicks).
u64 missing_inputs(SDL_Gamepad* pad) {
  using namespace bindings;
  constexpr struct { SDL_GamepadButton button; PadInput input; } buttons[] = {
      {SDL_GAMEPAD_BUTTON_SOUTH, kPadA}, {SDL_GAMEPAD_BUTTON_EAST, kPadB}, {SDL_GAMEPAD_BUTTON_WEST, kPadX},
      {SDL_GAMEPAD_BUTTON_NORTH, kPadY}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, kPadLB},
      {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, kPadRB}, {SDL_GAMEPAD_BUTTON_LEFT_STICK, kPadLS},
      {SDL_GAMEPAD_BUTTON_RIGHT_STICK, kPadRS}, {SDL_GAMEPAD_BUTTON_BACK, kPadBack},
      {SDL_GAMEPAD_BUTTON_START, kPadStart}, {SDL_GAMEPAD_BUTTON_DPAD_UP, kPadDpadUp},
      {SDL_GAMEPAD_BUTTON_DPAD_DOWN, kPadDpadDown}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, kPadDpadLeft},
      {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, kPadDpadRight},
  };
  constexpr struct { SDL_GamepadAxis axis; PadInput input; } axes[] = {
      {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, kPadLT}, {SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, kPadRT},
      {SDL_GAMEPAD_AXIS_LEFTX, kPadLeftX}, {SDL_GAMEPAD_AXIS_LEFTY, kPadLeftY},
      {SDL_GAMEPAD_AXIS_RIGHTX, kPadRightX}, {SDL_GAMEPAD_AXIS_RIGHTY, kPadRightY},
  };
  u64 missing = 0;
  for (auto b : buttons)
    if (!SDL_GamepadHasButton(pad, b.button)) missing |= u64(1) << b.input;
  for (auto a : axes)
    if (!SDL_GamepadHasAxis(pad, a.axis)) missing |= u64(1) << a.input;
  return missing;
}

keyguide::PadLabels button_labels(SDL_Gamepad* pad, keyguide::PadStyle style) {
  keyguide::PadLabels labels{style};
  for (size_t i = 0; i < labels.face.size(); ++i) {
    switch (SDL_GetGamepadButtonLabel(pad, kButtons[i].button)) {
      case SDL_GAMEPAD_BUTTON_LABEL_A: labels.face[i] = "A"; break;
      case SDL_GAMEPAD_BUTTON_LABEL_B: labels.face[i] = "B"; break;
      case SDL_GAMEPAD_BUTTON_LABEL_X: labels.face[i] = "X"; break;
      case SDL_GAMEPAD_BUTTON_LABEL_Y: labels.face[i] = "Y"; break;
      case SDL_GAMEPAD_BUTTON_LABEL_CROSS: labels.face[i] = "CROSS"; break;
      case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: labels.face[i] = "CIRCLE"; break;
      case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: labels.face[i] = "SQUARE"; break;
      case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: labels.face[i] = "TRIANGLE"; break;
      default: break;
    }
  }
  return labels;
}

// Resolve conflicts once per device. Inherited controls keep SDL's own values.
void configure_menu(Pad& pad, u32 id, const std::string& guid) {
  pad.menu.clear();
  pad.guard = {};
  pad.activity = {};
  pad.labels = button_labels(pad.gamepad, pad_style(id, guid));
  pad.button_axes.clear();
  auto* joystick = SDL_GetGamepadJoystick(pad.gamepad);
  int buttons = SDL_GetNumJoystickButtons(joystick), hats = SDL_GetNumJoystickHats(joystick), axes = SDL_GetNumJoystickAxes(joystick);
  pad.signals.buttons.resize(std::max(0, buttons));
  pad.signals.hats.resize(std::max(0, hats));
  // Axes bound to buttons don't appear in the filtered stick/trigger sample.
  auto watch_axis = [&](int axis) {
    if (axis >= 0 && axis < axes && std::ranges::find(pad.button_axes, axis) == pad.button_axes.end())
      pad.button_axes.push_back(axis);
  };
  int count = 0;
  auto** list = SDL_GetGamepadBindings(pad.gamepad, &count);
  for (int i = 0; i < count; ++i)
    if (list[i]->input_type == SDL_GAMEPAD_BINDTYPE_AXIS && list[i]->output_type == SDL_GAMEPAD_BINDTYPE_BUTTON)
      watch_axis(list[i]->input.axis.axis);
  SDL_free(list);
  pad.guide.reset();
  pad.guide_known = buttons >= 0 && hats >= 0 && axes >= 0;
  auto it = g_menus.find(guid);
  if (it == g_menus.end() && !g_mappings.contains(guid)) return;
  Setup setup({}, guid, mapping_for(id, guid), it == g_menus.end() ? "" : it->second);
  pad.guide_known = pad.guide_known && setup.done();
  auto menu = setup.menu_layout();
  for (int i = 0; i < Setup::count; ++i) {
    auto& a = menu[i];
    bool displaced = setup.mission()[i].assigned() && !a.assigned();
    // A missing axis reports zero, which can mean half travel or a pressed button.
    bool axis = a.kind == Setup::Kind::Full || a.kind == Setup::Kind::Half;
    if ((a.kind == Setup::Kind::Button && a.index >= buttons) || (a.kind == Setup::Kind::Hat && a.index >= hats) ||
        (axis && a.index >= axes))
      a = {};
    if (!setup.has_choice(i) && !displaced) continue;
    WORD button = 0;
    for (const auto& b : kButtons) {
      if (Setup::input_for_field(SDL_GetGamepadStringForButton(b.button)) != Setup::input(i)) continue;
      button = b.xinput;
      break;
    }
    if (button && axis && a.assigned()) watch_axis(a.index);
    pad.menu.push_back({i, a, button});
  }
  pad.guide = {menu, setup.mission()};
}

void note_activity(Pad& pad, u32 id, const XINPUT_GAMEPAD& state) {
  auto* joystick = SDL_GetGamepadJoystick(pad.gamepad);
  auto& s = pad.signals;
  for (size_t i = 0; i < s.buttons.size(); ++i) s.buttons[i] = SDL_GetJoystickButton(joystick, int(i));
  for (size_t i = 0; i < s.hats.size(); ++i) s.hats[i] = SDL_GetJoystickHat(joystick, int(i));
  s.axes = {state.sThumbLX, state.sThumbLY, state.sThumbRX, state.sThumbRY,
            s16(state.bLeftTrigger * 128), s16(state.bRightTrigger * 128)};
  for (int i : pad.button_axes) s.axes.push_back(SDL_GetJoystickAxis(joystick, i));
  pad.activity.sample(id, s);
}

Sint16 read_choice(SDL_Joystick* joystick, const MenuChange& change) {
  auto& a = change.input;
  switch (a.kind) {
    case Setup::Kind::Button: return a.value(change.step, SDL_GetJoystickButton(joystick, a.index));
    case Setup::Kind::Hat: return a.value(change.step, SDL_GetJoystickHat(joystick, a.index));
    case Setup::Kind::Full:
    case Setup::Kind::Half: return a.value(change.step, SDL_GetJoystickAxis(joystick, a.index));
    default: return 0;
  }
}

void apply_menu(Pad& pad, XINPUT_GAMEPAD& state, bool menus) {
  using namespace bindings;
  XINPUT_GAMEPAD menu = state;
  if (pad.guard.needs_menu(menus)) {
    auto* joystick = SDL_GetGamepadJoystick(pad.gamepad);
    for (const auto& change : pad.menu) {
      Sint16 value = read_choice(joystick, change);
      switch (Setup::input(change.step)) {
        case kPadLT: menu.bLeftTrigger = trigger(value); break;
        case kPadRT: menu.bRightTrigger = trigger(value); break;
        case kPadLeftX: menu.sThumbLX = axis_x(value); break;
        case kPadLeftY: menu.sThumbLY = axis_y(value); break;
        case kPadRightX: menu.sThumbRX = axis_x(value); break;
        case kPadRightY: menu.sThumbRY = axis_y(value); break;
        default:
          if (value) menu.wButtons |= change.button;
          else menu.wButtons &= ~change.button;
      }
    }
  }
  // Match the trigger press threshold in sys_io. Suppress the pressure as well as the press.
  constexpr u32 left = 1 << 16, right = 1 << 17;
  auto down = [](const XINPUT_GAMEPAD& s) {
    return s.wButtons | (s.bLeftTrigger > 30 ? left : 0) | (s.bRightTrigger > 30 ? right : 0);
  };
  u32 blocked = pad.guard.blocked(menus, down(state), down(menu));
  if (menus) state = menu;
  state.wButtons &= ~blocked;
  if (blocked & left) state.bLeftTrigger = 0;
  if (blocked & right) state.bRightTrigger = 0;
}

constexpr struct {
  SDL_GamepadButton button;
  u32 extra;
} kExtraButtons[] = {
    {SDL_GAMEPAD_BUTTON_GUIDE, kExtraGuide},
    {SDL_GAMEPAD_BUTTON_MISC1, kExtraMisc1},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, kExtraPaddle1},  // numbered as the Xbox Elite's P1-P4
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, kExtraPaddle2},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, kExtraPaddle3},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, kExtraPaddle4},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, kExtraTouchpad},
    {SDL_GAMEPAD_BUTTON_MISC2, kExtraMisc2},
    {SDL_GAMEPAD_BUTTON_MISC3, kExtraMisc3},
    {SDL_GAMEPAD_BUTTON_MISC4, kExtraMisc4},
    {SDL_GAMEPAD_BUTTON_MISC5, kExtraMisc5},
    {SDL_GAMEPAD_BUTTON_MISC6, kExtraMisc6},
};

u32 read_extra(SDL_Gamepad* g) {
  u32 x = 0;
  for (const auto& b : kExtraButtons)
    if (SDL_GetGamepadButton(g, b.button)) x |= b.extra;
  return x;
}

// The raw reader belongs to the selected device. Keep recency per hat direction so releasing
// one side of a diagonal reveals the other, just like releasing one of two held buttons.
struct Target {
  bindings::PadInput input = bindings::kPadInputCount;
  SDL_GamepadAxis axis = SDL_GAMEPAD_AXIS_INVALID;
};
struct Signal {
  std::string name;
  int rest = 0, last = 0;
  u64 changed = 0;
  Target target[2] = {};  // negative and positive halves
};
std::vector<Signal> g_signals;

Target target_of(const SDL_GamepadBinding& b) {
  if (b.output_type == SDL_GAMEPAD_BINDTYPE_AXIS) {
    auto axis = b.output.axis.axis;
    if (auto* field = SDL_GetGamepadStringForAxis(axis)) return {Setup::input_for_field(field), axis};
  } else if (b.output_type == SDL_GAMEPAD_BINDTYPE_BUTTON) {
    auto button = b.output.button;
    for (auto extra : kExtraButtons)
      if (extra.button == button) return {bindings::PadInput(bindings::kPadGuide + std::countr_zero(extra.extra))};
    if (auto* field = SDL_GetGamepadStringForButton(button)) return {Setup::input_for_field(field)};
  }
  return {};
}

void watch_inputs(const RawState& raw, SDL_Gamepad* pad) {
  g_signals.clear();
  for (size_t i = 0; i < raw.axes.size(); ++i) g_signals.push_back({"Axis " + std::to_string(i), raw.axes[i], raw.axes[i]});
  for (size_t i = 0; i < raw.buttons.size(); ++i) g_signals.push_back({"Button " + std::to_string(i)});
  for (size_t i = 0; i < raw.hats.size(); ++i)
    for (auto dir : {" up", " right", " down", " left"}) g_signals.push_back({"Hat " + std::to_string(i) + dir});
  if (!pad) return;
  int count = 0;
  auto** list = SDL_GetGamepadBindings(pad, &count);
  for (int i = 0; i < count; ++i) {
    const auto& b = *list[i];
    Target target = target_of(b);
    if (b.input_type == SDL_GAMEPAD_BINDTYPE_AXIS && size_t(b.input.axis.axis) < raw.axes.size()) {
      auto a = b.input.axis;
      auto& s = g_signals[a.axis];
      if (std::min(a.axis_min, a.axis_max) < 0) s.target[0] = target;
      if (std::max(a.axis_min, a.axis_max) > 0) s.target[1] = target;
      // A full trigger rests at its first endpoint, even on a reversed throttle.
      bool trigger = target.input == bindings::kPadLT || target.input == bindings::kPadRT;
      s.last = s.rest = trigger ? a.axis_min : 0;
    } else if (b.input_type == SDL_GAMEPAD_BINDTYPE_BUTTON && size_t(b.input.button) < raw.buttons.size()) {
      g_signals[raw.button(b.input.button)].target[1] = target;
    } else if (b.input_type == SDL_GAMEPAD_BINDTYPE_HAT && size_t(b.input.hat.hat) < raw.hats.size()) {
      for (int d = 0; d < 4; ++d)
        if (b.input.hat.hat_mask & (1 << d)) g_signals[raw.hat(b.input.hat.hat, d)].target[1] = target;
    }
  }
  SDL_free(list);
}

// Restore the built-ins and replay the setups we want to keep. SDL's database is global.
bool reload() {
  if (!SDL_ReloadGamepadMappings()) return false;
  bool ok = true;
  for (const auto& [guid, mapping] : g_mappings)
    if (!add_mapping(guid, mapping)) ok = false;
  return ok;
}

// Opens new controllers and closes gone ones.
void update_list() {
  static bool loaded = false;  // protected by g_mu, after SDL initialization
  static std::map<std::string, std::string> pending;
  if (!loaded) {
    for (const auto& [guid, pad] : settings::take_pad_mappings()) {
      if (!pad.mapping.empty()) pending[guid] = pad.mapping;
      if (!pad.menu.empty()) {
        auto menu = Setup({}, guid, {}, pad.menu).menu_fields();
        if (!menu.empty()) g_menus[guid] = menu;
        else LOG_W("pad", "ignoring invalid [gamepad] menu.%s", guid.c_str());
      }
    }
    loaded = true;
  }
  int n = 0;
  // SDL can build a layout when a device connects. Check before installing the
  // saved mapping, which makes even a bare joystick look like a standard gamepad.
  SDL_JoystickID* ids = pending.empty() ? SDL_GetGamepads(&n) : SDL_GetJoysticks(&n);
  if (!ids) return;
  std::vector<SDL_JoystickID> now(ids, ids + n);
  SDL_free(ids);
  std::erase_if(g_ignored, [&](SDL_JoystickID id) { return std::find(now.begin(), now.end(), id) == now.end(); });
  for (auto it = g_pads.begin(); it != g_pads.end();) {
    if (std::find(now.begin(), now.end(), it->first) != now.end()) {
      ++it;
      continue;
    }
    LOG_I("pad", "%s disconnected", it->second.name.c_str());
    SDL_CloseGamepad(it->second.gamepad);
    it = g_pads.erase(it);
  }
  for (SDL_JoystickID id : now) {
    if (g_pads.count(id) || g_ignored.count(id)) continue;
    if (!pending.empty()) {
      auto guid = guid_for(id);
      if (auto item = pending.extract(guid)) {
        g_original[guid] = pad_style(id, guid);
        if (add_mapping(guid, item.mapped())) g_mappings.insert(std::move(item));
      }
    }
    if (!SDL_IsGamepad(id)) continue;
    const char* name = SDL_GetGamepadNameForID(id);
    if (ignored(name) || ignored(SDL_GetJoystickNameForID(id))) {
      g_ignored.insert(id);
      LOG_I("pad", "%s left alone ([gamepad] ignore)", name ? name : "controller");
      continue;
    }
    SDL_Gamepad* g = SDL_OpenGamepad(id);
    if (!g) {
      LOG_W("pad", "controller %u could not be opened: %s", unsigned(id), SDL_GetError());
      continue;
    }
    // SDL can accept a line but recognize no bindings when it opens the device.
    auto guid = guid_for(id);
    if (g_mappings.contains(guid)) {
      int count = 0;
      SDL_free(SDL_GetGamepadBindings(g, &count));
      if (!count) {
        LOG_W("pad", "ignoring [gamepad] mapping.%s: no usable controls", guid.c_str());
        SDL_CloseGamepad(g);
        g_mappings.erase(guid);
        reload();
        continue;  // the next refresh sees the default, if any
      }
    }
    Pad& p = g_pads[id];
    if (g_raw && SDL_GetJoystickID(g_raw) == id) g_signals.clear();
    p.gamepad = g;
    p.guid = guid;
    for (auto b : kExtraButtons)
      if (SDL_GamepadHasButton(g, b.button)) p.extras |= b.extra << bindings::kPadGuide;
    p.missing = missing_inputs(g);
    configure_menu(p, id, guid);
    name = SDL_GetGamepadName(g);
    p.name = name ? name : "controller";
    p.first = p.last = read(g);
    p.extra_first = p.extra_last = read_extra(g);
    LOG_I("pad", "%s connected", p.name.c_str());
  }
}

// The controllers now: one snapshot serves every reader within 2 ms. SDL reads the devices while
// the window thread pumps its events.
void refresh() {
  auto now = Clock::now();
  if (g_snap_at != Clock::time_point{} && now - g_snap_at < std::chrono::milliseconds(2) &&
      (g_menus.empty() || g_snap_menus == (game::input_context() != game::InputContext::Gameplay))) return;
  g_snap_at = now;
  g_snap.clear();
  g_snap_extra.clear();
  g_snap_pads.clear();
  if (!SDL_WasInit(SDL_INIT_GAMEPAD)) return;
  update_list();
  bool was_menus = g_snap_menus;
  g_snap_menus = !g_menus.empty() && game::input_context() != game::InputContext::Gameplay;
  const bool live = input_has_focus() || cfg().pad_background.load(std::memory_order_relaxed);
  for (auto& [id, p] : g_pads) {
    XINPUT_GAMEPAD s{};  // not listening: at rest, so nothing stays held
    u32 x = 0;
    if (live) {
      s = read(p.gamepad);
      if (!p.menu.empty()) apply_menu(p, s, g_snap_menus);
      x = read_extra(p.gamepad);
      if (!p.active && (std::memcmp(&s, &p.first, sizeof s) != 0 || x != p.extra_first)) p.active = true;
    }
    if (std::memcmp(&s, &p.last, sizeof s) != 0 || x != p.extra_last) ++p.packet;
    p.last = s;
    p.extra_last = x;
    XINPUT_STATE st{};
    st.dwPacketNumber = p.packet;
    st.Gamepad = s;
    apply_deadzones(st.Gamepad);
    // Reinterpreting a held input on a context switch isn't a new press.
    if (!p.menu.empty() && was_menus != g_snap_menus) p.activity = {};
    if (live && !input_isolated()) note_activity(p, id, st.Gamepad);
    else p.activity = {};
    g_snap.push_back(st);
    g_snap_extra.push_back(x);
    g_snap_pads.push_back(&p);
  }
}

bool change_mapping(u32 id, const Setup* setup, const std::string& name) {
  std::lock_guard lk(g_mu);
  std::string guid = guid_for(id);
  if (guid.find_first_not_of('0') == std::string::npos) return false;
  settings::PadMapping old, next;
  if (g_mappings.contains(guid)) old.mapping = g_mappings.at(guid);
  if (g_menus.contains(guid)) old.menu = g_menus.at(guid);
  if (setup) {
    if (!setup->done() || !setup->has_answers()) return false;
    next.mapping = setup->mission_changed() ? setup->mapping(guid, name) : old.mapping;
    next.menu = setup->menu_fields();
  } else if (old.mapping.empty() && old.menu.empty()) return false;
  auto remember = [&](const settings::PadMapping& pad) {
    if (pad.mapping.empty()) g_mappings.erase(guid);
    else g_mappings[guid] = pad.mapping;
    if (pad.menu.empty()) g_menus.erase(guid);
    else g_menus[guid] = pad.menu;
  };
  if (old.mapping == next.mapping) {
    if (!settings::save_pad_mapping(guid, next)) return false;
    remember(next);
    for (auto& [other, pad] : g_pads)
      if (guid_for(other) == guid) configure_menu(pad, other, guid);
    g_snap_at = {};
    return true;
  }
  // Snapshots point into g_pads. Rebuild them under the same lock before any reader runs.
  auto reopen = [&] {
    g_signals.clear();
    std::erase_if(g_pads, [&](const auto& item) {
      if (guid_for(item.first) != guid) return false;
      SDL_CloseGamepad(item.second.gamepad);
      return true;
    });
    std::erase_if(g_ignored, [&](auto other) { return guid_for(other) == guid; });
    g_snap_at = {};
    refresh();
  };
  if (!next.mapping.empty()) g_original[guid] = pad_style(id, guid);
  remember(next);
  if (next.mapping.empty() ? reload() : add_mapping(guid, next.mapping)) {
    reopen();
    if ((!setup || g_pads.contains(id)) && settings::save_pad_mapping(guid, next)) return true;
  }
  remember(old);
  if (!reload()) LOG_W("pad", "could not restore mappings: %s", SDL_GetError());
  reopen();
  return false;
}

}  // namespace

std::vector<Controller> controllers() {
  std::lock_guard lk(g_mu);
  std::vector<Controller> result;
  refresh();
  int count = 0;
  auto* ids = SDL_GetJoysticks(&count);
  for (int i = 0; i < count; ++i) {
    auto id = ids[i];
    auto guid = guid_for(id);
    const char* name = SDL_GetJoystickNameForID(id);
    result.push_back({id, name ? name : "Controller", guid, g_pads.contains(id),
                      g_ignored.contains(id) || ignored(name), g_mappings.contains(guid) || g_menus.contains(guid),
                      pad_style(id, guid)});
  }
  SDL_free(ids);
  return result;
}

bool guide_layout(keyguide::Source& source) {
  std::lock_guard lk(g_mu);
  auto it = g_pads.find(source.device);
  if (it == g_pads.end() || !it->second.guide_known) return false;
  source.setup = it->second.guide;
  source.labels = it->second.labels;
  source.choice = settings::pad_glyphs(it->second.guid);
  source.extras = it->second.extras;
  source.missing = it->second.missing;
  return true;
}

std::string current_mapping(u32 id) {
  std::lock_guard lk(g_mu);
  return mapping_for(id, guid_for(id));
}

std::string current_menu(u32 id) {
  std::lock_guard lk(g_mu);
  auto it = g_menus.find(guid_for(id));
  return it == g_menus.end() ? std::string{} : it->second;
}

bool begin_setup(u32 id) {
  std::lock_guard lk(g_mu);
  g_signals.clear();
  if (g_raw) SDL_CloseJoystick(g_raw);
  g_raw = SDL_OpenJoystick(id);
  return g_raw != nullptr;
}

void end_setup() {
  std::lock_guard lk(g_mu);
  g_signals.clear();
  if (g_raw) SDL_CloseJoystick(g_raw);
  g_raw = nullptr;
}

LiveInput live_input(const RawState& raw, const Setup* setup, std::vector<RawUse>& uses) {
  std::lock_guard lk(g_mu);
  if (!g_raw) return {};
  auto it = g_pads.find(SDL_GetJoystickID(g_raw));
  auto* pad = it == g_pads.end() ? nullptr : it->second.gamepad;
  if (g_signals.size() != raw.signals()) watch_inputs(raw, pad);
  if (setup) setup->uses(raw, uses);
  else uses.resize(raw.signals());
  static u64 serial = 0;
  size_t index = 0;
  const Signal* latest = nullptr;
  auto track = [&](int value, bool axis) {
    auto& s = g_signals[index];
    auto& use = uses[index++];
    if (!setup) use = {{s.target[0].input, s.target[1].input}, s.rest};
    // Ignore small fluctuations on a held stick when deciding which input changed last.
    if (axis && std::abs(value - use.rest) <= kRelease) value = use.rest;
    if (value != s.last && (!axis || value == use.rest || std::abs(value - s.last) >= 1024)) {
      s.changed = ++serial;
      s.last = value;
    }
    if (value != use.rest && (!latest || s.changed > latest->changed)) latest = &s;
  };
  for (int v : raw.axes) track(v, true);
  for (int v : raw.buttons) track(v, false);
  for (int v : raw.hats)
    for (int mask : {1, 2, 4, 8}) track(v & mask, false);
  if (!latest) return {};
  if (setup) {
    const auto& use = uses[latest - g_signals.data()];
    bool positive = latest->last > use.rest;
    return {latest->name, use.target[positive], positive != use.reversed};
  }
  if (!pad) return {latest->name};
  const auto& t = latest->target[latest->last > 0];
  return {latest->name, t.input, t.axis != SDL_GAMEPAD_AXIS_INVALID && SDL_GetGamepadAxis(pad, t.axis) > 0};
}

bool raw_state(RawState& out) {
  std::lock_guard lk(g_mu);
  if (!g_raw || !SDL_JoystickConnected(g_raw)) return false;
  int axes = SDL_GetNumJoystickAxes(g_raw), buttons = SDL_GetNumJoystickButtons(g_raw), hats = SDL_GetNumJoystickHats(g_raw);
  if (axes < 0 || buttons < 0 || hats < 0) return false;
  out.axes.resize(axes);
  out.buttons.resize(buttons);
  out.hats.resize(hats);
  for (int i = 0; i < axes; ++i) out.axes[i] = SDL_GetJoystickAxis(g_raw, i);
  for (int i = 0; i < buttons; ++i) out.buttons[i] = SDL_GetJoystickButton(g_raw, i);
  for (int i = 0; i < hats; ++i) out.hats[i] = SDL_GetJoystickHat(g_raw, i);
  return SDL_JoystickConnected(g_raw);
}

bool apply_mapping(u32 id, const Setup& setup, const std::string& name) {
  return change_mapping(id, &setup, name);
}

bool forget_mapping(u32 id) { return change_mapping(id, nullptr, {}); }

bool get(int slot, XINPUT_STATE* out) {
  std::lock_guard lk(g_mu);
  refresh();
  if (slot < 0 || slot >= int(g_snap.size())) return false;
  *out = g_snap[size_t(slot)];
  return true;
}

void vibrate(int slot, WORD left, WORD right) {
  std::lock_guard lk(g_mu);
  refresh();
  if (slot < 0 || slot >= int(g_snap_pads.size())) return;
  // XInput's motors keep their speed until set again; SDL's longest rumble is 65535 ms.
  SDL_RumbleGamepad(g_snap_pads[size_t(slot)]->gamepad, left, right, 0xFFFF);
}

bool get_merged(XINPUT_STATE* out, u32* extra) {
  if (extra) *extra = 0;
  std::lock_guard lk(g_mu);
  refresh();
  if (g_snap.empty()) return false;
  XINPUT_STATE m{};
  std::string in_use;
  for (size_t i = 0; i < g_snap.size(); ++i) {
    if (!g_snap_pads[i]->active) continue;
    merge(&m, g_snap[i]);
    if (extra) *extra |= g_snap_extra[i];
    in_use += (in_use.empty() ? "" : ", ") + g_snap_pads[i]->name;
  }
  if (in_use != g_in_use) {
    g_in_use = in_use;
    LOG_I("pad", "controllers driving the game: %s", in_use.empty() ? "none yet (each counts from its first input)" : in_use.c_str());
  }
  *out = m;
  return true;
}

}  // namespace rt::pads
