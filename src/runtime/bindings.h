// Keyboard, mouse and controller bindings onto the emulated pad (port 0), kept in the [keyboard],
// [menu], [mouse] and [gamepad] sections of the shared settings file (common/settings_file.h; defaults: the game's
// SIMPLE key scheme: WASD move, mouse look, left / right click left / right arm weapon, Space boost,
// Shift quick boost, Q overed boost, Escape pause, Z / X quick turns). In missions a button's keys
// do that button's SIMPLE / REGULAR-A action and press the button the game's control type gives
// it (game/key_assign.h), and key-only controls run sequences (quick turns, two-stage quick boost,
// half press, assault armor). In the game's menus the [menu] keys come first (Enter choose, Escape
// back; game/menu_mouse.h decides where the input goes). The PC SETTINGS screen changes them while
// the game runs.
//
// A controller's buttons ([gamepad]) press the pad controls they are bound to, everywhere and as
// the buttons themselves: the game's own KEY ASSIGN decides what a button does in a mission, as
// with a controller on the console. They can also run the key-only sequences, and buttons the
// PS3's controller does not have (back paddles, Guide, ...) can be bound like any other. The
// sticks and triggers pass through after each controller's dead zones.
#pragma once
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/bytes.h"

namespace acfa {
class Ini;
}

namespace rt::bindings {

// The pad state the keyboard and mouse ask for; sticks are -1 when no bound key drives them.
struct PadOut {
  u16 d1 = 0, d2 = 0;  // cellPad digital words (bit layout of CELL_PAD_BTN_OFFSET_DIGITAL1/2)
  int lx = -1, ly = -1, rx = -1, ry = -1;
  int l2p = -1, r2p = -1;    // L2 / R2 pressure 0-255 (the quick boost half pressed); -1: as the buttons say
  bool lstick_rest = false;  // the left stick at rest whatever drives it (a quick turn's boost)
};

// How the mouse turns and looks in missions: as the controller's right stick, deflected by the
// mouse's speed and cut off where the stick ends (the default), or by moving the camera, which
// the AC then turns to follow (game/input_hooks.cpp).
enum class MouseMode { Stick, Camera };
const char* mouse_mode_name(MouseMode m);  // as in the file: stick, camera

struct MouseSettings {
  double sensitivity_x = 1.0, sensitivity_y = 1.0;  // scale on raw counts: turning, looking up and down
  bool invert_x = false, invert_y = false;
  MouseMode mode = MouseMode::Stick;
};

// Input codes: Windows virtual-key codes 1-255, mouse buttons kMouse + 0..4, wheel up/down,
// controller inputs kPad + PadInput.
constexpr u32 kMouse = 0x100, kWheelUp = 0x200, kWheelDown = 0x201, kPad = 0x300;
// A controller's inputs in XInput's names. From Guide on the order is gamepads.h's Extra bits.
enum PadInput : u32 {
  kPadA, kPadB, kPadX, kPadY, kPadLB, kPadRB, kPadLT, kPadRT, kPadLS, kPadRS, kPadBack, kPadStart,
  kPadDpadUp, kPadDpadDown, kPadDpadLeft, kPadDpadRight,
  kPadGuide, kPadMisc1, kPadPaddle1, kPadPaddle2, kPadPaddle3, kPadPaddle4, kPadTouchpad,
  kPadMisc2, kPadMisc3, kPadMisc4, kPadMisc5, kPadMisc6, kPadInputCount,
  // Stick axes are routed separately, outside the button mask.
  kPadLeftX, kPadLeftY, kPadRightX, kPadRightY
};
// Same order as settings_file.h's kDeadzoneKeys.
inline constexpr PadInput kPadAxes[] = {kPadLeftX, kPadLeftY, kPadRightX, kPadRightY, kPadLT, kPadRT};
int deadzone(PadInput input);  // percent, zero for buttons
void set_deadzone(PadInput input, int percent);
int apply_deadzone(int value, int percent, int full = 32767);  // signed stick or one-sided trigger (full = 255)

// The controllers' state for sample(): bit i set while PadInput i is down (a trigger: past the
// travel the game counts as pressed), the triggers' travel, the sticks as cellPad has them (128
// centre, Y down).
struct PadIn {
  u32 down = 0;
  u32 suppressed = 0;  // still held from PC SETTINGS, so the combo can wait for both releases
  u8 lt = 0, rt = 0;
  u8 lx = 128, ly = 128, rx = 128, ry = 128;
};

// The pad controls the keyboard and mouse can drive, in settings-file order.
size_t control_count();
const char* control_name(size_t c);  // as in the settings file: "cross", "lstick_up", ...

// The captions shared by KEYBOARD / MOUSE, MENU KEYS and CONTROLLERS.
struct ControlText {
  const char* control;
  const char* action;
  const char* pad;
};
const ControlText* text_for(size_t c, bool menu);
std::span<const ControlText> menu_controls();

struct PadDescription {
  std::string pad, mission, menu;
  bool using_default;
};
// Follow [gamepad] and the last mission's KEY ASSIGN. Stick questions ask for left or up.
PadDescription describe_pad(PadInput input, bool positive = false);

void load(const acfa::Ini& ini);  // [keyboard] and [mouse]; logs what it read
void store(acfa::Ini& ini);       // the current bindings and mouse settings
// The layers: gameplay ([keyboard]), the game's menus ([menu]), the controller ([gamepad]).
enum class Layer { Game, Menu, Pad };
std::vector<u32> get(size_t c, Layer l = Layer::Game);
void set(size_t c, const std::vector<u32>& codes, Layer l = Layer::Game);
void reset_defaults(Layer l);     // that layer's bindings (mouse settings stay)

// One snapshot of the inputs for fresh presses in menus. Names refer to the static control
// table. Empty lists are meaningful, including for controls absent from the settings file.
struct MenuLayout {
  std::map<std::string_view, std::vector<u32>> inputs;
  int sticks[2] = {0, 1};  // source of left and right stick: 0 left, 1 right, -1 disabled
};
MenuLayout menu_layout(bool controller);

u32 key_code(const std::string& name);  // keyboard or mouse input name as in the file -> code (0 if unknown)
u32 pad_code(const std::string& name);  // controller input name ("A", "Paddle1", ...) -> code (0 if unknown)
std::string input_name(u32 code);       // code -> the name used in the file ("" if unknown)
// Keys the window keeps for itself (F1 mouse capture, F2 PC SETTINGS, F11 fullscreen) cannot be bound.
bool bindable(u32 code);

// Current keys / mouse buttons / wheel, and the controllers' state when there is one (`pad`; null:
// none connected). `deliver`: this state goes to the game (cellPadGetData): presses since the
// previous delivery count as down even if already released (input_taps_take).
// When detecting the combo, return controller START and SELECT separately, including buttons
// held through the close. Their release is tracked together. Keyboard bindings stay in PadOut.
PadOut sample(bool deliver, const PadIn* pad = nullptr, u16* combo = nullptr);
// The pad button a control's keys press in missions under the game's current button assignment
// ("R1", ...; "" when the control is not a button action or the assignment is not known yet).
std::string mission_button(size_t c);
MouseSettings mouse();
void set_mouse(const MouseSettings& m);

}  // namespace rt::bindings
