// Game controllers for the pad emulation (sys_io), the system dialogs and PC SETTINGS: XInput
// controllers (Xbox and compatible) and PlayStation controllers (DUALSHOCK 4, DualSense, DualSense
// Edge; USB and Bluetooth) read through Windows' HID, all in XInput's layout so every reader treats
// them alike. Cross is A, Circle B, Square X, Triangle Y, L1 / R1 the shoulders, L2 / R2 the
// triggers (analog), Options START, Share / Create and the touchpad click BACK (the PS3's SELECT).
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>

#include <cstddef>
#include <optional>

#include "common/bytes.h"
#include "runtime/pad_setup.h"

namespace rt::keyguide { struct Source; }

namespace rt::pads {

constexpr int kSlots = 4;

// Filter each controller before selecting the stronger stick. Setup reads the raw samples.
inline void apply_deadzones(XINPUT_GAMEPAD& p) {
  using namespace bindings;
  p.sThumbLX = SHORT(apply_deadzone(p.sThumbLX, deadzone(kPadLeftX)));
  p.sThumbLY = SHORT(apply_deadzone(p.sThumbLY, deadzone(kPadLeftY)));
  p.sThumbRX = SHORT(apply_deadzone(p.sThumbRX, deadzone(kPadRightX)));
  p.sThumbRY = SHORT(apply_deadzone(p.sThumbRY, deadzone(kPadRightY)));
  p.bLeftTrigger = BYTE(apply_deadzone(p.bLeftTrigger, deadzone(kPadLT), 255));
  p.bRightTrigger = BYTE(apply_deadzone(p.bRightTrigger, deadzone(kPadRT), 255));
}

// PC SETTINGS selects a live instance. A saved setup covers all devices with its GUID.
struct Controller {
  u32 id;
  std::string name, guid;
  bool mapped, ignored, saved;
  bool operator==(const Controller&) const = default;
};
std::vector<Controller> controllers();
// The page keeps one raw reader open for both the live display and the questions.
struct LiveInput {
  std::string name;  // most recently changed input still active, empty at rest
  bindings::PadInput input = bindings::kPadInputCount;
  bool positive = false;  // right or down on the mapped stick
};
bool begin_setup(u32 id);
bool raw_state(RawState& out);
// Cached by live instance. False for a missing device or a layout we cannot describe.
bool guide_layout(keyguide::Source& source);
#ifndef _WIN32
std::string current_mapping(u32 id);
std::string current_menu(u32 id);
bool apply_mapping(u32 id, const Setup& setup, const std::string& name);
LiveInput live_input(const RawState& raw, const Setup* setup, std::vector<RawUse>& uses);
#else
bool apply_mapping(u32 id, const std::string& mapping);
#endif
void end_setup();
bool forget_mapping(u32 id);

// Controller slot `slot` (0-3): the XInput controllers first (in their XInput order), then the
// PlayStation controllers in the order they were connected. False when the slot holds none.
// Callers check input_isolated() themselves.
bool get(int slot, XINPUT_STATE* out);
// Vibration of the controller in `slot` (XInput's motor speeds; PlayStation controllers: none yet).
void vibrate(int slot, WORD left, WORD right);
// Every controller in use as one (the game's one player, pad port 0): the buttons of all, each
// trigger's and each stick's strongest. A controller counts once its state has changed since it
// was found, so a device that only ever reports one state (a stuck trigger or stick) does not drive
// the game. False when no controller is connected. Ports 1-3 stay empty: a second device for the
// same controller (Steam Input's or DS4Windows' virtual pad beside the DualSense itself) moved the
// menus twice, and a player's DualSense behind another device drove the menus but not the AC
// (players' reports, 2026-11-13).
// `extra`: the merged controllers' buttons that XInput's layout has no place for (Extra bits).
bool get_merged(XINPUT_STATE* out, u32* extra = nullptr);
// Buttons beyond XInput's (SDL names them; the Windows readers report none). bindings.h's pad
// inputs from Guide on follow this order.
enum Extra : u32 {
  kExtraGuide = 1u << 0,
  kExtraMisc1 = 1u << 1,  // Share (Xbox Series), microphone (DualSense), Capture (Switch Pro)
  // Back paddles, numbered as the Xbox Elite's: 1 upper right, 2 lower right, 3 upper left, 4 lower left
  kExtraPaddle1 = 1u << 2, kExtraPaddle2 = 1u << 3, kExtraPaddle3 = 1u << 4, kExtraPaddle4 = 1u << 5,
  kExtraTouchpad = 1u << 6,
  kExtraMisc2 = 1u << 7, kExtraMisc3 = 1u << 8, kExtraMisc4 = 1u << 9, kExtraMisc5 = 1u << 10, kExtraMisc6 = 1u << 11,
};
// One controller's state added to a merged one (get_merged): its buttons, the stronger trigger
// and the farther stick.
void merge(XINPUT_STATE* merged, const XINPUT_STATE& one);

// One input report of a PlayStation controller (report id first) in XInput's layout; false when
// it is not a state report.
enum class Model { DualShock4, DualSense };
bool parse_report(Model model, bool bluetooth, const u8* report, size_t size, XINPUT_GAMEPAD* out);

}  // namespace rt::pads
