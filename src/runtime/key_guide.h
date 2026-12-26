// Menu guide for fresh presses on one device. Take one Source for the whole panel.
#pragma once
#include <array>
#include <atomic>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "runtime/pad_setup.h"

namespace rt::keyguide {

// Font order. The game resolves its confirm/back placeholders before handing over the row.
enum class Control : u8 {
  Up, Down, Left, Right, Circle, Cross, Triangle, Square, R1, R2, L1, L2, RightStick, LeftStick, Start, Select, R3, L3
};
std::optional<Control> from_glyph(char16_t glyph);

enum class Glyphs { Auto, PlayStation, Xbox, Nintendo, Numbers };
inline constexpr std::string_view glyph_names[] = {"auto", "playstation", "xbox", "nintendo", "numbers"};
enum class PadStyle { Joystick, Unknown, Standard, Xbox, Xbox360, PS3, PS4, PS5, Switch, Snes };
// A SNES-style pad prints Nintendo's letters but SDL knows it only as a standard gamepad.
bool snes_named(std::string_view name);
Glyphs pictures(PadStyle style, Glyphs choice = Glyphs::Auto);

enum class Kind { Key, MouseButton, Wheel, Button, Hat, Axis, Game, Label, Dash };
struct Icon {
  Kind kind;
  int index = 0;       // zero-based joystick number, or mouse 0 left, 1 right, 2 middle, 3/4 extra
  int direction = 0;   // hat mask (1/2/4/8 clockwise), wheel +1 up/-1 down, axis +/- half or 0 full
  bool reversed = false;
  Control control{};   // Game: physical button or stick
  std::string key{};   // Key: PC SETTINGS name. Label: literal cap text.
  size_t rank = 0;     // within a row, 0 is the first input for each control
  Glyphs glyphs = Glyphs::Numbers;  // Game: Numbers keeps the button name in a box
  bool operator==(const Icon&) const = default;
};

enum class Mouse { Free, Captured, Off };
struct PadLabels {
  PadStyle style = PadStyle::Xbox;
  std::array<std::string_view, 4> face{};  // south, east, west, north, where known
  bool touchpad_back = false;  // Windows HID reports both Share/Create and touchpad click as Back
};
struct SetupLayouts {
  pads::Setup::Layout menu, mission;
};
struct Source {
  u32 device = 0;  // 0 keyboard/mouse, otherwise controller instance id
  bindings::MenuLayout layout;
  Mouse mouse = Mouse::Free;
  // Menu picks the physical input. Mission tells us where it sits on the controller.
  std::optional<SetupLayouts> setup;
  PadLabels labels;
  Glyphs choice = Glyphs::Auto;
  u32 extras = ~0u;  // available PadInput bits from Guide on (unknown: keep the row if needed)
  u64 missing = 0;   // PadInput bits a gamepad without a saved setup lacks: those controls show a dash
};

// nullopt asks for PS3 names. An empty list is a known unassigned control.
using Result = std::optional<std::vector<Icon>>;
Result resolve(Control control, const Source& source);
Result resolve_row(std::u16string_view glyphs, const Source& source);
// Ready for drawing, including literal captions, dashes and whole-row fallback.
std::vector<Icon> display_row(std::u16string_view glyphs, const Source& source);

struct IconSize {
  float width;
  size_t rank;
};
struct RowSize {
  std::vector<IconSize> icons;
  float description = 0;
};
struct Placement {
  std::vector<float> x;  // one left edge per retained icon
  float text, y;
};
enum class Guide { Panel, Strip };
float panel_opacity(double seconds, double direction);
std::vector<Placement> layout(Guide guide, std::span<const RowSize> rows);

u32 last_device();
Source current_source();

// Keyboard and mouse keep the guide this long after their last press. With a stick used beside
// them (a keypad's thumb stick with a mouse) the pictures would otherwise flip at every nudge
// (asked 2026-12-26). A controller press takes the guide at once from another controller, and
// from the keyboard once the keyboard has been quiet this long.
inline constexpr s64 kKeyboardHoldMs = 10000;
class DeviceChoice {
 public:
  void keys(s64 now_ms);                       // a key or mouse button went down, or the wheel turned
  void mouse_moved(s64 now_ms);                // counts as use once a key or button has been pressed
  void controller(u32 device, s64 now_ms);     // a fresh press on that controller
  u32 device() const { return device_.load(); }  // 0 keyboard and mouse

 private:
  static constexpr s64 kNever = INT64_MIN / 2;
  std::atomic<u32> device_{0};
  std::atomic<s64> keys_at_{kNever};
};
s64 guide_clock_ms();
void note_keyboard_mouse(s64 now_ms = guide_clock_ms());
// Mouse movement does not take the guide, but while the keyboard and mouse have it, it counts as use.
void note_mouse_motion(s64 now_ms = guide_clock_ms());
// One per controller, before the merge. Digital inputs are physical so a hat counts
// once until centred. Stick and trigger travel is dead-zone filtered, scaled to 32767.
class Activity {
 public:
  void sample(u32 device, const pads::RawState& state, s64 now_ms = guide_clock_ms());

 private:
  std::vector<u8> buttons_, hats_, armed_;
};

}  // namespace rt::keyguide
