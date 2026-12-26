#include "runtime/key_guide.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>

namespace rt::keyguide {
namespace {

using namespace bindings;
using pads::Setup;
using Icons = std::vector<Icon>;

DeviceChoice g_choice;

// The named input whose physical position the game's picture represents.
constexpr struct {
  std::string_view name;
  PadInput physical;
} buttons[] = {
    {"up", kPadDpadUp}, {"down", kPadDpadDown}, {"left", kPadDpadLeft}, {"right", kPadDpadRight},
    {"circle", kPadB}, {"cross", kPadA}, {"triangle", kPadY}, {"square", kPadX},
    {"r1", kPadRB}, {"r2", kPadRT}, {"l1", kPadLB}, {"l2", kPadLT},
    {"", kPadRightX}, {"", kPadLeftX}, {"start", kPadStart}, {"select", kPadBack}, {"r3", kPadRS}, {"l3", kPadLS},
};
static_assert(std::size(buttons) == int(Control::L3) + 1);

std::string name_for_cap(u32 code) {
  auto name = input_name(code);
  if (name.starts_with("Num") && name.size() == 4) name = "NUMPAD " + name.substr(3);
  for (char& c : name)
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
  return name;
}

bool keyboard(Icons& out, u32 code, Mouse mouse) {
  if (code >= kPad || !bindable(code)) return false;
  if (code >= kMouse) {
    // Only captured raw input feeds mouse codes into bindings::sample.
    if (mouse != Mouse::Captured) return true;
    if (code == kWheelUp || code == kWheelDown) out.push_back({Kind::Wheel, 0, code == kWheelUp ? 1 : -1});
    else out.push_back({Kind::MouseButton, int(code - kMouse)});
    return true;
  }
  out.push_back({Kind::Key, 0, 0, false, {}, name_for_cap(code)});
  return true;
}

Icon label(std::string name) { return {Kind::Label, 0, 0, false, {}, std::move(name)}; }

std::optional<Control> position(PadInput input) {
  if (input == kPadLeftY) return Control::LeftStick;
  if (input == kPadRightY) return Control::RightStick;
  for (size_t i = 0; i < std::size(buttons); ++i)
    if (buttons[i].physical == input) return Control(i);
  return std::nullopt;
}

// Axis inversion changes the travel, not the physical input. A whole axis may
// overlap two different mission controls, in which case keep its raw picture.
std::optional<Control> mission_position(const Setup::Input& a, const Setup::Layout& mission) {
  std::optional<Control> result;
  for (int i = 0; i < Setup::count; ++i) {
    if (!mission[i].assigned() || !a.overlaps(mission[i])) continue;
    if (result) return std::nullopt;
    result = position(Setup::input(i));
  }
  return result;
}

bool controller(Icons& out, PadInput input, const Source& source) {
  bool numbers = pictures(source.labels.style, source.choice) == Glyphs::Numbers;
  if (input >= kPadGuide && input < kPadInputCount) {
    if (!(source.extras & (1u << input))) return true;
    if ((source.setup && numbers) || source.extras == ~0u) return false;
    out.push_back(label(name_for_cap(kPad + input)));
    return true;
  }
  if (!source.setup) {
    if (source.missing >> input & 1) return true;
    auto c = position(input);
    if (!c) return false;
    out.push_back({Kind::Game, 0, 0, false, *c});
    if (input == kPadBack && source.labels.touchpad_back) out.push_back(label("TOUCHPAD"));
    return true;
  }
  const auto& layout = source.setup->menu;
  for (int i = 0; i < Setup::count; ++i) {
    if (Setup::input(i) != input) continue;
    const auto& a = layout[i];
    if (!a.assigned()) return true;
    if (a.index < 0) return false;
    for (const auto& other : layout)
      if (&other != &a && other.assigned() && a.overlaps(other)) return false;
    if (!numbers) {
      if (auto c = mission_position(a, source.setup->mission)) {
        out.push_back({Kind::Game, 0, 0, false, *c});
        return true;
      }
    }
    switch (a.kind) {
      case Setup::Kind::Button: out.push_back({Kind::Button, a.index}); break;
      case Setup::Kind::Hat:
        if (a.direction < 1 || a.direction > 15) return false;
        out.push_back({Kind::Hat, a.index, a.direction});
        break;
      case Setup::Kind::Half:
        if (a.direction != -1 && a.direction != 1) return false;
        out.push_back({Kind::Axis, a.index, a.direction, a.reversed});
        break;
      case Setup::Kind::Full: out.push_back({Kind::Axis, a.index, 0, a.reversed}); break;
      default: return false;
    }
    return true;
  }
  return false;
}

std::string pad_name(Control c, const PadLabels& labels, Glyphs set = Glyphs::Numbers) {
  using enum PadStyle;
  constexpr const char* ps3[] = {"UP", "DOWN", "LEFT", "RIGHT", "CIRCLE", "CROSS", "TRIANGLE", "SQUARE",
                                 "R1", "R2", "L1", "L2", "R STICK", "L STICK", "START", "SELECT", "R3", "L3"};
  constexpr const char* xbox[] = {"UP", "DOWN", "LEFT", "RIGHT", "B", "A", "Y", "X",
                                  "RB", "RT", "LB", "LT", "R STICK", "L STICK", "MENU", "VIEW", "RS", "LS"};
  constexpr const char* sw[] = {"UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y",
                                "R", "ZR", "L", "ZL", "R STICK", "L STICK", "+", "-", "RS", "LS"};
  static_assert(std::size(ps3) == std::size(buttons) && std::size(xbox) == std::size(ps3) && std::size(sw) == std::size(ps3));
  size_t i = size_t(c);
  auto input = buttons[i].physical;
  if (input <= kPadY && !labels.face[input].empty() &&
      (set == Glyphs::Numbers || (set == Glyphs::Nintendo && labels.style == Switch)))
    return std::string(labels.face[input]);
  if (set == Glyphs::Numbers) set = pictures(labels.style);
  if (set == Glyphs::Nintendo) {
    if (labels.style == Snes && c == Control::Start) return "START";
    if (labels.style == Snes && c == Control::Select) return "SELECT";
    return sw[i];
  }
  if (set == Glyphs::Xbox) {
    if (labels.style == Xbox360 && c == Control::Start) return "START";
    if (labels.style == Xbox360 && c == Control::Select) return "BACK";
    return xbox[i];
  }
  if (labels.style == PS4 || labels.style == PS5) {
    if (c == Control::Start) return "OPTIONS";
    if (c == Control::Select) return labels.style == PS5 ? "CREATE" : "SHARE";
  }
  return ps3[i];
}

}  // namespace

bool snes_named(std::string_view name) {
  std::string lower(name);
  for (char& ch : lower)
    if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
  for (std::string_view word : {"snes", "super nintendo", "super famicom", "sfc30", "sn30"})
    if (lower.find(word) != std::string::npos) return true;
  return false;
}

Glyphs pictures(PadStyle style, Glyphs choice) {
  if (choice != Glyphs::Auto) return choice;
  using enum PadStyle;
  switch (style) {
    case Joystick: return Glyphs::Numbers;
    case PS3: case PS4: case PS5: return Glyphs::PlayStation;
    case Switch: case Snes: return Glyphs::Nintendo;
    default: return Glyphs::Xbox;
  }
}

std::optional<Control> from_glyph(char16_t glyph) {
  if (glyph < u'a' || glyph > u'r') return std::nullopt;
  return Control(glyph - u'a');
}

Result resolve(Control control, const Source& source) {
  if (size_t(control) >= std::size(buttons) || (!source.device && source.setup)) return std::nullopt;
  Icons out;
  const auto& layout = source.layout;
  auto add = [&](std::string_view name) {
    auto it = layout.inputs.find(name);
    if (it == layout.inputs.end()) return false;
    for (u32 code : it->second) {
      if (source.device) {
        if (code < kPad || code >= kPad + kPadInputCount || !controller(out, PadInput(code - kPad), source)) return false;
      } else if (!keyboard(out, code, source.mouse)) return false;
    }
    return true;
  };
  if (control == Control::LeftStick || control == Control::RightStick) {
    bool right = control == Control::RightStick;
    int from = layout.sticks[right];
    if (source.device && from != -1) {
      if (from != 0 && from != 1) return std::nullopt;
      if (!controller(out, from ? kPadRightX : kPadLeftX, source)) return std::nullopt;
      if (source.setup && !controller(out, from ? kPadRightY : kPadLeftY, source)) return std::nullopt;
      if (out.size() == 2 && out[0].kind == Kind::Game && out[0] == out[1]) out.pop_back();
    }
    // Buttons and keys can also drive individual directions, even with stick routing off.
    constexpr std::string_view directions[2][4] = {
        {"lstick_up", "lstick_down", "lstick_left", "lstick_right"},
        {"rstick_up", "rstick_down", "rstick_left", "rstick_right"},
    };
    for (auto name : directions[right])
      if (!add(name)) return std::nullopt;
  } else if (!add(buttons[size_t(control)].name)) return std::nullopt;

  if (!source.device && source.mouse == Mouse::Free) {
    if (control == Control::Cross) out.push_back({Kind::MouseButton, 0});
    if (control == Control::Circle) out.push_back({Kind::MouseButton, 1});
    if (control == Control::Up) out.push_back({Kind::Wheel, 0, 1});
    if (control == Control::Down) out.push_back({Kind::Wheel, 0, -1});
  }
  return out;
}

Result resolve_row(std::u16string_view glyphs, const Source& source) {
  Icons row;
  for (char16_t glyph : glyphs) {
    auto control = from_glyph(glyph);
    if (!control) return std::nullopt;
    auto icons = resolve(*control, source);
    if (!icons) return std::nullopt;
    // A routed stick consumes two full axes together. Neither is an alternate.
    if ((*control == Control::LeftStick || *control == Control::RightStick) && source.setup &&
        icons->size() >= 2 && (*icons)[0].kind == Kind::Axis && (*icons)[1].kind == Kind::Axis &&
        !(*icons)[0].direction && !(*icons)[1].direction) {
      (*icons)[0] = label("AXES " + std::to_string((*icons)[0].index) + " / " + std::to_string((*icons)[1].index));
      icons->erase(icons->begin() + 1);
    }
    if (icons->empty()) icons->push_back({Kind::Dash});
    for (size_t i = 0; i < icons->size(); ++i) {
      (*icons)[i].rank = i;
      row.push_back(std::move((*icons)[i]));
    }
  }
  if (glyphs.size() > 1)
    std::stable_sort(row.begin(), row.end(), [](const Icon& a, const Icon& b) { return a.rank < b.rank; });
  return row;
}

Icons display_row(std::u16string_view glyphs, const Source& source) {
  auto row = resolve_row(glyphs, source);
  if (!row) {
    Icons fallback;
    for (char16_t glyph : glyphs) {
      auto c = from_glyph(glyph);
      fallback.push_back(label(c ? pad_name(*c, {PadStyle::PS3}) : "?"));
    }
    return fallback;
  }
  for (auto& icon : *row) {
    switch (icon.kind) {
      case Kind::Game:
        icon.glyphs = pictures(source.labels.style, source.choice);
        icon.key = pad_name(icon.control, source.labels, icon.glyphs);
        break;
      case Kind::Button: icon.key = std::to_string(icon.index); break;
      case Kind::Hat: if (icon.index) icon.key = std::to_string(icon.index); break;
      case Kind::Axis:
        icon.key = "AXIS " + std::to_string(icon.index) + (icon.direction > 0 ? " +" : icon.direction < 0 ? " -" : "");
        break;
      default: break;
    }
  }
  return std::move(*row);
}

float panel_opacity(double seconds, double direction) {
  if (!std::isfinite(seconds) || !std::isfinite(direction) || direction == 0) return 1;
  // The rows stay at their final positions. Wait until the growing panel covers them.
  double progress = std::clamp(seconds / (direction > 0 ? 0.1667 : 0.15), 0.0, 1.0);
  double opacity = std::clamp((progress - 0.6) / 0.4, 0.0, 1.0);
  // At 100.2 ms the opening is still below one 8-bit alpha step.
  return opacity < 1.0 / 255 ? 0.f : float(opacity);
}

std::vector<Placement> layout(Guide guide, std::span<const RowSize> rows) {
  constexpr float left = 345, gutter = 26;
  float text = 468, right = 1197, limit = 945;
  for (const auto& row : rows) limit = std::min(limit, 945 - row.description);
  std::vector<Placement> result(rows.size());
  for (size_t i = 0; i < rows.size(); ++i) {
    const auto& row = rows[i];
    auto& p = result[i];
    float width = 0;
    for (size_t j = 0; j < row.icons.size(); ++j) {
      auto icon = row.icons[j];
      float x = width + (!j ? 0 : icon.rank == row.icons[j - 1].rank ? 3 : 9);
      // All first choices survive. Drop only the suffix that would push the longest
      // description off the panel, leaving shorter rows their own alternates.
      if (guide == Guide::Panel && icon.rank && left + x + icon.width + gutter > limit) break;
      p.x.push_back(x);
      width = x + icon.width;
    }
    if (guide == Guide::Panel) {
      p.y = 154 + 30 * float(i);
      for (float& x : p.x) x += left;
      text = std::max(text, left + width + gutter);
    } else {
      p.y = 57;
      p.text = right - row.description;
      float start = p.text - 3 - width;
      for (float& x : p.x) x += start;
      right = start - 10;
    }
  }
  if (guide == Guide::Panel)
    for (auto& p : result) p.text = text;
  return result;
}

void DeviceChoice::keys(s64 now_ms) {
  keys_at_ = now_ms;
  device_ = 0;
}
// A mouse nudged by someone who plays with a controller only must not make the controller wait.
void DeviceChoice::mouse_moved(s64 now_ms) {
  if (keys_at_ != kNever) keys_at_ = now_ms;
}
void DeviceChoice::controller(u32 device, s64 now_ms) {
  if (device_ != 0 || now_ms - keys_at_ >= kKeyboardHoldMs) device_ = device;
}

u32 last_device() { return g_choice.device(); }
s64 guide_clock_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void note_keyboard_mouse(s64 now_ms) { g_choice.keys(now_ms); }
void note_mouse_motion(s64 now_ms) { g_choice.mouse_moved(now_ms); }

void Activity::sample(u32 device, const pads::RawState& state, s64 now_ms) {
  bool pressed = false;
  auto edges = [&](const auto& current, auto& previous) {
    if (current.size() == previous.size())
      for (size_t i = 0; i < current.size(); ++i)
        if (current[i] && !previous[i]) pressed = true;
    previous = current;
  };
  edges(state.buttons, buttons_);
  edges(state.hats, hats_);
  // Require a visit to neutral before each excursion. A throttle already at its endpoint
  // when connected (or held there through a keyboard press) never takes over the guide.
  armed_.resize(state.axes.size());
  for (size_t i = 0; i < state.axes.size(); ++i) {
    int travel = std::abs(int(state.axes[i]));
    if (travel <= pads::kRelease) armed_[i] = true;
    if (travel > 11000 && armed_[i]) {
      pressed = true;
      armed_[i] = false;
    }
  }
  if (pressed) g_choice.controller(device, now_ms);
}

}  // namespace rt::keyguide
