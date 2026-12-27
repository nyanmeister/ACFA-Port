// From PC SETTINGS to AC TEST and back. Only idle selector dialogs can start a trip.
#pragma once
#include "common/bytes.h"

namespace rt::game::ac_test {

enum class Menu { None, Other, System, Hub, Acsis };
constexpr u32 kAcsis = 710, kTest = 906;
constexpr u32 kSelector = 0x1221b90, kSystemSelector = 0x121fdd0, kManager = 0x1222108, kHub = 0x121d048;
constexpr u32 kTestScene = 0x12142f0, kTestKey = 2008;
constexpr bool kReturnThroughHub = true;

struct Buttons {
  bool save = false, install = false, system = false, partner = false, assemble = false, design = false;
  u32 acsis = 0, test = 0;

  void add(u32 id, u32 obj) {
    switch (id) {
      case 9000: save = true; break;
      case 9027: install = true; break;
      case 712: system = true; break;
      case 713: partner = true; break;
      case 900: assemble = true; break;
      case 905: design = true; break;
      case kAcsis: acsis = obj; break;
      case kTest: test = obj; break;
    }
  }
};

// The scene dispatcher (0x57b660) passes one of its three embedded managers to 0x2d9248.
// Scene +4 is its ID, +12 its parent. A manager promotes +24 to +20 and clears +24/+28
// at 0x456fa8. Check the active path as well as the dialog's siblings (a modal can be on
// the same stack). Keep the wanted button out of the signature so its absence is diagnosable.
template <class Read>
Menu recognize(u32 scene, u32 mgr, const Buttons& b, Read read, bool* changing = nullptr) {
  if (changing) *changing = false;
  if (!scene || (mgr != scene + 28 && mgr != scene + 556 && mgr != scene + 1084)) return Menu::Other;
  auto idle = [&](u32 parent, u32 child) {
    if (!parent || read(parent + 20) != child) return false;
    if (!read(parent + 24) && !read(parent + 28)) return true;
    if (changing) *changing = true;
    return false;
  };
  u32 parent = read(scene + 12);
  if (!idle(parent, scene)) return Menu::Other;
  u32 id = read(scene + 4);
  Menu menu;
  u32 hub, slot;
  if (id == 4600 && read(scene) == kSelector && b.system && b.partner) {
    menu = Menu::Hub;
    hub = parent;
    slot = 72;
  } else {
    if (read(parent) != kManager) return Menu::Other;
    hub = read(parent + 12);
    if (!idle(hub, parent)) return Menu::Other;
    if (id == 5001 && read(scene) == kSystemSelector && read(parent + 4) == 4601 && b.save && b.install) {
      menu = Menu::System;
      slot = 84;
    } else if (id == 2001 && read(scene) == kSelector && read(parent + 4) == 2000 && b.assemble && b.design) {
      menu = Menu::Acsis;
      slot = 80;
    } else {
      return Menu::Other;
    }
  }
  if (read(hub) != kHub || read(hub + 4) != 100 || read(hub + slot) != read(hub + 20)) return Menu::Other;
  u32 context = read(hub + 68);
  if (!context || read(context + 32) || read(context + 424) || read(context + 428)) return Menu::Other;
  return menu;
}

// Scr_SetNextScene (0x590908) uses a signed lower_bound, even for an exact match.
// Validate its whole search path including the end sentinel (byte +21, big endian).
template <class Read>
u32 test_child(u32 manager, Read read) {
  u32 head = read(manager + 84), candidate = 0;
  if (!head || head > 0xffffffe8 || ((read(head + 20) >> 16) & 255) != 1) return 0;
  u32 node = read(head + 4);
  for (int depth = 0; depth < 64; ++depth) {
    if (node == head) return candidate && read(candidate + 12) == kTestKey ? read(candidate + 16) : 0;
    if (!node || node > 0xffffffe8 || (read(node + 20) & 0xff0000)) return 0;
    s32 key = s32(read(node + 12));
    if (key >= s32(kTestKey)) candidate = node;
    node = read(node + (key < s32(kTestKey) ? 8 : 0));
  }
  return 0;
}

enum class Step { Wait, Hub, Test, Rewrite, Walk, Return, Open, Stop };
enum class Phase { Begin, First, Loading, Walking, Playing, Leaving, Home, End };

struct Trip {
  Menu origin = Menu::None;
  Phase phase = Phase::Begin;
  u32 hub = 0, manager = 0, original_child = 0;
  s64 quit_at = 0;

  Step walk() {
    phase = Phase::Walking;
    original_child = 0;  // a walk always returns over ACSIS
    return Step::Walk;
  }

  Step enter(Menu top, bool changing, bool checked, bool force_walk = false) {
    // A missed script hook leaves the selector in front. Continue there with the walk.
    if (phase == Phase::First && top == Menu::Acsis) return walk();
    if (phase != Phase::Begin) return Step::Wait;
    if (force_walk) return walk();
    if (top == Menu::None || changing) return Step::Wait;
    if (!checked || top != origin || top == Menu::Other) return walk();
    if (top == Menu::Acsis) {
      phase = Phase::Loading;
      return Step::Test;
    }
    phase = Phase::First;
    return Step::Hub;
  }

  Step select(u32 self, u32 id, u32 key, bool checked) {
    if (phase != Phase::First || self != manager || id != 2000) return Step::Wait;
    if (key != 2001 || !checked) return walk();
    phase = Phase::Loading;  // consume before calling the script binding
    return Step::Rewrite;
  }

  void running() { phase = Phase::Playing; }

  // Result 0 from child 1006 reaches 0x450f00. A restart can stop the mission
  // thread too, but takes a separate handler (0x451690) and never calls this.
  void quit(s64 now) {
    if (phase != Phase::Playing) return;
    quit_at = now;
    phase = Phase::Leaving;
  }

  bool return_through_hub() const {
    return kReturnThroughHub && original_child && (origin == Menu::System || origin == Menu::Hub);
  }

  Step back(bool mission, Menu top, bool checked) {
    if (phase == Phase::End) return Step::Wait;
    if (checked) {
      if (phase == Phase::Playing) return Step::Wait;
      if (phase == Phase::Leaving && (mission || top == Menu::None)) return Step::Wait;
      if (phase == Phase::Leaving && top == Menu::Acsis) {
        if (return_through_hub()) {
          phase = Phase::Home;
          return Step::Return;
        }
        phase = Phase::End;
        return Step::Open;
      }
      if (phase == Phase::Home && !mission) {
        if (top == Menu::None || top == Menu::Acsis) return Step::Wait;
        if (top == origin) {
          phase = Phase::End;
          return Step::Open;
        }
      }
    }
    phase = Phase::End;
    return Step::Stop;
  }
};

enum class Action { Wait, Focus, Circle, Cross, Done, Unexpected, Missing, Disabled, LostFocus, Stalled, Timeout };

// Only a single face-button edge can come from the driver (0x114a3b0, the key table
// used at 0x8ae10). A neutral sample separates it from the closing press or prior step.
// The pad manager reports a face button twice: its own bit (0xf000) and, for Circle and
// Cross, a second bit in 0x30000 (seen in the running game: Circle 0x22000, Cross 0x11000).
inline bool take_edge(u32 edge, bool armed, bool cancelled) {
  u32 face = edge & 0xf000;
  return armed && !cancelled && face && !(face & (face - 1)) && !(edge & ~0x3f000u);
}

struct Walk {
  Menu expected = Menu::None, previous = Menu::None;
  s64 started = 0, progress = 0;
  u32 focusing = 0;

  Action step(s64 now, bool mission, Menu top, u32 target, bool enabled, u32 focus, bool ready) {
    if (mission) return Action::Done;
    if (now - started >= 30000) return Action::Timeout;
    if (now - progress >= 5000) return Action::Stalled;
    if (top == Menu::None || top == previous) return Action::Wait;
    if (top != expected || top == Menu::Other) return Action::Unexpected;
    if (!ready) return Action::Wait;
    if (top != Menu::System) {
      if (!target) return Action::Missing;
      if (!enabled) return Action::Disabled;
      if (focusing) {
        if (now - progress < 150) return Action::Wait;
        if (target != focusing || focus != target) return Action::LostFocus;
      } else if (focus != target) {
        focusing = target;
        progress = now;
        return Action::Focus;
      }
    }
    focusing = 0;
    progress = now;
    previous = top;
    expected = top == Menu::System ? Menu::Hub : top == Menu::Hub ? Menu::Acsis : Menu::None;
    return top == Menu::System ? Action::Circle : Action::Cross;
  }
};

}  // namespace rt::game::ac_test
