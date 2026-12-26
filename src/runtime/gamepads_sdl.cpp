// Game controllers on SDL3 (Linux): every controller SDL knows, in XInput's layout (gamepads.h).
// The slots follow the order the controllers were connected in. While another window has the
// focus the controllers read as at rest, unless [gamepad] background is on (the default): SDL
// itself reports them either way (window_sdl.cpp sets the hint).
#include "runtime/gamepads.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "runtime/config.h"
#include "runtime/input.h"
#include "runtime/log.h"
#include "runtime/settings.h"

namespace rt::pads {
namespace {

using Clock = std::chrono::steady_clock;

struct Pad {
  SDL_Gamepad* gamepad = nullptr;
  std::string name;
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
std::map<std::string, std::string> g_mappings;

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

XINPUT_GAMEPAD read(SDL_Gamepad* g) {
  static const struct {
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

u32 read_extra(SDL_Gamepad* g) {
  static const struct {
    SDL_GamepadButton button;
    u32 extra;
  } kButtons[] = {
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
  u32 x = 0;
  for (const auto& b : kButtons)
    if (SDL_GetGamepadButton(g, b.button)) x |= b.extra;
  return x;
}

// Restore the built-ins and replay the setups we want to keep. SDL's database is global.
bool reload(const std::string& except = {}) {
  if (!SDL_ReloadGamepadMappings()) return false;
  bool ok = true;
  for (const auto& [guid, mapping] : g_mappings)
    if (guid != except && !add_mapping(guid, mapping)) ok = false;
  return ok;
}

// Opens new controllers and closes gone ones.
void update_list() {
  static bool loaded = false;  // protected by g_mu, after SDL initialization
  if (!loaded) {
    for (const auto& [guid, mapping] : settings::take_pad_mappings())
      if (add_mapping(guid, mapping)) g_mappings[guid] = mapping;
    loaded = true;
  }
  int n = 0;
  SDL_JoystickID* ids = SDL_GetGamepads(&n);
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
    p.gamepad = g;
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
  if (g_snap_at != Clock::time_point{} && now - g_snap_at < std::chrono::milliseconds(2)) return;
  g_snap_at = now;
  g_snap.clear();
  g_snap_extra.clear();
  g_snap_pads.clear();
  if (!SDL_WasInit(SDL_INIT_GAMEPAD)) return;
  update_list();
  const bool live = input_has_focus() || cfg().pad_background.load(std::memory_order_relaxed);
  for (auto& [id, p] : g_pads) {
    XINPUT_GAMEPAD s{};  // not listening: at rest, so nothing stays held
    u32 x = 0;
    if (live) {
      s = read(p.gamepad);
      x = read_extra(p.gamepad);
      if (!p.active && (std::memcmp(&s, &p.first, sizeof s) != 0 || x != p.extra_first)) p.active = true;
    }
    if (std::memcmp(&s, &p.last, sizeof s) != 0 || x != p.extra_last) ++p.packet;
    p.last = s;
    p.extra_last = x;
    XINPUT_STATE st{};
    st.dwPacketNumber = p.packet;
    st.Gamepad = s;
    g_snap.push_back(st);
    g_snap_extra.push_back(x);
    g_snap_pads.push_back(&p);
  }
}

bool change_mapping(u32 id, const std::string& mapping) {
  std::lock_guard lk(g_mu);
  std::string guid = guid_for(id);
  if (guid.find_first_not_of('0') == std::string::npos) return false;
  bool forget = mapping.empty();
  if (forget && !g_mappings.contains(guid)) return false;
  // Snapshots point into g_pads. Rebuild them under the same lock before any reader runs.
  auto reopen = [&] {
    std::erase_if(g_pads, [&](const auto& item) {
      if (guid_for(item.first) != guid) return false;
      SDL_CloseGamepad(item.second.gamepad);
      return true;
    });
    std::erase_if(g_ignored, [&](auto other) { return guid_for(other) == guid; });
    g_snap_at = {};
    refresh();
  };
  bool ok = forget ? reload(guid) : add_mapping(guid, mapping);
  if (ok) {
    reopen();
    ok = (forget || g_pads.contains(id)) && settings::save_pad_mapping(guid, mapping);
  }
  if (!ok) {
    if (!reload()) LOG_W("pad", "could not restore mappings: %s", SDL_GetError());
    reopen();
    return false;
  }
  if (forget) g_mappings.erase(guid);
  else g_mappings[guid] = mapping;
  return true;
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
                      g_ignored.contains(id) || ignored(name), g_mappings.contains(guid)});
  }
  SDL_free(ids);
  return result;
}

bool begin_setup(u32 id) {
  std::lock_guard lk(g_mu);
  if (g_raw) SDL_CloseJoystick(g_raw);
  g_raw = SDL_OpenJoystick(id);
  return g_raw != nullptr;
}

void end_setup() {
  std::lock_guard lk(g_mu);
  if (g_raw) SDL_CloseJoystick(g_raw);
  g_raw = nullptr;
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

bool apply_mapping(u32 id, const std::string& mapping) {
  return !mapping.empty() && change_mapping(id, mapping);
}

bool forget_mapping(u32 id) { return change_mapping(id, {}); }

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
