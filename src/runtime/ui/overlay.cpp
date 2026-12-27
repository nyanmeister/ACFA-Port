#include "runtime/ui/overlay.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#include <d3d11_1.h>
#ifdef _WIN32
#include <d2d1_1.h>
#include <dwrite.h>
#else
#include <SDL3/SDL_keyboard.h>
#include <pango/pangocairo.h>

#include <filesystem>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common/settings_file.h"
#include "runtime/bindings.h"
#include "runtime/config.h"
#include "runtime/game/frame_policy.h"
#include "runtime/game/menu_mouse.h"
#include "runtime/gamepads.h"
#include "runtime/gpu/d3d11_device.h"
#include "runtime/gpu/display.h"
#include "runtime/gpu/window.h"
#include "runtime/input.h"
#include "runtime/key_guide.h"
#include "runtime/log.h"
#include "runtime/online/session.h"
#include "runtime/settings.h"
#include "runtime/sysdialog.h"

namespace rt::ui {
namespace {

using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------------------------------------
// Rows rebuilt from the live settings after every change.
enum class Kind { Choice, Action, Slider, Binding, Buttons };
enum Id { kFps, kMode, kMonitor, kWindow, kFsResolution, kFsRefresh, kRenderScale, kGrade, kGradeStrength, kColorRestore, kHaze,
          kMouseMode, kSensitivityX, kSensitivityY, kInvertX, kInvertY, kArenaFixes, kSkipIntro, kKeyGuide, kPadBackground, kBind, kButtons,
          kOnlinePlay, kPlayerName, kPort, kLocalSearch, kPlayers, kOnlineStatus, kTryTest, kDevice, kPictures, kSetup, kForget, kZones, kZone, kCombo };
constexpr const char* kGrades[] = {"off", "horizon", "ember", "clarity"};

struct Row {
  Kind kind = Kind::Choice;
  Id id = kFps;
  std::string label, tag, value_note, side_note;  // Slider: notes left and right of the bar
  std::string help;                               // shown in the help bar while the row has the focus
  std::vector<std::string> options;  // Choice
  int index = 0;
  bool enabled = true;
  double value = 0, lo = 0, hi = 1, step = 0.1;  // Slider
  size_t control = 0;                            // binding or pad axis
  bool menu = false;                             // Binding: the [menu] layer (keys in the game's menus)
  std::string slots[2];                          // Binding: input names ("" = none)
};

const char* const kPages[] = {"DISPLAY", "KEYBOARD / MOUSE", "MENU KEYS", "GAME", "ONLINE", "CONTROLLERS"};
constexpr int kPageCount = int(std::size(kPages));
constexpr int kGamePage = 3;
constexpr int kOnlinePage = 4;
constexpr int kControllersPage = 5;

using bindings::ControlText;
using bindings::text_for;

std::string upper(std::string s) {
  for (char& ch : s) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  return s;
}

std::string key_label(u32 code) {
  std::string n = bindings::input_name(code);
  if (n == "Mouse1") return "LEFT CLICK";
  if (n == "Mouse2") return "RIGHT CLICK";
  if (n == "Mouse3") return "MIDDLE CLICK";
  if (n == "Mouse4") return "MOUSE 4";
  if (n == "Mouse5") return "MOUSE 5";
  if (n == "WheelUp") return "WHEEL UP";
  if (n == "WheelDown") return "WHEEL DOWN";
  if (n.rfind("Num", 0) == 0 && n.size() == 4) return "NUMPAD " + n.substr(3);
  return upper(n);
}

// Screen state. The window thread changes it (input, controller polling); the presenting thread
// draws a copy; the pad module reads the controller mode.
enum class State { Closed, Open, Closing };
std::recursive_mutex g_mu;
std::atomic<State> g_state{State::Closed};
std::atomic<bool> g_open_request{false};
enum class Request { None, Open, Close, Back, TestReturn };
std::atomic<Request> g_shortcut{Request::None};
int g_page = 0, g_focus = 0, g_slot = 0, g_scroll = 0;
bool g_capturing = false;
std::vector<Row> g_rows;
std::string g_toast;
Clock::time_point g_toast_until, g_default_armed_until;
bool g_restore_capture = false;
int g_client_w = 1280, g_client_h = 720;
bool g_drag_slider = false;
std::atomic<u16> g_suppress[4];
u16 g_pad_held = 0;  // controller buttons held during the last poll (window thread)
u16 g_open_buttons = 0;  // buttons already down when the screen opened
// System dialogs wait for input from the window thread. Only the worker waits, and the window
// thread takes the result in tick() before letting the page handle input again.
using acfa::settings::Online;
std::future<bool> g_edit;
u32 g_forget_id = 0;

struct ControllerView {
  static constexpr int axes = 10, buttons = 32, hats = 4;
  pads::RawState raw;
  std::vector<pads::RawUse> uses;
  pads::LiveInput live;
  std::optional<pads::Setup> setup;
  int selection = 0;  // control index or one of the buttons below the list
  int bank = 0;
  bool reading = false;
  int banks() const {
    return std::max({1, (int(raw.axes.size()) + axes - 1) / axes, (int(raw.buttons.size()) + buttons - 1) / buttons,
                     (int(raw.hats.size()) + hats - 1) / hats});
  }
};
ControllerView g_pad_view;
bool g_zones = false;
std::vector<pads::Controller> g_devices;
int g_selected = 0;
Clock::time_point g_scan_at;

void select_device(int index) {
  pads::end_setup();
  g_pad_view = {};
  g_selected = index;
  if (g_devices.empty()) return;
  g_pad_view.reading = pads::begin_setup(g_devices[index].id) && pads::raw_state(g_pad_view.raw);
}

void leave_controllers() {
  if (g_page != kControllersPage) return;
  pads::end_setup();
  g_devices.clear();
  g_zones = false;
  g_pad_view = {};
  g_scan_at = {};
}

// A display mode, or an exclusive fullscreen resolution or refresh rate, chosen on the screen: shown
// at once, applied once the choice has rested kDisplaySettle seconds, or when the screen closes.
// Until 0.7.5 every step applied at once, and stepping from WINDOWED to BORDERLESS FULLSCREEN
// passed through exclusive FULLSCREEN: a display switch per key press, seconds of black each on
// some monitors (a player's report, 2026-11-11: "selecting Display Mode breaks the game").
constexpr double kDisplaySettle = 0.7;
struct PendingDisplay {
  bool mode = false, fs = false;
  acfa::settings::Mode m = acfa::settings::Mode::Windowed;
  int w = 0, h = 0, hz = 0;
  Clock::time_point at{};
};
PendingDisplay g_pending;  // g_mu

acfa::settings::Display display_shown() {
  acfa::settings::Display d = settings::display();
  if (g_pending.mode) d.mode = g_pending.m;
  if (g_pending.fs) d.fs_width = g_pending.w, d.fs_height = g_pending.h, d.fs_hz = g_pending.hz;
  return d;
}

void apply_pending_display() {
  using acfa::settings::Mode;
  PendingDisplay p = g_pending;
  g_pending = {};
  acfa::settings::Display now = settings::display();
  if (p.mode && p.m == now.mode) p.mode = false;  // back where it was
  if (p.fs && p.w == now.fs_width && p.h == now.fs_height && p.hz == now.fs_hz) p.fs = false;
  bool to_full = p.mode ? p.m == Mode::Fullscreen : now.mode == Mode::Fullscreen;
  if (p.mode && !to_full) settings::set_mode(p.m);  // out of exclusive fullscreen first: a new resolution is then only kept
  if (p.fs) settings::set_fullscreen_mode(p.w, p.h, p.hz);
  if (p.mode && to_full) settings::set_mode(p.m);
}

// Only a dialog the port started needs a Circle press on close.
enum class Behind { Install, Menu, Pause };
Behind g_behind = Behind::Install;
constexpr double kQuestionReady = 1.0, kPressTime = 0.15, kAfterPress = 0.3;
Clock::time_point g_task_started;
Clock::time_point g_pause_deadline;
std::atomic<s64> g_start_to{0};  // nonzero until PAUSE appears or times out
std::atomic<s64> g_cancel_from{0}, g_cancel_to{0}, g_closed_at{0};  // steady-clock ticks
s64 ticks(Clock::time_point t) { return t.time_since_epoch().count(); }
Clock::time_point after(Clock::time_point t, double seconds) {
  return t + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
}

bool can_try_test() {
  return !game::mission_running() && !online::in_room() &&
         (g_behind == Behind::Install || (g_behind == Behind::Menu && game::ac_test_available()));
}

std::vector<Row> build_rows(int page) {
  std::vector<Row> rows;
  if (page == 0) {
    acfa::settings::Display d = display_shown();
    double fps = cfg().fps.load();
    Row r;
    r.kind = Kind::Choice;
    r.id = kFps;
    r.label = "FRAME RATE";
    r.index = -1;
    for (const auto& c : acfa::settings::fps_choices()) {
      r.options.push_back(upper(c.label));
      if (std::fabs(c.fps - fps) < 0.01) r.index = int(r.options.size()) - 1;
    }
    if (r.index < 0) {
      r.options.push_back(acfa::settings::fps_text(fps) + "  (UNTESTED)");
      r.index = int(r.options.size()) - 1;
    }
    rows.push_back(r);
    using acfa::settings::Mode;
    Row m;
    m.kind = Kind::Choice;
    m.id = kMode;
    m.label = "DISPLAY MODE";
    m.options = {"WINDOWED", "BORDERLESS FULLSCREEN", "FULLSCREEN"};  // windowed and borderless side by side
    m.index = d.mode == Mode::Borderless ? 1 : d.mode == Mode::Fullscreen ? 2 : 0;
    rows.push_back(m);
    std::vector<gpu::Monitor> monitors = gpu::window_monitors();
    if (monitors.size() > 1) {  // which monitor the game uses
      Row mon;
      mon.kind = Kind::Choice;
      mon.id = kMonitor;
      mon.label = "MONITOR";
      mon.index = 0;
      for (size_t i = 0; i < monitors.size(); ++i) {
        const gpu::Monitor& g = monitors[i];
        mon.options.push_back(acfa::strprintf("%zu   %d x %d%s", i + 1, g.w, g.h, g.primary ? "   (PRIMARY)" : ""));
        if (d.monitor.empty() ? g.primary : g.device == d.monitor) mon.index = int(i);
      }
      rows.push_back(mon);
    }
    Row w;
    w.kind = Kind::Choice;
    w.label = "RESOLUTION";
    w.index = -1;
    int mw = 0, mh = 0;
    gpu::window_monitor_size(&mw, &mh);
    if (d.mode == Mode::Windowed) {  // the window's size
      w.id = kWindow;
      int aw = 0, ah = 0;
      gpu::window_work_area(&aw, &ah);
      for (const auto& s : acfa::settings::window_sizes()) {
        if (aw && (s.w > aw || s.h > ah) && !(s.w == d.width && s.h == d.height)) continue;
        w.options.push_back(acfa::strprintf("%d x %d", s.w, s.h));
        if (s.w == d.width && s.h == d.height) w.index = int(w.options.size()) - 1;
      }
      if (w.index < 0) {
        w.options.push_back(acfa::strprintf("%d x %d", d.width, d.height));
        w.index = int(w.options.size()) - 1;
      }
      rows.push_back(w);
    } else if (d.mode == Mode::Borderless) {  // the monitor as it is
      w.id = kWindow;
      w.enabled = false;
      w.options.push_back(acfa::strprintf("%d x %d", mw, mh));
      w.index = 0;
      rows.push_back(w);
    } else {  // exclusive fullscreen: the output's display modes
      w.id = kFsResolution;
      std::vector<gpu::display::Mode> modes = gpu::display::modes();
      int cw = d.fs_width ? d.fs_width : mw, ch = d.fs_width ? d.fs_height : mh;
      for (const auto& md : modes) {
        std::string t = acfa::strprintf("%u x %u", md.w, md.h);
        if (std::find(w.options.begin(), w.options.end(), t) == w.options.end()) w.options.push_back(t);
        if (int(md.w) == cw && int(md.h) == ch) w.index = int(std::find(w.options.begin(), w.options.end(), t) - w.options.begin());
      }
      if (w.index < 0) {
        w.options.push_back(acfa::strprintf("%d x %d", cw, ch));
        w.index = int(w.options.size()) - 1;
      }
      rows.push_back(w);
      Row hz;
      hz.kind = Kind::Choice;
      hz.id = kFsRefresh;
      hz.label = "REFRESH RATE";
      hz.index = -1;
      int want = d.fs_hz ? d.fs_hz : int(gpu::display::refresh_hz());
      for (auto it = modes.rbegin(); it != modes.rend(); ++it)  // ascending
        if (int(it->w) == cw && int(it->h) == ch) {
          std::string t = acfa::strprintf("%u HZ", it->hz);
          if (std::find(hz.options.begin(), hz.options.end(), t) != hz.options.end()) continue;
          hz.options.push_back(t);
          if (int(it->hz) == want) hz.index = int(hz.options.size()) - 1;
        }
      if (hz.index < 0) {
        hz.options.push_back(acfa::strprintf("%d HZ", want));
        hz.index = int(hz.options.size()) - 1;
      }
      rows.push_back(hz);
    }
    // The resolution the game renders at: the 16:9 picture in the window or on the screen, times this.
    Row rs;
    rs.kind = Kind::Slider;
    rs.id = kRenderScale;
    rs.label = "RENDER SCALE";
    rs.value = d.render_scale;
    rs.lo = acfa::settings::kRenderScaleMin;
    rs.hi = acfa::settings::kRenderScaleMax;
    rs.step = 5;
    {
      int cw = 0, ch = 0;
      gpu::window_client_size(&cw, &ch);
      double fit_h = std::min(double(ch), double(cw) * 9.0 / 16.0) * d.render_scale / 100.0;
      long rh = std::lround(std::clamp(fit_h, 360.0, 2880.0)), rw = std::lround(double(rh) * 16.0 / 9.0);
      rs.value_note = acfa::strprintf("%d %%", d.render_scale);
      rs.side_note = acfa::strprintf("%ld x %ld", rw, rh);
    }
    rows.push_back(rs);
    Row grade;
    grade.id = kGrade;
    grade.label = "COLOUR GRADE";
    for (const char* name : kGrades) {
      if (cfg().grade == name) grade.index = int(grade.options.size());
      grade.options.push_back(upper(name));
    }
    grade.help = "Choose the colours of the picture. OFF keeps the game's own colours";
    rows.push_back(grade);
    auto percent = [&](Id id, const char* label, int value, const std::string& note, const char* help) {
      Row& slider = rows.emplace_back();
      slider.kind = Kind::Slider;
      slider.id = id;
      slider.label = label;
      slider.value = value;
      slider.value_note = note;
      slider.hi = 100;
      slider.step = 5;
      slider.help = help;
    };
    percent(kGradeStrength, "GRADE STRENGTH", cfg().grade_strength, acfa::strprintf("%d %%", cfg().grade_strength),
            "Set how much the chosen grade changes the colours");
    int color = cfg().color_restore.load(), haze = cfg().haze.load();
    percent(kColorRestore, "GAME COLOUR", color, color == 0 ? "AS SHIPPED" : acfa::strprintf("+%d%%", color),
            "The game removes most of the colour in its last step. Put some back in missions. No preview");
    percent(kHaze, "GAME HAZE", haze, haze == 100 ? "AS SHIPPED" : acfa::strprintf("%d%%", haze),
            "Lower this to thin the haze the game adds in missions. The effect varies by map. No preview");
  } else if (page == kGamePage) {  // optional changes to the game itself ([game])
    Row af;
    af.kind = Kind::Choice;
    af.id = kArenaFixes;
    af.label = "ORDER MATCH AI FIXES";
    af.options = {"OFF", "ON"};
    af.index = settings::game().arena_ai_fixes ? 1 : 0;
    af.help = "Correct slips in some ORDER MATCH opponents' AI scripts; OFF: as on the PS3 (from the next match on)";
    rows.push_back(af);
    Row si;
    si.kind = Kind::Choice;
    si.id = kSkipIntro;
    si.label = "SKIP INTRO";
    si.options = {"OFF", "ON"};
    si.index = settings::game().skip_intro ? 1 : 0;
    si.help = "Start at the title screen: no save notice, logos or opening movie (from the next start on)";
    rows.push_back(si);
    Row& guide = rows.emplace_back();
    guide.id = kKeyGuide;
    guide.label = "KEY GUIDE";
    guide.options = {"YOUR INPUTS", "PS3 BUTTONS"};
    guide.index = settings::game().key_guide ? 0 : 1;
    guide.help = "Show the last device you used or PS3 buttons the next time each menu guide opens";
#ifndef _WIN32  // the Windows controller readers do not look at the focus
    Row pb;
    pb.kind = Kind::Choice;
    pb.id = kPadBackground;
    pb.label = "BACKGROUND CONTROLLER";
    pb.options = {"OFF", "ON"};
    pb.index = cfg().pad_background ? 1 : 0;
    pb.help = "Controllers drive the game while another window has the focus";
    rows.push_back(pb);
#endif
  } else if (page == kControllersPage && g_zones) {
    constexpr const char* labels[] = {"LEFT STICK X", "LEFT STICK Y", "RIGHT STICK X", "RIGHT STICK Y", "L2", "R2"};
    static_assert(std::size(labels) == std::size(bindings::kPadAxes));
    for (size_t i = 0; i < std::size(bindings::kPadAxes); ++i) {
      Row& r = rows.emplace_back();
      r.id = kZone;
      r.kind = Kind::Slider;
      r.control = i;
      r.label = labels[i];
      r.value = bindings::deadzone(bindings::kPadAxes[i]);
      r.value_note = std::to_string(int(r.value)) + "%";
      r.hi = 50;
      r.step = 1;
      r.help = "X is left and right. Y is up and down. Adjust with the arrow keys or D-pad. Applies to all controllers";
    }
  } else if (page == kControllersPage) {
    Row& test = rows.emplace_back();
    test.kind = Kind::Action;
    test.id = kTryTest;
    test.label = "TRY IN AC TEST";
    test.enabled = can_try_test();
    test.help = test.value_note = test.enabled ? "Start AC TEST. Choose QUIT TEST to return here" :
        game::mission_running() ? "You are in a mission" : "From the hub, SYSTEM or ACSIS";
    auto* device = g_devices.empty() ? nullptr : &g_devices[g_selected];
    Row& choice = rows.emplace_back();
    choice.id = kDevice;
    choice.label = "DEVICE";
    choice.index = g_selected;
    choice.enabled = device != nullptr;
    for (const auto& d : g_devices) {
      const char* state = d.ignored ? "LEFT ALONE (IGNORE)" : d.mapped ? "IN USE" : "NOT SET UP YET";
      choice.options.push_back(d.name + "    /    " + state);
    }
    if (!device) choice.options = {"NO CONTROLLERS CONNECTED"};
    choice.help = "Use Left and Right to choose a controller";
    Row& pictures = rows.emplace_back();
    pictures.id = kPictures;
    pictures.label = "BUTTON PICTURES";
    pictures.enabled = device && device->guid.find_first_not_of('0') != std::string::npos;
    for (auto name : keyguide::glyph_names) pictures.options.push_back(upper(std::string(name)));
    if (pictures.enabled) {
      pictures.index = int(settings::pad_glyphs(device->guid));
      pictures.options[0] += ": " + pictures.options[size_t(keyguide::pictures(device->style))];
    }
    pictures.help = "Choose how the key guide shows this controller. Pictures follow the mission layout";
    Row& setup = rows.emplace_back();
    setup.kind = Kind::Action;
    setup.id = kSetup;
    setup.label = "SET UP THIS CONTROLLER";
    setup.enabled = device && !device->ignored && g_pad_view.reading;
#ifdef _WIN32
    setup.help = setup.value_note = "Controller setup is available in the Linux build for now";
#else
    setup.help = setup.value_note = !device ? "Connect a controller to begin" :
        device->ignored ? "Remove this device from [gamepad] ignore and restart" :
        !g_pad_view.reading ? "Could not read this controller" :
        device->mapped || device->saved ? "Change one control or ask for all of them" : "Choose what each button and stick does";
#endif
    Row& forget = rows.emplace_back();
    forget.kind = Kind::Action;
    forget.id = kForget;
    forget.label = "FORGET THIS SETUP";
    forget.enabled = device && device->saved;
    forget.value_note = forget.enabled ? "Restore the original controls" : "No saved setup";
    forget.help = "Remove the saved setup for this controller model";
    Row& zones = rows.emplace_back();
    zones.kind = Kind::Action;
    zones.id = kZones;
    zones.label = "DEAD ZONES";
    zones.help = zones.value_note = "Ignore small movements of sticks and triggers on all controllers";
    Row& combo = rows.emplace_back();
    combo.id = kCombo;
    combo.label = "START + SELECT";
    combo.options = {"OPENS THIS SCREEN", "OFF"};
    combo.index = cfg().settings_combo ? 0 : 1;
    combo.help = "Press both together, or F2, to open and close this screen from a menu or a mission";
  } else if (page == kOnlinePage) {
    const Online o = settings::online();
    auto row = [&](Id id, const char* label, const char* help) -> Row& {
      Row& r = rows.emplace_back();
      r.id = id;
      r.label = label;
      r.help = help;
      return r;
    };
    auto toggle = [&](Id id, const char* label, bool on, const char* help) {
      Row& r = row(id, label, help);
      r.options = {"OFF", "ON"};
      r.index = on ? 1 : 0;
    };
    auto action = [&](Id id, const char* label, const std::string& value, const char* help) {
      Row& r = row(id, label, help);
      r.kind = Kind::Action;
      r.value_note = value;
    };
    toggle(kOnlinePlay, "ONLINE PLAY", online::active(), "Open or close the UDP port now. Turning off leaves your room");
    action(kPlayerName, "PLAYER NAME", o.player_name(),
           "Choose a name other players will see. Use up to 16 letters, digits, - or _");
    action(kPort, "PORT", std::to_string(o.port), "Set the UDP port on this computer (1024 to 65535, default 3658)");
    toggle(kLocalSearch, "LOCAL SEARCH", o.lan, "Also find rooms and answer players on the local network");
    std::string players = o.peers.empty() ? "ADD PLAYER" : o.peers.front();
    if (o.peers.size() > 1) players += acfa::strprintf("  +%zu MORE", o.peers.size() - 1);
    action(kPlayers, "PLAYERS", players, "Manage who can reach this computer and whose rooms you search for");
    action(kOnlineStatus, "ONLINE NOW", online::session_status(),
           "Changing your name, port, players or local search restarts online play and leaves your room");
    rows.back().enabled = false;
  } else {
    bindings::MouseSettings ms = bindings::mouse();
    if (page == 1) {  // the mouse as the right stick (the default) or moving the camera
      Row mm;
      mm.kind = Kind::Choice;
      mm.id = kMouseMode;
      mm.label = "MOUSE MODE";
      mm.options = {"STICK", "CAMERA"};
      mm.index = ms.mode == bindings::MouseMode::Camera ? 1 : 0;
      rows.push_back(mm);
    }
    for (int axis = 0; axis < 2 && page == 1; ++axis) {
      Row s;
      s.kind = Kind::Slider;
      s.id = axis ? kSensitivityY : kSensitivityX;
      s.label = axis ? "MOUSE SENSITIVITY Y" : "MOUSE SENSITIVITY X";
      s.value = axis ? ms.sensitivity_y : ms.sensitivity_x;
      s.lo = 0.1;
      s.hi = 5.0;
      s.step = 0.05;
      s.value_note = acfa::strprintf("%.2f", s.value);
      rows.push_back(s);
    }
    for (int axis = 0; axis < 2 && page == 1; ++axis) {
      Row inv;
      inv.kind = Kind::Choice;
      inv.id = axis ? kInvertY : kInvertX;
      inv.label = axis ? "INVERT MOUSE Y" : "INVERT MOUSE X";
      inv.options = {"OFF", "ON"};
      inv.index = (axis ? ms.invert_y : ms.invert_x) ? 1 : 0;
      rows.push_back(inv);
    }
    const bool menu = page == 2;
    std::vector<size_t> order;  // the MENU KEYS page in its own order (directions, choose, back, ...)
    if (menu) {
      for (const ControlText& t : bindings::menu_controls())
        for (size_t c = 0; c < bindings::control_count(); ++c)
          if (t.control == std::string(bindings::control_name(c))) order.push_back(c);
    } else {
      for (size_t c = 0; c < bindings::control_count(); ++c) order.push_back(c);
    }
    for (size_t c : order) {
      const ControlText* t = text_for(c, menu);
      Row b;
      b.kind = Kind::Binding;
      b.id = kBind;
      b.control = c;
      b.menu = menu;
      b.label = t ? t->action : upper(bindings::control_name(c));
      b.tag = t ? t->pad : "";
      // In missions the keys press the action's button of the game's control type (bindings.h).
      if (!menu) {
        std::string live = bindings::mission_button(c);
        if (!live.empty()) b.tag = live;
      }
      std::vector<u32> codes = bindings::get(c, menu ? bindings::Layer::Menu : bindings::Layer::Game);
      for (size_t i = 0; i < 2 && i < codes.size(); ++i) b.slots[i] = key_label(codes[i]);
      if (codes.size() > 2) b.slots[1] += acfa::strprintf("  +%zu", codes.size() - 2);
      rows.push_back(b);
    }
  }
  Row btn;
  btn.kind = Kind::Buttons;
  btn.id = kButtons;
  rows.push_back(btn);
  return rows;
}

// ---------------------------------------------------------------------------------------------
// Layout: a 1280x720 canvas scaled uniformly to the window (as the game's own screens are).
constexpr float kW = 1280, kH = 720;
constexpr float kListTop = 128, kRowH = 37, kPitch = 46, kListBottom = 580;
constexpr float kControllerPitch = 35, kControllerRowH = 32;  // seven rows end at 370, above LIVE INPUT
constexpr float kRowL = 76, kRowR = 1204;
constexpr float kButtonsY = 590;
constexpr int kVisibleRows = int((kListBottom - kListTop + kPitch - kRowH) / kPitch);  // 10
constexpr float kSlotX[2] = {600, 905}, kSlotW = 290, kBindDivider = 466;  // binding rows: wider caption column
constexpr float kArrowL = 472, kBarL = 505;
// The grade preview extends down beside the game sliders, but only the grade rows show it.
bool grade_row(Id id) { return id == kGrade || id == kGradeStrength; }
bool beside_preview(Id id) { return grade_row(id) || id == kColorRestore || id == kHaze; }
constexpr float kGradeRowR = 838;
float arrow_right(Id id) { return beside_preview(id) ? kGradeRowR - 30 : 1054; }
float bar_right(Id id) { return arrow_right(id) - 31; }
constexpr float kTabY = 34, kTabH = 30;
constexpr float kTabX[kPageCount] = {364, 474, 690, 828, 918, 1028}, kTabW[kPageCount] = {102, 208, 130, 82, 102, 176};
constexpr float kButtonX[2] = {76, 287}, kButtonW = 199;

struct Canvas {
  float scale = 1, ox = 0, oy = 0;
};
Canvas canvas_for(int w, int h) {
  Canvas c;
  c.scale = std::min(float(w) / kW, float(h) / kH);
  c.ox = std::floor((float(w) - kW * c.scale) / 2);
  c.oy = std::floor((float(h) - kH * c.scale) / 2);
  return c;
}

// System dialogs on the same canvas: a framed panel over the dimmed game, its heading and rule,
// then the list (rows, the highlighted row's details), the question's or message's text, or the
// text entry (prompt, typed text, on-screen keyboard, help); buttons at the bottom right.
struct Box {
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  bool has(float x, float y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
};

constexpr int kSetupRows = pads::Setup::count / 2;
constexpr int kView = pads::Setup::count, kSave = kView + 1, kAskAll = kSave + 1, kCancel = kAskAll + 1;
Box setup_box(int i) {
  if (i == kView) return {kRowL, kButtonsY, 472, kButtonsY + kRowH};
  if (i == kSave) return {484, kButtonsY, 634, kButtonsY + kRowH};
  if (i == kAskAll) return {646, kButtonsY, 1042, kButtonsY + kRowH};
  if (i == kCancel) return {1054, kButtonsY, kRowR, kButtonsY + kRowH};
  float x = kRowL + (i / kSetupRows) * 574, y = kListTop + (i % kSetupRows) * 25;
  return {x, y, x + 554, y + 25};
}

struct DialogLayout {
  Box panel, heading, text, edit, detail, help;
  float rule_y = 0;
  std::vector<Box> rows;  // the rows shown: row scroll + i
  std::vector<Box> keys;
  Box buttons[2];
  int buttons_n = 0;
};
constexpr float kDlgRowPitch = 44, kDlgRowH = 37, kDlgKeyPitch = 46, kDlgKeyH = 40, kDlgButtonW = 160;
DialogLayout dialog_layout(const DialogView& v) {
  DialogLayout L;
  bool tall = v.kind == DialogView::List || v.kind == DialogView::Text;
  L.panel = tall ? Box{190, 96, 1090, 664} : Box{290, 220, 990, 500};
  float x0 = L.panel.x0 + 36, x1 = L.panel.x1 - 36;
  L.heading = {x0, L.panel.y0 + 16, x1, L.panel.y0 + 56};
  L.rule_y = L.panel.y0 + 64;
  float by0 = L.panel.y1 - 58, by1 = by0 + kDlgRowH;
  if (v.kind == DialogView::Message) {
    L.buttons_n = 1;
    L.buttons[0] = {x1 - kDlgButtonW, by0, x1, by1};
  } else {
    L.buttons_n = 2;
    L.buttons[0] = {x1 - 2 * kDlgButtonW - 10, by0, x1 - kDlgButtonW - 10, by1};
    L.buttons[1] = {x1 - kDlgButtonW, by0, x1, by1};
  }
  switch (v.kind) {
    case DialogView::List: {
      float top = L.rule_y + 16;
      int n = std::min(kDialogListRows, int(v.rows.size()) - v.scroll);
      for (int i = 0; i < n; ++i) L.rows.push_back({x0, top + float(i) * kDlgRowPitch, x1 - 26, top + float(i) * kDlgRowPitch + kDlgRowH});
      L.detail = {x0 + 14, top + kDialogListRows * kDlgRowPitch + 4, x1, by0 - 8};
      break;
    }
    case DialogView::Question:
    case DialogView::Message: L.text = {x0, L.rule_y + 16, x1, by0 - 10}; break;
    case DialogView::Text: {
      L.text = {x0, L.rule_y + 12, x1, L.rule_y + 76};
      L.edit = {x0, L.rule_y + 84, x1, L.rule_y + 126};
      int n = int(v.keys.size()), cols = kDialogKeyCols, rows = (n + cols - 1) / cols;
      float kw = (x1 - x0) / float(cols), ky = L.rule_y + 140;
      for (int i = 0; i < n; ++i) {
        float kx = x0 + float(i % cols) * kw, y = ky + float(i / cols) * kDlgKeyPitch;
        L.keys.push_back({kx + 2, y, kx + kw - 2, y + kDlgKeyH});
      }
      L.help = {x0, ky + float(rows) * kDlgKeyPitch + 6, x1, by0 - 6};
      break;
    }
  }
  return L;
}

int list_rows() { return int(g_rows.size()) - 1; }  // without the buttons row

void clamp_scroll() {
  int n = list_rows();
  if (g_focus < n) {
    if (g_focus < g_scroll) g_scroll = g_focus;
    if (g_focus >= g_scroll + kVisibleRows) g_scroll = g_focus - kVisibleRows + 1;
  }
  g_scroll = std::clamp(g_scroll, 0, std::max(0, n - kVisibleRows));
}

void rebuild() {
  g_rows = build_rows(g_page);
  g_focus = std::clamp(g_focus, 0, int(g_rows.size()) - 1);
  clamp_scroll();
}

void toast(const std::string& s) {
  g_toast = s;
  g_toast_until = Clock::now() + std::chrono::seconds(3);
}

void scan_controllers() {
  g_scan_at = Clock::now() + std::chrono::milliseconds(500);
  auto devices = pads::controllers();
  u32 id = g_devices.empty() ? 0 : g_devices[g_selected].id;
  if (devices == g_devices) {
#ifndef _WIN32
    if (devices.empty() || g_pad_view.reading) return;
#else
    return;
#endif
  }
  g_devices = std::move(devices);
  auto it = std::find_if(g_devices.begin(), g_devices.end(), [id](const auto& d) { return d.id == id; });
  if (it == g_devices.end() || !g_pad_view.reading) {
    if (g_pad_view.setup) toast("CONTROLLER DISCONNECTED. SETUP CANCELLED");
    select_device(it == g_devices.end() ? 0 : int(it - g_devices.begin()));
  } else {
    g_selected = int(it - g_devices.begin());
  }
  rebuild();
}

void finish_setup(bool save) {
  if (save) {
    if (!g_pad_view.setup->has_answers()) {
      toast("CHOOSE AT LEAST ONE CONTROL");
      return;
    }
    const auto& d = g_devices[g_selected];
#ifndef _WIN32
    if (!pads::apply_mapping(d.id, *g_pad_view.setup, d.name)) {
#else
    if (!pads::apply_mapping(d.id, g_pad_view.setup->mapping(d.guid, d.name))) {
#endif
      toast("COULD NOT SAVE CONTROLLER SETUP");
      return;
    }
    toast("CONTROLLER SETUP SAVED");
  } else {
    g_toast.clear();
  }
  g_pad_view.setup.reset();
  g_scan_at = {};
  g_slot = 0;
}

void close_locked(bool try_test = false);

void controller_action(Id id) {
  if (id == kTryTest) {
    if (can_try_test()) close_locked(true);
    else rebuild();
    return;
  }
  if (id == kZones) {
    g_zones = true;
    g_focus = 0;
    rebuild();
    return;
  }
  const auto& d = g_devices[g_selected];
  if (id == kForget) {
    g_forget_id = d.id;
    g_edit = std::async(std::launch::async, [name = d.name] {
      return sysdlg::confirm("Forget the setup for " + name + " and restore the original controls for this model?");
    });
  }
#ifndef _WIN32
  else if (pads::raw_state(g_pad_view.raw)) {
    g_toast.clear();
    g_pad_view.setup.emplace(g_pad_view.raw, d.guid, pads::current_mapping(d.id), pads::current_menu(d.id));
    g_pad_view.selection = 0;
  }
#endif
}

void setup_key(u32 vk) {
  auto& v = g_pad_view;
  auto& setup = *v.setup;
  int& i = v.selection;
  if (vk == VK_ESCAPE) {
    if (setup.editing()) setup.cancel_edit();
    else finish_setup(false);
  } else if (!setup.done()) {
    if (vk == VK_BACK) setup.back(v.raw);
    if (vk == VK_SPACE) setup.skip(v.raw);
  } else if (vk == 'M' || (vk == VK_RETURN && i == kView)) {
    g_toast.clear();
    setup.toggle_view();
  } else if (vk == VK_RETURN) {
    g_toast.clear();
    if (i == kAskAll) {
      if (setup.in_menus()) setup.clear_menu();
      else {
        setup.ask_all(v.raw);
        i = 0;
      }
    } else if (i >= kSave) finish_setup(i == kSave);
    else setup.edit(i, v.raw);
  } else if (i < kView && (vk == VK_DELETE || vk == VK_BACK)) {
    setup.clear(i);
    toast(std::string(setup.label(i)) + (setup.in_menus() ? " SAME AS IN A MISSION" : " CLEARED"));
  } else if (vk == VK_LEFT || vk == VK_RIGHT) {
    if (i >= kView) i = std::clamp(i + (vk == VK_LEFT ? -1 : 1), kView, kCancel);
    else i = i % kSetupRows + (vk == VK_LEFT ? 0 : kSetupRows);
  } else if (vk == VK_UP || vk == VK_DOWN) {
    int row = vk == VK_UP ? kSetupRows - 1 : 0;
    if (i >= kView) i = row + (i >= kAskAll ? kSetupRows : 0);
    else if (i % kSetupRows == (vk == VK_UP ? 0 : kSetupRows - 1)) i = i < kSetupRows ? kView : kCancel;
    else i += vk == VK_UP ? -1 : 1;
  }
}

// The dialog keyboard supplies printable ASCII.
std::optional<Online> edit_online(Id id, Online o) {
  if (id == kOnlinePlay) {
    if (!sysdlg::confirm(acfa::strprintf(
            "Turn on online play? This opens UDP port %d on this computer now. "
            "It exchanges game data only with the players listed here and, if LOCAL SEARCH is on, "
            "with computers on your local network. It contacts no server.", o.port)))
      return {};
    o.enabled = o.confirmed = true;
    return o;
  }

  std::u16string input;
  constexpr const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  if (id == kPlayerName) {
    std::string name = o.player_name();
    if (!sysdlg::text_input("Enter a player name (1 to 16 letters, digits, - or _).",
                            std::u16string(name.begin(), name.end()), 16, &input)) return {};
    o.name.assign(input.begin(), input.end());
    if (o.name.empty() || o.name.find_first_not_of(chars) != std::string::npos) {
      sysdlg::message("Use 1 to 16 letters, digits, - or _ for your player name.");
      return {};
    }
  } else if (id == kPort) {
    std::string port = std::to_string(o.port);
    // Keep a sixth digit so an oversized port cannot be silently cut to a valid one.
    if (!sysdlg::text_input("Enter a UDP port from 1024 to 65535.", std::u16string(port.begin(), port.end()), 6, &input)) return {};
    o.port = acfa::settings::online_port(std::string(input.begin(), input.end()));
    if (!o.port) {
      sysdlg::message("The port must be a number from 1024 to 65535.");
      return {};
    }
  } else if (id == kPlayers) {
    if (!o.peers.empty()) {
      std::vector<sysdlg::ListItem> items = {{"ADD PLAYER", "", "Enter another player's address."}};
      for (const auto& p : o.peers) items.push_back({p, "", "Remove " + p + " from the list."});
      int pick = sysdlg::choose("PLAYERS", items, 0);
      if (pick < 0) return {};
      if (pick > 0) {
        o.peers.erase(o.peers.begin() + (pick - 1));
        return o;
      }
    }
    if (!sysdlg::text_input("Enter a player's address or computer name. Add the port if different, as in 192.168.1.2:3659.",
                            {}, 64, &input)) return {};
    std::string address(input.begin(), input.end());
    size_t colon = address.find(':');
    std::string host = address.substr(0, colon);
    if (host.empty() || host.front() == '.' || host.find("..") != std::string::npos ||
        host.find_first_not_of(std::string(chars) + ".") != std::string::npos ||
        (colon != std::string::npos && !acfa::settings::online_port(address.substr(colon + 1)))) {
      sysdlg::message("Enter one address or computer name, with an optional port from 1024 to 65535.");
      return {};
    }
    if (std::find(o.peers.begin(), o.peers.end(), address) != o.peers.end()) {
      sysdlg::message("This player is already listed.");
      return {};
    }
    o.peers.push_back(address);
  }
  return o;
}

// ---------------------------------------------------------------------------------------------
// Actions (window thread, g_mu held).
// Keep the helper wait and address lookup off the window thread, just like the dialogs.
void change_online(Online o, std::optional<Id> edit = {}) {
  g_edit = std::async(std::launch::async, [o = std::move(o), edit]() mutable {
    if (edit) {
      auto result = edit_online(*edit, o);
      if (!result) return true;
      o = std::move(*result);
    }
    const Online old = settings::online();
    if (online::active() && o.enabled && old.port == o.port && old.name == o.name &&
        old.peers == o.peers && old.lan == o.lan) return true;
    if (!o.enabled) online::set_online(false);
    if (!settings::set_online(o)) return false;
    if (!o.enabled) return true;
    if (online::active()) online::set_online(false);
    if (online::set_online(true)) return true;
    o.enabled = false;
    return settings::set_online(o);
  });
}

void apply_choice(Row& r, int index) {
  if (!r.enabled || r.options.empty()) return;
  index = std::clamp(index, 0, int(r.options.size()) - 1);
  if (index == r.index) return;
  switch (r.id) {
    case kDevice:
      select_device(index);
      break;
    case kPictures:
      if (!settings::set_pad_glyphs(g_devices[g_selected].guid, keyguide::Glyphs(index)))
        toast("COULD NOT SAVE BUTTON PICTURES");
      break;
    case kFps: {
      const auto& choices = acfa::settings::fps_choices();
      if (index < int(choices.size())) settings::set_fps(choices[size_t(index)].fps);
      break;
    }
    case kGrade:
      settings::set_grade(kGrades[index]);
      break;
    case kMode:  // applied once the choice rests (g_pending)
      g_pending.mode = true;
      g_pending.m = index == 1   ? acfa::settings::Mode::Borderless
                    : index == 2 ? acfa::settings::Mode::Fullscreen
                                 : acfa::settings::Mode::Windowed;
      g_pending.at = after(Clock::now(), kDisplaySettle);
      break;
    case kFsResolution: {  // keeps the refresh rate when the new resolution has it, else its highest; applied once it rests
      int w = 0, h = 0;
      if (std::sscanf(r.options[size_t(index)].c_str(), "%d x %d", &w, &h) != 2) break;
      int keep = display_shown().fs_hz, best = 0;
      bool has_keep = false;
      for (const auto& md : gpu::display::modes())
        if (int(md.w) == w && int(md.h) == h) {
          best = std::max(best, int(md.hz));
          has_keep |= int(md.hz) == keep;
        }
      g_pending.fs = true;
      g_pending.w = w;
      g_pending.h = h;
      g_pending.hz = has_keep ? keep : best;
      g_pending.at = after(Clock::now(), kDisplaySettle);
      break;
    }
    case kFsRefresh: {
      acfa::settings::Display d = display_shown();
      int mw = 0, mh = 0, hz = 0;
      gpu::window_monitor_size(&mw, &mh);
      if (std::sscanf(r.options[size_t(index)].c_str(), "%d", &hz) == 1) {
        g_pending.fs = true;
        g_pending.w = d.fs_width ? d.fs_width : mw;
        g_pending.h = d.fs_width ? d.fs_height : mh;
        g_pending.hz = hz;
        g_pending.at = after(Clock::now(), kDisplaySettle);
      }
      break;
    }
    case kMonitor: {
      std::vector<gpu::Monitor> monitors = gpu::window_monitors();
      if (size_t(index) < monitors.size()) settings::set_monitor(monitors[size_t(index)].primary ? "" : monitors[size_t(index)].device);
      break;
    }
    case kWindow: {
      int w = 0, h = 0;
      if (std::sscanf(r.options[size_t(index)].c_str(), "%d x %d", &w, &h) == 2) settings::set_window_size(w, h);
      break;
    }
    case kMouseMode: {
      bindings::MouseSettings m = bindings::mouse();
      m.mode = index == 1 ? bindings::MouseMode::Camera : bindings::MouseMode::Stick;
      bindings::set_mouse(m);
      settings::save_bindings();
      break;
    }
    case kInvertX:
    case kInvertY: {
      bindings::MouseSettings m = bindings::mouse();
      (r.id == kInvertX ? m.invert_x : m.invert_y) = index == 1;
      bindings::set_mouse(m);
      settings::save_bindings();
      break;
    }
    case kArenaFixes:
    case kSkipIntro:
    case kKeyGuide: {
      acfa::settings::Game g = settings::game();
      if (r.id == kKeyGuide) g.key_guide = index == 0;
      else if (r.id == kSkipIntro) g.skip_intro = index == 1;
      else g.arena_ai_fixes = index == 1;
      settings::set_game(g);
      break;
    }
    case kPadBackground:
      settings::set_pad_background(index == 1);
      break;
    case kCombo:
      settings::set_settings_combo(index == 0);
      break;
    case kOnlinePlay:
    case kLocalSearch: {
      Online o = settings::online();
      o.enabled = online::active();
      if (r.id == kOnlinePlay && index == 1 && !o.confirmed) {
        change_online(o, r.id);
        return;
      }
      (r.id == kOnlinePlay ? o.enabled : o.lan) = index == 1;
      change_online(o);
      return;
    }
    default:
      break;
  }
  rebuild();
}

void apply_slider(Row& r, double v) {
  v = std::clamp(std::round(v / r.step) * r.step, r.lo, r.hi);
  if (std::fabs(v - r.value) < 1e-9) return;
  if (r.id == kSensitivityX || r.id == kSensitivityY) {
    bindings::MouseSettings m = bindings::mouse();
    (r.id == kSensitivityX ? m.sensitivity_x : m.sensitivity_y) = v;
    bindings::set_mouse(m);
    settings::save_bindings();
  } else if (r.id == kRenderScale) {
    settings::set_render_scale(int(std::lround(v)));
  } else if (r.id == kGradeStrength) {
    settings::set_grade_strength(int(v));
  } else if (r.id == kColorRestore) {
    settings::set_color_restore(int(v));
  } else if (r.id == kHaze) {
    settings::set_haze(int(v));
  } else if (r.id == kZone) {
    if (!settings::set_deadzone(r.control, int(v))) toast("COULD NOT SAVE DEAD ZONE");
  }
  rebuild();
}

void slide_to(Row& r, float x) {
  apply_slider(r, r.lo + (r.hi - r.lo) * std::clamp((x - kBarL) / (bar_right(r.id) - kBarL), 0.0f, 1.0f));
}

void set_binding(size_t control, int slot, u32 code, bool menu) {
  const bindings::Layer layer = menu ? bindings::Layer::Menu : bindings::Layer::Game;
  std::vector<u32> codes = bindings::get(control, layer);
  if (code) {
    // An input drives one control of its layer: taken from any other control there first.
    for (size_t c = 0; c < bindings::control_count(); ++c) {
      if (c == control) continue;
      std::vector<u32> other = bindings::get(c, layer);
      auto it = std::find(other.begin(), other.end(), code);
      if (it == other.end()) continue;
      other.erase(it);
      bindings::set(c, other, layer);
      const ControlText* t = text_for(c, menu);
      toast(key_label(code) + " MOVED FROM " + (t ? t->action : upper(bindings::control_name(c))));
    }
    codes.erase(std::remove(codes.begin(), codes.end(), code), codes.end());
    if (size_t(slot) < codes.size()) codes[size_t(slot)] = code;
    else codes.push_back(code);
  } else if (size_t(slot) < codes.size()) {
    codes.erase(codes.begin() + slot);
  }
  bindings::set(control, codes, layer);
  settings::save_bindings();
  rebuild();
}

void defaults() {
  auto now = Clock::now();
  if (now >= g_default_armed_until) {
    g_default_armed_until = now + std::chrono::seconds(3);
    toast("PRESS AGAIN TO RESET");
    return;
  }
  g_default_armed_until = {};
  g_toast.clear();
  if (g_page == 0) {
    g_pending = {};
    settings::set_fps(60);
    settings::set_mode(acfa::settings::Mode::Windowed);
    settings::set_fullscreen_mode(0, 0, 0);
    settings::set_window_size(1280, 720);
    settings::set_render_scale(100);
    settings::set_grade("off");
    settings::set_grade_strength(100);
    settings::set_color_restore(0);
    settings::set_haze(100);
  } else if (g_page == 1) {
    bindings::reset_defaults(bindings::Layer::Game);
    bindings::set_mouse(bindings::MouseSettings{});
    settings::save_bindings();
  } else if (g_page == kGamePage) {
    settings::set_game(acfa::settings::Game{});
  } else if (g_page == kOnlinePage) {
    Online o = settings::online();
    Online reset;
    reset.confirmed = o.confirmed;
    reset.bind = o.bind;
    change_online(reset);
    return;
  } else {
    bindings::reset_defaults(bindings::Layer::Menu);
    settings::save_bindings();
  }
  rebuild();
}

void update_client_size();

void open_locked(Behind behind) {
  g_behind = behind;
  if (behind != Behind::Install) g_page = kControllersPage;
  // However the screen opens, a button still down from before must be let go before it counts:
  // the press that chose PC SETTINGS in the SYSTEM menu, held a moment longer, started the
  // selected row (TRY IN AC TEST, after a trip) the instant the screen opened.
  g_open_buttons = 0xffff;
  update_client_size();
  g_state = State::Open;
  g_pending = {};
  g_capturing = false;
  g_drag_slider = false;
  g_toast.clear();
  g_focus = 0;
  g_slot = 0;
  g_scroll = 0;
  rebuild();
  g_restore_capture = gpu::window_mouse_captured();
  if (g_restore_capture) gpu::window_set_mouse_capture(false);  // the cursor works on the screen
  LOG_I("ui", "PC SETTINGS opened");
}

void close_locked(bool try_test) {
  if (g_state != State::Open) return;
  leave_controllers();
  apply_pending_display();  // a display choice not applied yet
  g_capturing = false;
  for (auto& s : g_suppress) s = g_pad_held;  // the closing press stays with the screen
  if (try_test) game::request_ac_test(g_behind == Behind::Install);
  if (g_behind == Behind::Menu) {
    g_state = State::Closed;
    gpu::window_refresh_cursor();
  } else {
    auto from = after(Clock::now(), 0.05);
    if (g_behind == Behind::Install) from = std::max(from, after(g_task_started, kQuestionReady));
    g_cancel_from = ticks(from);
    g_cancel_to = ticks(after(from, kPressTime));
    g_closed_at = ticks(after(from, kPressTime + kAfterPress));
    g_state = State::Closing;
  }
  if (g_restore_capture) gpu::window_set_mouse_capture(true);
  LOG_I("ui", "PC SETTINGS closed");
}

void back_or_close() {
  if (!g_zones) return close_locked();
  g_zones = false;
  g_drag_slider = false;
  rebuild();
  g_focus = int(std::ranges::find(g_rows, kZones, &Row::id) - g_rows.begin());
}

void activate() {
  if (g_edit.valid() || g_focus < 0 || g_focus >= int(g_rows.size())) return;
  Row& r = g_rows[size_t(g_focus)];
  switch (r.kind) {
    case Kind::Choice:
      apply_choice(r, r.index + 1 < int(r.options.size()) ? r.index + 1 : 0);
      break;
    case Kind::Action:
      if (r.enabled && g_page == kControllersPage) controller_action(r.id);
      else if (r.enabled) {
        Online o = settings::online();
        o.enabled = online::active();
        change_online(o, r.id);
      }
      break;
    case Kind::Slider:
      break;
    case Kind::Binding:
      g_capturing = true;
      break;
    case Kind::Buttons:
      if (g_slot == 0 && g_page != kControllersPage) defaults();
      else back_or_close();
      break;
  }
}

void move_focus(int d) {
  int n = int(g_rows.size());
  g_focus = std::clamp(g_focus + d, 0, n - 1);
  if (g_rows[size_t(g_focus)].kind == Kind::Buttons) g_slot = g_page == kControllersPage ? 1 : std::clamp(g_slot, 0, 1);
  clamp_scroll();
}

void horizontal(int d) {
  Row& r = g_rows[size_t(g_focus)];
  switch (r.kind) {
    case Kind::Choice:
      apply_choice(r, r.index + d);
      break;
    case Kind::Action:
      break;
    case Kind::Slider:
      if (r.id == kGradeStrength || r.id == kColorRestore || r.id == kHaze) {
        // A file or command line value can be between ticks. Move to the next one in this direction.
        double tick = r.value / r.step;
        apply_slider(r, (d > 0 ? std::floor(tick) + 1 : std::ceil(tick) - 1) * r.step);
      } else {
        apply_slider(r, r.value + d * r.step);
      }
      break;
    case Kind::Binding:
    case Kind::Buttons:
      g_slot = g_page == kControllersPage ? 1 : std::clamp(g_slot + d, 0, 1);
      break;
  }
}

void set_page(int p) {
  p = (p + kPageCount) % kPageCount;
  if (p == g_page) return;
  leave_controllers();
  g_page = p;
  g_focus = 0;
  g_slot = 0;
  g_scroll = 0;
  g_capturing = false;
  rebuild();
}

void clear_slot() {
  Row& r = g_rows[size_t(g_focus)];
  if (r.kind != Kind::Binding) return;
  set_binding(r.control, g_slot, 0, r.menu);
}

void capture_input(u32 code) {
  g_capturing = false;
  Row& r = g_rows[size_t(g_focus)];
  if (r.kind != Kind::Binding) return;
  if (!bindings::bindable(code)) {
    toast(key_label(code) + " CANNOT BE BOUND");
    return;
  }
  set_binding(r.control, g_slot, code, r.menu);
}

// ---------------------------------------------------------------------------------------------
// Hit testing in canvas coordinates.
struct Hit {
  enum What { None, Tab, Row, Slot, ArrowL, ArrowR, Bar, Button } what = None;
  int index = 0, slot = 0;
  float x = 0;
};
Hit hit_test(int px, int py) {
  Canvas c = canvas_for(g_client_w, g_client_h);
  float x = (float(px) - c.ox) / c.scale, y = (float(py) - c.oy) / c.scale;
  Hit h;
  h.x = x;
  if (g_pad_view.setup) {
    if (g_pad_view.setup->done())
      for (int i = 0; i <= kCancel; ++i)
        if (setup_box(i).has(x, y)) return {i < kView ? Hit::Row : Hit::Button, i};
    return h;
  }
  for (int t = 0; t < kPageCount; ++t)
    if (x >= kTabX[t] && x < kTabX[t] + kTabW[t] && y >= kTabY && y < kTabY + kTabH) {
      h.what = Hit::Tab;
      h.index = t;
      return h;
    }
  if (y >= kButtonsY && y < kButtonsY + kRowH)
    for (int b = g_page == kControllersPage ? 1 : 0; b < 2; ++b)
      if (x >= kButtonX[b] && x < kButtonX[b] + kButtonW) {
        h.what = Hit::Button;
        h.index = int(g_rows.size()) - 1;
        h.slot = b;
        return h;
      }
  if (x < kRowL || x >= kRowR || y < kListTop) return h;
  float pitch = g_page == kControllersPage ? kControllerPitch : kPitch;
  int vis = int((y - kListTop) / pitch);
  if (vis >= kVisibleRows || y - kListTop - vis * pitch >= (g_page == kControllersPage ? kControllerRowH : kRowH)) return h;
  int i = g_scroll + vis;
  if (i >= list_rows()) return h;
  h.index = i;
  const Row& r = g_rows[size_t(i)];
  if (beside_preview(r.id) && x >= kGradeRowR) return h;
  h.what = Hit::Row;
  if (r.kind == Kind::Action) return h;
  if (r.kind == Kind::Binding) {
    for (int s = 0; s < 2; ++s)
      if (x >= kSlotX[s] && x < kSlotX[s] + kSlotW) {
        h.what = Hit::Slot;
        h.slot = s;
      }
  } else if (x >= kArrowL - 18 && x < kArrowL + 18) {
    h.what = Hit::ArrowL;
  } else if (x >= arrow_right(r.id) - 18 && x < arrow_right(r.id) + 18) {
    h.what = Hit::ArrowR;
  } else if (r.kind == Kind::Slider && x >= kBarL && x < bar_right(r.id)) {
    h.what = Hit::Bar;
  }
  return h;
}

void update_client_size() {
  int w = 0, h = 0;
  gpu::window_client_size(&w, &h);
  if (w > 0 && h > 0) {
    g_client_w = w;
    g_client_h = h;
  }
}

// ---------------------------------------------------------------------------------------------
// Controllers (navigation while open; every connected one: gamepads.h).
u16 g_pad_prev = 0;
int g_stick_prev = 0;  // bit 0 up, 1 down, 2 left, 3 right (left stick past the threshold)
Clock::time_point g_repeat_at;
int g_repeat_dir = 0;

}  // namespace

// ---------------------------------------------------------------------------------------------
bool is_open() { return g_state.load(std::memory_order_relaxed) != State::Closed; }

bool screen_up(bool* settings_open) {
  State state = g_state.load(std::memory_order_relaxed);
  if (settings_open) *settings_open = state == State::Open;
  return state != State::Closed || sysdlg::shown();
}

DialogHit dialog_hit(const DialogView& v, int px, int py) {
  int w = 0, h = 0;
  gpu::window_client_size(&w, &h);
  if (w <= 0 || h <= 0) return {};
  Canvas c = canvas_for(w, h);
  float x = (float(px) - c.ox) / c.scale, y = (float(py) - c.oy) / c.scale;
  DialogLayout L = dialog_layout(v);
  for (size_t i = 0; i < L.rows.size(); ++i)
    if (L.rows[i].has(x, y)) return {DialogHit::Row, v.scroll + int(i)};
  for (int b = 0; b < L.buttons_n; ++b)
    if (L.buttons[b].has(x, y)) return {DialogHit::Button, b};
  for (size_t i = 0; i < L.keys.size(); ++i)
    if (L.keys[i].has(x, y)) return {DialogHit::Key, int(i)};
  return {};
}

void open_from_menu() {
  g_task_started = Clock::now();
  g_open_request = true;  // opened on the window thread (tick)
}

bool shortcut_allowed() {
  if (online::in_room() || sysdlg::active() || g_start_to) return false;
  if (g_state == State::Closed) return true;
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  return g_state == State::Open && !g_capturing && !g_edit.valid() && (!g_pad_view.setup || g_pad_view.setup->done());
}

void request_settings() {
  if (!shortcut_allowed()) return;
  if (g_state == State::Open) g_shortcut = Request::Close;
  else if (game::input_context() != game::InputContext::Screen) g_shortcut = Request::Open;
}

void return_from_ac_test() { g_shortcut = Request::TestReturn; }

void request_pad_back() {
  if (g_state == State::Open) g_shortcut = Request::Back;
}

void decline_install() {
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  if (g_state != State::Closed) return;
  g_task_started = Clock::now();
  auto from = after(g_task_started, kQuestionReady);
  g_cancel_from = ticks(from);
  g_cancel_to = ticks(after(from, kPressTime));
  g_closed_at = ticks(after(from, kPressTime + kAfterPress));
  g_state = State::Closing;  // as when the screen closes: black while the question is answered
}

void close() {
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  close_locked();
}

PadMode pad_mode() {
  State s = g_state.load();
  if (s == State::Closed) {
    s64 until = g_start_to.load();
    if (!until) return PadMode::Normal;
    return ticks(Clock::now()) < until ? PadMode::Start : PadMode::Idle;
  }
  if (s == State::Open) return PadMode::Idle;
  s64 now = ticks(Clock::now());
  return now >= g_cancel_from.load() && now < g_cancel_to.load() ? PadMode::Cancel : PadMode::Idle;
}

bool on_key(u32 vk, bool down, bool repeat) {
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  if (g_state != State::Open) return g_state != State::Closed;
  if (!down || g_edit.valid()) return true;
  if (g_page == kControllersPage && (vk == VK_PRIOR || vk == VK_NEXT)) {
    g_pad_view.bank = std::clamp(g_pad_view.bank + (vk == VK_PRIOR ? -1 : 1), 0, g_pad_view.banks() - 1);
    return true;
  }
  if (g_pad_view.setup) {
    if (!repeat || vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT) setup_key(vk);
    return true;
  }
  if (repeat && g_page == kOnlinePage && (vk == VK_LEFT || vk == VK_RIGHT)) return true;
  if (g_capturing) {
    if (repeat) return true;
    if (vk == VK_ESCAPE) g_capturing = false;
    else if (vk == VK_DELETE || vk == VK_BACK) {
      g_capturing = false;
      clear_slot();
    } else {
      capture_input(vk);
    }
    return true;
  }
#ifdef _WIN32
  bool shift = GetKeyState(VK_SHIFT) < 0;
#else
  bool shift = SDL_GetModState() & SDL_KMOD_SHIFT;
#endif
  switch (vk) {
    case VK_UP: move_focus(-1); break;
    case VK_DOWN: move_focus(1); break;
    case VK_PRIOR: move_focus(-kVisibleRows); break;
    case VK_NEXT: move_focus(kVisibleRows); break;
    case VK_HOME: move_focus(-1000); break;
    case VK_END: move_focus(1000); break;
    case VK_LEFT: horizontal(-1); break;
    case VK_RIGHT: horizontal(1); break;
    case VK_RETURN:
    case VK_SPACE:
      if (!repeat) activate();
      break;
    case VK_DELETE:
    case VK_BACK: clear_slot(); break;
    case VK_TAB: set_page(g_page + (shift ? -1 : 1)); break;
    case 'Q': set_page(g_page - 1); break;
    case 'E': set_page(g_page + 1); break;
    case VK_ESCAPE:
      if (!repeat) back_or_close();
      break;
    default: break;
  }
  return true;
}

void on_mouse_move(int x, int y) {
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  if (g_state != State::Open || g_capturing || g_edit.valid()) return;
  update_client_size();
  Hit h = hit_test(x, y);
  if (g_pad_view.setup) {
    if (h.what != Hit::None) g_pad_view.selection = h.index;
    return;
  }
  if (g_drag_slider) {
    Row& r = g_rows[size_t(g_focus)];
    if (r.kind == Kind::Slider) slide_to(r, h.x);
    return;
  }
  if (h.what == Hit::Row || h.what == Hit::Slot || h.what == Hit::ArrowL || h.what == Hit::ArrowR || h.what == Hit::Bar ||
      h.what == Hit::Button) {
    g_focus = h.index;
    if (h.what == Hit::Slot || h.what == Hit::Button) g_slot = h.slot;
  }
}

void on_mouse_button(int button, bool down, int x, int y) {
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  if (g_state != State::Open || g_edit.valid()) return;
  if (!down) {
    g_drag_slider = false;
    return;
  }
  if (g_pad_view.setup) {
    if (button == 1) setup_key(VK_ESCAPE);
    else if (button == 0 && g_pad_view.setup->done()) {
      update_client_size();
      Hit h = hit_test(x, y);
      if (h.what != Hit::None) {
        g_pad_view.selection = h.index;
        setup_key(VK_RETURN);
      }
    }
    return;
  }
  if (g_capturing) {
    capture_input(bindings::kMouse + u32(button));
    return;
  }
  if (button == 1) {  // right click: back, as Circle / Escape
    back_or_close();
    return;
  }
  if (button != 0) return;
  update_client_size();
  Hit h = hit_test(x, y);
  switch (h.what) {
    case Hit::Tab:
      set_page(h.index);
      break;
    case Hit::Button:
      g_focus = h.index;
      g_slot = h.slot;
      activate();
      break;
    case Hit::Slot:
      g_focus = h.index;
      g_slot = h.slot;
      g_capturing = true;
      break;
    case Hit::ArrowL:
    case Hit::ArrowR:
      g_focus = h.index;
      horizontal(h.what == Hit::ArrowL ? -1 : 1);
      break;
    case Hit::Bar: {
      g_focus = h.index;
      Row& r = g_rows[size_t(g_focus)];
      slide_to(r, h.x);
      g_drag_slider = true;
      break;
    }
    case Hit::Row:
      g_focus = h.index;
      if (g_rows[size_t(g_focus)].kind == Kind::Choice || g_rows[size_t(g_focus)].kind == Kind::Action) activate();
      break;
    default:
      break;
  }
}

void on_wheel(int delta) {
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  if (g_state != State::Open || g_edit.valid()) return;
  if (g_page == kControllersPage) {
    g_pad_view.bank = std::clamp(g_pad_view.bank - delta / WHEEL_DELTA, 0, g_pad_view.banks() - 1);
    return;
  }
  if (g_capturing) {
    capture_input(delta > 0 ? bindings::kWheelUp : bindings::kWheelDown);
    return;
  }
  g_scroll -= delta / WHEEL_DELTA;
  int n = list_rows();
  g_scroll = std::clamp(g_scroll, 0, std::max(0, n - kVisibleRows));
}

// The game's menu probe stops while PC SETTINGS is up. Keep the screen closed until
// the probe sees PAUSE, and hold the rest of the controller idle during the wait.
static void handle_shortcut() {
  Request request = g_shortcut.exchange(Request::None);
  if (g_open_request.exchange(false)) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    g_start_to = 0;
    if (g_state == State::Closed) open_locked(Behind::Install);
    return;
  }
  if (g_start_to) {
    auto now = Clock::now();
    if (online::in_room() || sysdlg::active() || g_state != State::Closed) {
      g_start_to = 0;
    } else if (now > g_pause_deadline) {
      g_start_to = 0;
      LOG_W("ui", "PC SETTINGS: PAUSE did not appear within one second");
    } else if (ticks(now) >= g_start_to && game::input_context() == game::InputContext::Menu) {
      std::lock_guard<std::recursive_mutex> lk(g_mu);
      open_locked(Behind::Pause);
      g_start_to = 0;
    }
    return;
  }
  if (request == Request::None || !shortcut_allowed()) return;
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  if (request == Request::TestReturn) {
    if (g_state == State::Closed && !game::mission_running() && game::ac_test_available())
      open_locked(Behind::Menu);  // CONTROLLERS, first row, no install question to answer
  } else if (request == Request::Open && g_state == State::Closed) {
    switch (game::input_context()) {
      case game::InputContext::Menu: open_locked(Behind::Menu); break;
      case game::InputContext::Gameplay: {
        auto now = Clock::now();
        g_pause_deadline = after(now, 1.0);
        g_start_to = ticks(after(now, kPressTime));
        break;
      }
      case game::InputContext::Screen: break;
    }
  } else if (g_state == State::Open) {
    if (request == Request::Close) close_locked();
    if (request == Request::Back && !g_pad_view.setup) back_or_close();
  }
}

void tick() {
  handle_shortcut();
  State st = g_state.load();
  if (st == State::Closed) return;
  if (st == State::Closing) {
    if (ticks(Clock::now()) >= g_closed_at.load()) {
      g_state = State::Closed;
      gpu::window_refresh_cursor();  // the menu's cursor rules again
    }
    return;
  }
  {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    if ((g_pending.mode || g_pending.fs) && Clock::now() >= g_pending.at) {
      apply_pending_display();
      rebuild();
    }
  }
  u16 buttons = 0;
  float lx = 0, ly = 0;
  if (!input_isolated())
    for (int p = 0; p < pads::kSlots; ++p) {
      XINPUT_STATE xs{};
      if (!pads::get(p, &xs)) continue;
      buttons |= xs.Gamepad.wButtons;
      float x = xs.Gamepad.sThumbLX / 32768.0f, y = xs.Gamepad.sThumbLY / 32768.0f;
      if (std::fabs(x) + std::fabs(y) > std::fabs(lx) + std::fabs(ly)) lx = x, ly = y;
    }
  // A remapped START or SELECT can also be a navigation button, including Back.
  g_pad_held = buttons;
  g_open_buttons &= buttons;
  buttons &= ~g_open_buttons;
  u16 pressed = u16(buttons & ~g_pad_prev);
  g_pad_prev = buttons;
  int stick = (ly > 0.55f ? 1 : 0) | (ly < -0.55f ? 2 : 0) | (lx < -0.55f ? 4 : 0) | (lx > 0.55f ? 8 : 0);
  int stick_pressed = stick & ~g_stick_prev;
  g_stick_prev = stick;
  std::lock_guard<std::recursive_mutex> lk(g_mu);
  // Moving the stick under test must not change the selected slider or its value.
  if (g_zones) stick = stick_pressed = 0;
  if (g_capturing) {  // bindings are keyboard and mouse inputs: the controller can only cancel
    if (pressed & XINPUT_GAMEPAD_B) g_capturing = false;
    return;
  }
  // Directions: D-pad or left stick, repeating while held.
  int dir = (buttons & XINPUT_GAMEPAD_DPAD_UP || stick & 1)      ? 1
            : (buttons & XINPUT_GAMEPAD_DPAD_DOWN || stick & 2)  ? 2
            : (buttons & XINPUT_GAMEPAD_DPAD_LEFT || stick & 4)  ? 3
            : (buttons & XINPUT_GAMEPAD_DPAD_RIGHT || stick & 8) ? 4
                                                                 : 0;
  bool fresh = (pressed & (XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT)) ||
               stick_pressed;
  if (g_page == kControllersPage && !g_edit.valid()) {
    if (Clock::now() >= g_scan_at) scan_controllers();
    if (g_pad_view.reading && !pads::raw_state(g_pad_view.raw)) {
      g_pad_view.reading = false;
      scan_controllers();
    }
    auto& v = g_pad_view;
    if (v.setup && !v.setup->done() && !input_isolated() && input_has_focus()) {
      v.setup->sample(v.raw, Clock::now());
      if (v.setup->done() && !v.setup->moved_from().empty()) {
        std::string message = upper(v.setup->describe(v.selection)) + " MOVED FROM ";
        for (int i : v.setup->moved_from()) {
          if (i != v.setup->moved_from().front()) message += " AND ";
          message += v.setup->label(i);
        }
        toast(message);
      }
    }
#ifndef _WIN32
    if (v.reading) v.live = pads::live_input(v.raw, v.setup ? &*v.setup : nullptr, v.uses);
#endif
    if (v.setup) {
      g_repeat_dir = dir;
      g_repeat_at = Clock::time_point::max();
      return;
    }
  }
  if (g_edit.valid()) {
    // Track held buttons, but keep the answer (including a held direction) with the dialog.
    g_repeat_dir = dir;
    g_repeat_at = Clock::time_point::max();
    if (g_edit.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
      bool ok = g_edit.get();
      if (g_forget_id) {
        if (ok) toast(pads::forget_mapping(g_forget_id) ? "CONTROLLER SETUP FORGOTTEN" : "COULD NOT FORGET SETUP");
        g_forget_id = 0;
        g_scan_at = {};
      } else if (!ok) toast("COULD NOT SAVE ONLINE SETTINGS");
      rebuild();
    }
    return;
  }
  auto now = Clock::now();
  bool fire = false;
  if (dir && (fresh || dir != g_repeat_dir)) {
    fire = true;
    g_repeat_at = now + std::chrono::milliseconds(380);
  } else if (dir && now >= g_repeat_at) {
    fire = true;
    g_repeat_at = now + std::chrono::milliseconds(90);
  }
  g_repeat_dir = dir;
  if (fire) {
    if (dir == 1) move_focus(-1);
    else if (dir == 2) move_focus(1);
    else horizontal(dir == 3 ? -1 : 1);
  }
  if (pressed & XINPUT_GAMEPAD_A) activate();
  if (g_edit.valid() || g_pad_view.setup) return;
  if (pressed & XINPUT_GAMEPAD_X) clear_slot();
  if (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) set_page(g_page - 1);
  if (pressed & XINPUT_GAMEPAD_RIGHT_SHOULDER) set_page(g_page + 1);
  // With the combo enabled, the pad reader reports a single START after the chord window.
  if ((pressed & XINPUT_GAMEPAD_B) || ((pressed & XINPUT_GAMEPAD_START) && (!cfg().settings_combo || online::in_room())))
    back_or_close();
}

u16 pad_suppressed(u32 port, u16 buttons) {
  if (port >= 4) return buttons;
  u16 s = g_suppress[port].load(std::memory_order_relaxed);
  if (!s) return buttons;
  s &= buttons;  // released buttons return to the game
  g_suppress[port].store(s, std::memory_order_relaxed);
  return u16(buttons & ~s);
}

// ---------------------------------------------------------------------------------------------
// Drawing (presenting thread): Direct2D/DirectWrite on the swap chain's back buffer (Windows), or
// Cairo/Pango into an image laid over it (Linux). Its D3D11 pipeline state is kept apart from the
// renderer's (SwapDeviceContextState).
namespace {

enum class Weight { Normal, SemiBold };
enum class Align { Leading, Trailing, Center };

struct GuideLine {
  std::vector<keyguide::Icon> icons;
  std::string description;
  bool operator==(const GuideLine&) const = default;
};
struct GuideText {
  std::vector<GuideLine> panel, strip;
  float panel_opacity = 1;
  bool operator==(const GuideText&) const = default;
};

#ifdef _WIN32
using Font = IDWriteTextFormat;
#else
struct Font {
  PangoFontDescription* desc = nullptr;
  PangoAlignment align = PANGO_ALIGN_LEFT;
  bool wrap = false, top = false;  // word wrapping, set at the top of its box (else centred)
};
#endif

struct Gfx {
  bool tried = false, ok = false;
#ifdef _WIN32
  ID2D1Factory1* factory = nullptr;
  ID2D1Device* device = nullptr;
  ID2D1DeviceContext* dc = nullptr;
  IDWriteFactory* dw = nullptr;
  ID2D1SolidColorBrush* brush = nullptr;
  ID2D1LinearGradientBrush* select = nullptr;
#else
  cairo_surface_t* image = nullptr;  // premultiplied BGRA, the window's size
  cairo_t* cr = nullptr;
  PangoLayout* layout = nullptr;
  std::optional<GuideText> cached_guide;  // contents of tex when only the guides are up
  u32 w = 0, h = 0;
  ID3D11Texture2D* tex = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  ID3D11VertexShader* vs = nullptr;
  ID3D11PixelShader* ps = nullptr;
  ID3D11BlendState* blend = nullptr;
#endif
  Font *title = nullptr, *subtitle = nullptr, *label = nullptr, *value = nullptr, *small = nullptr, *help = nullptr, *tab = nullptr,
       *button = nullptr;
  // System dialogs: heading, wrapped text, list rows, dates, on-screen keys.
  Font *dlg_title = nullptr, *body = nullptr, *notice = nullptr, *row = nullptr, *date = nullptr, *key = nullptr;
  Font *guide = nullptr, *strip = nullptr, *cap = nullptr;
  ID3DDeviceContextState* state = nullptr;
};
Gfx g_gfx;

#ifdef _WIN32
std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

Font* text_format(const char* family, float size, Weight weight, Align align) {
  IDWriteTextFormat* f = nullptr;
  if (FAILED(g_gfx.dw->CreateTextFormat(widen(family).c_str(), nullptr, weight == Weight::SemiBold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &f)))
    return nullptr;
  f->SetTextAlignment(align == Align::Leading    ? DWRITE_TEXT_ALIGNMENT_LEADING
                      : align == Align::Trailing ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                 : DWRITE_TEXT_ALIGNMENT_CENTER);
  f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  return f;
}

void wrap_at_top(Font* f) {
  f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
}

bool has_font(const wchar_t* family) {
  IDWriteFontCollection* fc = nullptr;
  if (FAILED(g_gfx.dw->GetSystemFontCollection(&fc, FALSE)) || !fc) return false;
  UINT32 index = 0;
  BOOL exists = FALSE;
  fc->FindFamilyName(family, &index, &exists);
  fc->Release();
  return exists;
}

// Direct2D on the D3D11 device, DirectWrite, and the brushes; `sans` is the system's sans font.
bool init_backend(ID3D11Device* dev, const char** sans) {
  D2D1_FACTORY_OPTIONS fo{};
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, reinterpret_cast<void**>(&g_gfx.factory))))
    return false;
  IDXGIDevice* dxgi = nullptr;
  if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi)))) return false;
  HRESULT hr = g_gfx.factory->CreateDevice(dxgi, &g_gfx.device);
  dxgi->Release();
  if (FAILED(hr) || FAILED(g_gfx.device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_gfx.dc))) return false;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&g_gfx.dw)))) return false;
  g_gfx.dc->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &g_gfx.brush);
  D2D1_GRADIENT_STOP stops[2] = {{0, D2D1::ColorF(0.27f, 0.32f, 0.37f, 1)}, {1, D2D1::ColorF(0.10f, 0.12f, 0.15f, 1)}};
  ID2D1GradientStopCollection* sc = nullptr;
  g_gfx.dc->CreateGradientStopCollection(stops, 2, &sc);
  if (sc) {
    g_gfx.dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {0, 1}), sc, &g_gfx.select);
    sc->Release();
  }
  *sans = has_font(L"Bahnschrift") ? "Bahnschrift" : "Segoe UI";
  return g_gfx.brush && g_gfx.select;
}

const char* kBackendName = "Direct2D";

void color_rgba(float r, float g, float b, float a) { g_gfx.brush->SetColor(D2D1::ColorF(r, g, b, a)); }

void reset_transform() {
  g_gfx.dc->SetTransform(D2D1::Matrix3x2F::Identity());
  g_gfx.dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
  g_gfx.dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
}

void set_canvas(const Canvas& c) { g_gfx.dc->SetTransform(D2D1::Matrix3x2F::Scale(c.scale, c.scale) * D2D1::Matrix3x2F::Translation(c.ox, c.oy)); }

void fill_rect(float x0, float y0, float x1, float y1) { g_gfx.dc->FillRectangle(D2D1::RectF(x0, y0, x1, y1), g_gfx.brush); }

void stroke_rect(float x0, float y0, float x1, float y1) { g_gfx.dc->DrawRectangle(D2D1::RectF(x0, y0, x1, y1), g_gfx.brush, 1.0f); }

void smooth_edges(bool on) {
  g_gfx.dc->SetAntialiasMode(on ? D2D1_ANTIALIAS_MODE_PER_PRIMITIVE : D2D1_ANTIALIAS_MODE_ALIASED);
}

void rounded_fill(float x0, float y0, float x1, float y1, float radius) {
  g_gfx.dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x0, y0, x1, y1), radius, radius), g_gfx.brush);
}

void segment(float x0, float y0, float x1, float y1, float weight) {
  g_gfx.dc->DrawLine({x0, y0}, {x1, y1}, g_gfx.brush, weight);
}

void text(const std::string& s, Font* f, float x0, float y0, float x1, float y1, float g) {
  color_rgba(g, g, g, 1);
  std::wstring w = widen(s);
  // A line wider than its box is set smaller until it fits (long captions and tags), not cut off.
  IDWriteTextLayout* tl = nullptr;
  if (x1 > x0 && y1 > y0 && f->GetWordWrapping() == DWRITE_WORD_WRAPPING_NO_WRAP &&
      SUCCEEDED(g_gfx.dw->CreateTextLayout(w.c_str(), UINT32(w.size()), f, x1 - x0, y1 - y0, &tl))) {
    DWRITE_TEXT_METRICS m{};
    if (SUCCEEDED(tl->GetMetrics(&m)) && m.widthIncludingTrailingWhitespace > x1 - x0)
      tl->SetFontSize(f->GetFontSize() * 0.98f * (x1 - x0) / m.widthIncludingTrailingWhitespace, {0, UINT32(w.size())});
    g_gfx.dc->DrawTextLayout({x0, y0}, tl, g_gfx.brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    tl->Release();
    return;
  }
  g_gfx.dc->DrawText(w.c_str(), UINT32(w.size()), f, D2D1::RectF(x0, y0, x1, y1), g_gfx.brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

// UTF-8 text (save titles and details carry full-width characters).
std::wstring wide(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}
void wtext(const std::wstring& w, Font* f, const Box& b, float g) {
  color_rgba(g, g, g, 1);
  g_gfx.dc->DrawText(w.c_str(), UINT32(w.size()), f, D2D1::RectF(b.x0, b.y0, b.x1, b.y1), g_gfx.brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float text_width(const std::string& s, Font* f) {
  auto w = wide(s);
  IDWriteTextLayout* layout = nullptr;
  if (FAILED(g_gfx.dw->CreateTextLayout(w.data(), UINT32(w.size()), f, 4096, 32, &layout))) return 0;
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  layout->Release();
  return std::ceil(m.widthIncludingTrailingWhitespace);
}

void guide_text(const std::string& s, Font* f, const Box& box) { wtext(wide(s), f, box, 0.8f); }

void line(float x0, float y0, float x1, float y1, float g) {
  color_rgba(g, g, g, 1);
  segment(x0, y0, x1, y1, 1);
}

void selected_fill(float x0, float y0, float x1, float y1) {
  g_gfx.select->SetStartPoint({0, y0});
  g_gfx.select->SetEndPoint({0, y1});
  g_gfx.dc->FillRectangle(D2D1::RectF(x0, y0, x1, y1), g_gfx.select);
}

// A small filled triangle pointing left, right, up or down (dx, dy: unit direction).
void triangle(float cx, float cy, float dx, float dy, float g) {
  ID2D1PathGeometry* path = nullptr;
  if (FAILED(g_gfx.factory->CreatePathGeometry(&path))) return;
  ID2D1GeometrySink* sink = nullptr;
  if (SUCCEEDED(path->Open(&sink))) {
    float px = -dy, py = dx;  // perpendicular
    sink->BeginFigure({cx - 5 * dx + 8 * px, cy - 5 * dy + 8 * py}, D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine({cx + 5 * dx, cy + 5 * dy});
    sink->AddLine({cx - 5 * dx - 8 * px, cy - 5 * dy - 8 * py});
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    sink->Release();
    color_rgba(g, g, g, 1);
    g_gfx.dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    g_gfx.dc->FillGeometry(path, g_gfx.brush);
    g_gfx.dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
  }
  path->Release();
}
#else
Font* text_format(const char* family, float size, Weight weight, Align align) {
  auto* f = new Font;
  f->desc = pango_font_description_new();
  pango_font_description_set_family(f->desc, family);
  pango_font_description_set_weight(f->desc, weight == Weight::SemiBold ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
  pango_font_description_set_absolute_size(f->desc, size * PANGO_SCALE);  // pixels, as DirectWrite's DIPs
  f->align = align == Align::Leading ? PANGO_ALIGN_LEFT : align == Align::Trailing ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_CENTER;
  return f;
}

void wrap_at_top(Font* f) { f->wrap = f->top = true; }

// The composition over the back buffer: the image as a texture, premultiplied alpha blending.
const char* kCompositeHlsl = R"(
Texture2D<float4> t0 : register(t0);
float4 vs_main(uint id : SV_VertexID) : SV_Position { return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1); }
float4 ps_main(float4 pos : SV_Position) : SV_Target { return t0.Load(int3(pos.xy, 0)); }
)";

// The compositing shaders and blend state; the image and its texture follow the window's size
// (image_for). Families are fontconfig lists: the Windows fonts where installed, else their
// metric-compatible or generic substitutes.
bool init_backend(ID3D11Device* dev, const char** sans) {
  ID3DBlob* vs = gpu::compile_hlsl(kCompositeHlsl, "vs_main", "vs_5_0");
  ID3DBlob* ps = gpu::compile_hlsl(kCompositeHlsl, "ps_main", "ps_5_0");
  if (vs) dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_gfx.vs);
  if (ps) dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_gfx.ps);
  if (vs) vs->Release();
  if (ps) ps->Release();
  D3D11_BLEND_DESC bd{};
  D3D11_RENDER_TARGET_BLEND_DESC& rt = bd.RenderTarget[0];
  rt.BlendEnable = TRUE;
  rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
  rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
  rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
  rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
  dev->CreateBlendState(&bd, &g_gfx.blend);
  *sans = "Bahnschrift, Segoe UI, sans-serif";
  return g_gfx.vs && g_gfx.ps && g_gfx.blend;
}

const char* kBackendName = "Cairo/Pango";

bool image_for(ID3D11Device* dev, u32 w, u32 h) {
  if (g_gfx.tex && g_gfx.w == w && g_gfx.h == h) return true;
  g_gfx.cached_guide.reset();
  if (g_gfx.layout) g_object_unref(g_gfx.layout);
  if (g_gfx.cr) cairo_destroy(g_gfx.cr);
  if (g_gfx.image) cairo_surface_destroy(g_gfx.image);
  if (g_gfx.srv) g_gfx.srv->Release();
  if (g_gfx.tex) g_gfx.tex->Release();
  g_gfx.layout = nullptr;
  g_gfx.cr = nullptr;
  g_gfx.srv = nullptr;
  g_gfx.tex = nullptr;
  g_gfx.image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, int(w), int(h));
  if (cairo_surface_status(g_gfx.image) != CAIRO_STATUS_SUCCESS) return false;
  g_gfx.cr = cairo_create(g_gfx.image);
  g_gfx.layout = pango_cairo_create_layout(g_gfx.cr);
  cairo_font_options_t* fo = cairo_font_options_create();
  cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);  // widths scale with the canvas
  pango_cairo_context_set_font_options(pango_layout_get_context(g_gfx.layout), fo);
  cairo_font_options_destroy(fo);
  D3D11_TEXTURE2D_DESC td{};
  td.Width = w;
  td.Height = h;
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;  // Cairo's ARGB32 in memory on little-endian machines
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  if (FAILED(dev->CreateTexture2D(&td, nullptr, &g_gfx.tex)) || FAILED(dev->CreateShaderResourceView(g_gfx.tex, nullptr, &g_gfx.srv))) return false;
  g_gfx.w = w;
  g_gfx.h = h;
  return true;
}

void upload_image(ID3D11DeviceContext* ctx) {
  cairo_surface_flush(g_gfx.image);
  ctx->UpdateSubresource(g_gfx.tex, 0, nullptr, cairo_image_surface_get_data(g_gfx.image), UINT(cairo_image_surface_get_stride(g_gfx.image)), 0);
}

void composite(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv) {
  D3D11_VIEWPORT vp{0, 0, float(g_gfx.w), float(g_gfx.h), 0, 1};
  ctx->OMSetRenderTargets(1, &rtv, nullptr);
  ctx->OMSetBlendState(g_gfx.blend, nullptr, 0xffffffff);
  ctx->RSSetViewports(1, &vp);
  ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ctx->VSSetShader(g_gfx.vs, nullptr, 0);
  ctx->PSSetShader(g_gfx.ps, nullptr, 0);
  ctx->PSSetShaderResources(0, 1, &g_gfx.srv);
  ctx->Draw(3, 0);
  ID3D11ShaderResourceView* none = nullptr;
  ctx->PSSetShaderResources(0, 1, &none);
}

void color_rgba(float r, float g, float b, float a) { cairo_set_source_rgba(g_gfx.cr, r, g, b, a); }

void reset_transform() {
  cairo_identity_matrix(g_gfx.cr);
  cairo_set_antialias(g_gfx.cr, CAIRO_ANTIALIAS_NONE);
}

void set_canvas(const Canvas& c) {
  cairo_identity_matrix(g_gfx.cr);
  cairo_translate(g_gfx.cr, c.ox, c.oy);
  cairo_scale(g_gfx.cr, c.scale, c.scale);
}

void fill_rect(float x0, float y0, float x1, float y1) {
  cairo_rectangle(g_gfx.cr, x0, y0, x1 - x0, y1 - y0);
  cairo_fill(g_gfx.cr);
}

void stroke_rect(float x0, float y0, float x1, float y1) {
  cairo_rectangle(g_gfx.cr, x0, y0, x1 - x0, y1 - y0);
  cairo_set_line_width(g_gfx.cr, 1.0);
  cairo_stroke(g_gfx.cr);
}

// UTF-8 text in its box, clipped; aligned and centred as the DirectWrite formats. `fit`: a line
// wider than its box is set smaller until it fits (long captions and tags), not cut off.
void layout_text(const std::string& s, Font* f, const Box& b, float g, bool fit) {
  cairo_t* cr = g_gfx.cr;
  PangoLayout* l = g_gfx.layout;
  float bw = b.x1 - b.x0, bh = b.y1 - b.y0;
  pango_cairo_update_layout(cr, l);
  pango_layout_set_font_description(l, f->desc);
  pango_layout_set_text(l, s.data(), int(s.size()));
  pango_layout_set_alignment(l, f->align);
  pango_layout_set_wrap(l, PANGO_WRAP_WORD);
  pango_layout_set_width(l, f->wrap ? int(bw * PANGO_SCALE) : -1);
  int tw = 0, th = 0;
  pango_layout_get_size(l, &tw, &th);
  if (fit && !f->wrap && bw > 0 && bh > 0 && tw > bw * PANGO_SCALE) {
    PangoFontDescription* d = pango_font_description_copy(f->desc);
    pango_font_description_set_absolute_size(d, pango_font_description_get_size(f->desc) * 0.98 * bw * PANGO_SCALE / tw);
    pango_layout_set_font_description(l, d);
    pango_font_description_free(d);
    pango_layout_get_size(l, &tw, &th);
  }
  float w = float(tw) / PANGO_SCALE, h = float(th) / PANGO_SCALE;
  float x = f->wrap || f->align == PANGO_ALIGN_LEFT ? b.x0 : f->align == PANGO_ALIGN_RIGHT ? b.x1 - w : b.x0 + (bw - w) / 2;
  float y = f->top ? b.y0 : b.y0 + (bh - h) / 2;
  cairo_save(cr);
  cairo_rectangle(cr, b.x0, b.y0, bw, bh);
  cairo_clip(cr);
  color_rgba(g, g, g, 1);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, l);
  cairo_restore(cr);
}

void text(const std::string& s, Font* f, float x0, float y0, float x1, float y1, float g) { layout_text(s, f, Box{x0, y0, x1, y1}, g, true); }

float text_width(const std::string& s, Font* f) {
  auto* l = g_gfx.layout;
  pango_cairo_update_layout(g_gfx.cr, l);
  pango_layout_set_font_description(l, f->desc);
  pango_layout_set_text(l, s.data(), int(s.size()));
  pango_layout_set_width(l, -1);
  int width = 0;
  pango_layout_get_size(l, &width, nullptr);
  return std::ceil(float(width) / PANGO_SCALE);
}

void guide_text(const std::string& s, Font* f, const Box& box) { layout_text(s, f, box, 0.8f, false); }

// Dialog text as on Windows: wide strings (UTF-8 converted for Pango), clipped to the box.
std::wstring wide(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())).wstring(); }
void wtext(const std::wstring& w, Font* f, const Box& b, float g) {
  std::u8string u = std::filesystem::path(w).u8string();
  layout_text(std::string(u.begin(), u.end()), f, b, g, false);
}

void smooth_edges(bool on) {
  cairo_set_antialias(g_gfx.cr, on ? CAIRO_ANTIALIAS_DEFAULT : CAIRO_ANTIALIAS_NONE);
}

void rounded_fill(float x0, float y0, float x1, float y1, float radius) {
  constexpr double quarter = 1.5707963267948966;
  auto* cr = g_gfx.cr;
  cairo_new_sub_path(cr);
  cairo_arc(cr, x1 - radius, y0 + radius, radius, -quarter, 0);
  cairo_arc(cr, x1 - radius, y1 - radius, radius, 0, quarter);
  cairo_arc(cr, x0 + radius, y1 - radius, radius, quarter, 2 * quarter);
  cairo_arc(cr, x0 + radius, y0 + radius, radius, 2 * quarter, 3 * quarter);
  cairo_fill(cr);
}

void segment(float x0, float y0, float x1, float y1, float weight) {
  cairo_move_to(g_gfx.cr, x0, y0);
  cairo_line_to(g_gfx.cr, x1, y1);
  cairo_set_line_width(g_gfx.cr, weight);
  cairo_stroke(g_gfx.cr);
}

void line(float x0, float y0, float x1, float y1, float g) {
  color_rgba(g, g, g, 1);
  segment(x0, y0, x1, y1, 1);
}

void selected_fill(float x0, float y0, float x1, float y1) {
  cairo_pattern_t* p = cairo_pattern_create_linear(0, y0, 0, y1);
  cairo_pattern_add_color_stop_rgba(p, 0, 0.27, 0.32, 0.37, 1);
  cairo_pattern_add_color_stop_rgba(p, 1, 0.10, 0.12, 0.15, 1);
  cairo_set_source(g_gfx.cr, p);
  fill_rect(x0, y0, x1, y1);
  cairo_pattern_destroy(p);
}

// A small filled triangle pointing left, right, up or down (dx, dy: unit direction).
void triangle(float cx, float cy, float dx, float dy, float g) {
  cairo_t* cr = g_gfx.cr;
  float px = -dy, py = dx;  // perpendicular
  cairo_move_to(cr, cx - 5 * dx + 8 * px, cy - 5 * dy + 8 * py);
  cairo_line_to(cr, cx + 5 * dx, cy + 5 * dy);
  cairo_line_to(cr, cx - 5 * dx - 8 * px, cy - 5 * dy - 8 * py);
  cairo_close_path(cr);
  color_rgba(g, g, g, 1);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
  cairo_fill(cr);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
}
#endif

void color(float g, float a = 1) { color_rgba(g, g, g, a); }

void frame(float x0, float y0, float x1, float y1, float outer, float inner) {
  color(outer);
  stroke_rect(x0 + 0.5f, y0 + 0.5f, x1 - 0.5f, y1 - 0.5f);
  color(inner);
  stroke_rect(x0 + 3.5f, y0 + 3.5f, x1 - 3.5f, y1 - 3.5f);
}

bool init_gfx(ID3D11Device* dev) {
  g_gfx.tried = true;
  const char* sans = nullptr;
  if (!init_backend(dev, &sans)) return false;
  ID3D11Device1* dev1 = nullptr;
  if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&dev1)))) {
    D3D_FEATURE_LEVEL fl = dev->GetFeatureLevel();
    dev1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device1), nullptr, &g_gfx.state);
    dev1->Release();
  }
  if (!g_gfx.state) return false;
  // The game's option screens use a classical serif for captions and a plain sans for values:
  // Times New Roman and Bahnschrift (Segoe UI where missing), from the system's own fonts.
#ifdef _WIN32
  const char* serif = "Times New Roman";
#else
  const char* serif = "Times New Roman, serif";
#endif
  g_gfx.title = text_format(serif, 40, Weight::Normal, Align::Trailing);
  g_gfx.subtitle = text_format(serif, 25, Weight::Normal, Align::Trailing);
  g_gfx.label = text_format(serif, 25, Weight::Normal, Align::Leading);
  g_gfx.value = text_format(sans, 20, Weight::SemiBold, Align::Center);
  g_gfx.small = text_format(sans, 14, Weight::SemiBold, Align::Trailing);
  g_gfx.help = text_format(sans, 20, Weight::Normal, Align::Leading);
  g_gfx.tab = text_format(sans, 17, Weight::SemiBold, Align::Center);
  g_gfx.button = text_format(serif, 25, Weight::Normal, Align::Center);
  g_gfx.dlg_title = text_format(serif, 34, Weight::Normal, Align::Leading);
  g_gfx.body = text_format(sans, 19, Weight::Normal, Align::Leading);
  if (g_gfx.body) wrap_at_top(g_gfx.body);
  g_gfx.notice = text_format(sans, 19, Weight::Normal, Align::Center);
  g_gfx.row = text_format(sans, 20, Weight::SemiBold, Align::Leading);
  g_gfx.date = text_format(sans, 16, Weight::Normal, Align::Trailing);
  g_gfx.key = text_format(sans, 18, Weight::SemiBold, Align::Center);
  g_gfx.guide = text_format(sans, 21, Weight::Normal, Align::Leading);
  g_gfx.strip = text_format(sans, 17, Weight::SemiBold, Align::Leading);
  g_gfx.cap = text_format(sans, 15, Weight::SemiBold, Align::Center);
  if (!g_gfx.title || !g_gfx.subtitle || !g_gfx.label || !g_gfx.value || !g_gfx.small || !g_gfx.help || !g_gfx.tab || !g_gfx.button ||
      !g_gfx.dlg_title || !g_gfx.body || !g_gfx.notice || !g_gfx.row || !g_gfx.date || !g_gfx.key ||
      !g_gfx.guide || !g_gfx.strip || !g_gfx.cap)
    return false;
  LOG_I("ui", "PC SETTINGS drawing ready (%s; fonts %s / %s)", kBackendName, serif, sans);
  return true;
}

struct Snapshot {
  std::vector<Row> rows;
  ControllerView controller;
  GradePreview* preview = nullptr;
  int page = 0, focus = 0, slot = 0, scroll = 0;
  bool capturing = false, closing = false;
  std::string toast;
};

constexpr const char* kDefaultNote = "Mission actions use REGULAR-A until you start a mission";

// Leave room for the other columns in review and for both contexts in the live line.
void shorten_list(std::string& list, size_t limit) {
  if (list.size() <= limit) return;
  size_t comma = list.find(", ");
  if (comma != std::string::npos) list.replace(comma, std::string::npos, " and more");
}

const char* short_control(bindings::PadInput input) {
  using namespace bindings;
  switch (input) {
    case kPadA: return "X";
    case kPadB: return "○";
    case kPadX: return "□";
    case kPadY: return "△";
    case kPadStart: return "ST";
    case kPadBack: return "SE";
    case kPadLB: return "L1";
    case kPadRB: return "R1";
    case kPadLT: return "L2";
    case kPadRT: return "R2";
    case kPadLS: return "L3";
    case kPadRS: return "R3";
    case kPadLeftX: return "LX";
    case kPadLeftY: return "LY";
    case kPadRightX: return "RX";
    case kPadRightY: return "RY";
    case kPadDpadUp: return "DU";
    case kPadDpadRight: return "DR";
    case kPadDpadDown: return "DD";
    case kPadDpadLeft: return "DL";
    default: return "";
  }
}

void draw_inputs(const ControllerView& v) {
  if (!v.reading || v.uses.size() != v.raw.signals()) return;
  const auto& raw = v.raw;
  float y = v.setup && !v.setup->done() ? 328 : 378;
  std::string title = "LIVE INPUT";
  if (v.banks() > 1) title += acfa::strprintf("    %d / %d    PAGE UP / DOWN", v.bank + 1, v.banks());
  text(title, g_gfx.row, 94, y, kRowR, y + 28, 0.8f);
  if (!v.live.name.empty()) {
    std::string line = v.live.name;
    if (v.live.input == bindings::kPadInputCount) {
      line += ": not set up";
    } else {
      auto d = bindings::describe_pad(v.live.input, v.live.positive);
      if (d.pad.empty()) d.pad = bindings::input_name(bindings::kPad + v.live.input);
      if (d.pad.size() + d.mission.size() + d.menu.size() > 80) {
        shorten_list(d.pad, 20);
        shorten_list(d.mission, 32);
        shorten_list(d.menu, 25);
      }
      if (!d.pad.empty()) line += " is " + d.pad;
      if (v.setup) line += ": " + (v.setup->in_menus() ? d.menu : d.mission);
      else line += ": " + d.mission + " (menus: " + d.menu + ")";
      if (!v.setup && d.using_default) text(kDefaultNote, g_gfx.date, 640, y, kRowR - 15, y + 28, 0.7f);
    }
    text(line, g_gfx.help, 94, y + 181, kRowR - 15, y + 210, 0.95f);
  }
  y += 32;
  frame(kRowL, y, kRowR, y + 148, 0.55f, 0.28f);
  auto light = [&](float x, float top, const std::string& label, const pads::RawUse& use, bool held, bool axis = false) {
    auto [lo, hi] = use.target;
    constexpr auto none = bindings::kPadInputCount;
    bool taken = lo != none || hi != none;
    bool warn = held && v.setup && !v.setup->done() && use.conflict;
    float right = x + (axis ? 72 : 29);
    if (warn) color_rgba(1, 68 / 255.f, 68 / 255.f, 1);
    else color(held ? 0.95f : 0.18f);
    fill_rect(x, top, right, top + 22);
    if (taken) {
      color(held ? 0.05f : 0.8f);
      stroke_rect(x + 0.5f, top + 0.5f, right - 0.5f, top + 21.5f);
      fill_rect(x, top + 20, right, top + 22);
    }
    auto name = short_control(hi != none ? hi : lo);
    std::string caption = label;
    if (axis) {
      if (lo != none && hi != none && lo != hi) {
        if (*short_control(lo) && *name)
          caption += std::string(" ") + short_control(lo) + "/" + name;
      } else if (*name) {
        caption += lo == none ? " +" : hi == none ? " -" : " ";
        caption += name;
      } else caption = "Axis " + label;
    } else if (*name) {
      text(name, g_gfx.small, x, top + 22, right - 5, top + 38, 0.8f);
    }
    text(caption, g_gfx.tab, x, top, right, top + 22, held ? 0.05f : 0.8f);
  };
  for (int i = 0; i < v.axes; ++i) {
    int n = v.bank * v.axes + i;
    if (n >= int(raw.axes.size())) break;
    float x = 94 + (i % 5) * 220, top = y + 7 + (i / 5) * 29;
    const auto& use = v.uses[n];
    bool held = std::abs(raw.axes[n] - use.rest) > pads::kRelease;
    light(x, top, std::to_string(n), use, held, true);
    float left = x + 80, right = left + 120;
    auto position = [left](int value) { return left + 120 * (value + 32768) / 65535.f; };
    float mark = position(use.rest), value = position(raw.axes[n]);
    color(0.25f);
    fill_rect(left, top + 5, right, top + 17);
    // A split axis can have a different zone on each side. A full trigger rests at one end.
    auto [negative, positive] = use.target;
    float low = mark - (mark - left) * bindings::deadzone(negative) / 100;
    float high = mark + (right - mark) * bindings::deadzone(positive) / 100;
    if (negative == positive && (negative == bindings::kPadLT || negative == bindings::kPadRT)) {
      // A throttle may start near its idle end during setup.
      if (use.rest > 0) high = mark;
      else low = mark;
    }
    color(0.55f);
    if (high > low) fill_rect(low, top, high, top + 22);
    line(mark, top + 2, mark, top + 20, 0.8f);
    color(0.95f);
    fill_rect(left, top + 10, value, top + 12);
    fill_rect(value - 1, top + 5, value + 1, top + 17);
  }
  if (v.bank * v.buttons < int(raw.buttons.size()))
    text("Buttons", g_gfx.row, 94, y + 65, 189, y + 87, 0.8f);
  for (int i = 0; i < v.buttons; ++i) {
    int n = v.bank * v.buttons + i;
    if (n >= int(raw.buttons.size())) break;
    light(192 + i * 31, y + 65, std::to_string(n), v.uses[raw.button(n)], raw.buttons[n]);
  }
  for (int i = 0; i < v.hats; ++i) {
    int n = v.bank * v.hats + i;
    if (n >= int(raw.hats.size())) break;
    float x = 94 + i * 274;
    text("Hat " + std::to_string(n), g_gfx.row, x, y + 105, x + 96, y + 127, 0.8f);
    const char* directions[] = {"U", "R", "D", "L"};
    for (int j = 0; j < 4; ++j)
      light(x + 98 + j * 34, y + 105, directions[j], v.uses[raw.hat(n, j)], raw.hats[n] & (1 << j));
  }
}

void draw_setup(const pads::Setup& setup, int selection) {
  bool menus = setup.in_menus();
  if (setup.done()) {
    auto shown = setup.shown();
    for (int i = 0; i < setup.count; ++i) {
      auto d = bindings::describe_pad(setup.input(i));
      auto& action = menus ? d.menu : d.mission;
      shorten_list(action, 24);
      Box b = setup_box(i);
      float x = b.x0, y = b.y0;
      if (i == selection) selected_fill(x, y, b.x1, b.y1);
      if (i % kSetupRows == 0) {
        text("CONTROL", g_gfx.tab, x, 104, x + 164, 128, 0.65f);
        text("INPUT", g_gfx.tab, x + 170, 104, x + 354, 128, 0.65f);
        text(menus ? "IN MENUS" : "IN A MISSION", g_gfx.tab, x + 360, 104, x + 554, 128, 0.65f);
      }
      bool dim = menus && !setup.has_choice(i);
      text(setup.label(i), g_gfx.tab, x, y, x + 164, y + 25, dim ? 0.6f : 0.8f);
      text(upper(shown[i].describe()), g_gfx.value, x + 170, y, x + 354, y + 25, dim ? 0.6f : 0.95f);
      text(upper(action), g_gfx.tab, x + 360, y, x + 554, y + 25, dim ? 0.6f : 0.8f);
    }
    return;
  }
  int step = setup.step();
  auto d = bindings::describe_pad(setup.input(step));
  frame(kRowL, kListTop, kRowR, 318, 0.55f, 0.28f);
  auto title = menus ? "CHANGING ONE CONTROL FOR MENUS"
               : setup.editing() ? "CHANGING ONE CONTROL"
                                 : acfa::strprintf("CONTROL  %d / %d", step + 1, setup.count);
  text(title, g_gfx.row, 94, 134, 600, 164, 0.7f);
  if (d.using_default) text(kDefaultNote, g_gfx.date, 610, 134, kRowR - 15, 164, 0.7f);
  std::string prompt = "Press or move what should be ";
  text(prompt + setup.label(step), g_gfx.dlg_title, 94, 164, kRowR - 15, 211, 0.95f);
  text("In a mission: " + d.mission, g_gfx.help, 94, 213, kRowR - 15, 242, 0.95f);
  text("In menus: " + d.menu, g_gfx.help, 94, 242, kRowR - 15, 271, 0.95f);
  text(setup.hint(), g_gfx.help, 94, 278, kRowR - 15, 310, 0.75f);
}

GuideText resolve_guides(const game::Guides& guides) {
  auto source = keyguide::current_source();
  GuideText result;
  if (guides.panel_visible()) {
    result.panel_opacity = guides.panel_opacity;
    for (const auto& row : guides.panel)
      result.panel.push_back({keyguide::display_row(row.glyphs, source), row.description});
  }
  for (const auto& row : guides.strip)
    result.strip.push_back({keyguide::display_row(row.glyphs, source), upper(row.description)});
  return result;
}

int arrow_mask(const keyguide::Icon& icon) {
  if (icon.kind == keyguide::Kind::Hat) return icon.direction;
  if (icon.kind != keyguide::Kind::Key) return 0;
  if (icon.key == "UP") return 1;
  if (icon.key == "RIGHT") return 2;
  if (icon.key == "DOWN") return 4;
  if (icon.key == "LEFT") return 8;
  return 0;
}

enum class Picture { None, Face, Cap, Pill, Stick, Press, Dpad };

Picture picture(const keyguide::Icon& icon) {
  if (icon.kind != keyguide::Kind::Game || icon.glyphs == keyguide::Glyphs::Numbers) return Picture::None;
  using enum keyguide::Control;
  switch (icon.control) {
    case Circle: case Cross: case Square: case Triangle: return Picture::Face;
    case L1: case R1: case L2: case R2: return Picture::Cap;
    case Start: case Select: return Picture::Pill;
    case LeftStick: case RightStick: return Picture::Stick;
    case L3: case R3: return Picture::Press;
    default: return Picture::Dpad;
  }
}

float icon_width(const keyguide::Icon& icon) {
  using enum keyguide::Kind;
  switch (picture(icon)) {
    case Picture::Face: case Picture::Stick: case Picture::Dpad: return 22;
    case Picture::Press: return 36;
    case Picture::Cap: return 34;
    case Picture::Pill: return std::max(30.f, text_width(icon.key, g_gfx.cap) + 16);
    case Picture::None: break;
  }
  if (icon.kind == MouseButton || icon.kind == Wheel) return 22;
  if (icon.kind == Dash) return 20;
  if (arrow_mask(icon)) return 23 + (icon.kind == Hat && icon.index ? text_width(icon.key, g_gfx.cap) + 2 : 0);
  return std::max(icon.kind == Button ? 29.f : 23.f, text_width(icon.key, g_gfx.cap) + 10);
}

// Hat masks clockwise from up. A diagonal uses the same shaft and two wings.
void guide_arrow(float x, float y, int mask) {
  float dx = float(bool(mask & 2)) - float(bool(mask & 8));
  float dy = float(bool(mask & 4)) - float(bool(mask & 1));
  float length = dx && dy ? 4.f : 6.f;
  float tip_x = x + length * dx, tip_y = y + length * dy;
  line(x - length * dx, y - length * dy, tip_x, tip_y, 0.93f);
  for (float side : {-1.f, 1.f}) {
    float d = dx && dy ? 3.f : 4.f;
    line(tip_x, tip_y, tip_x - d * (dx + side * dy), tip_y - d * (dy - side * dx), 0.93f);
  }
}

void guide_mouse(float x, float y, const keyguide::Icon& icon) {
  int wheel = icon.kind == keyguide::Kind::Wheel ? icon.direction : 0;
  int button = wheel ? -1 : icon.index;
  float top = y - 11 + (wheel > 0 ? 5 : 0), bottom = y + 11 - (wheel < 0 ? 5 : 0);
  color(0.14f);
  fill_rect(x - 8, top + 1, x + 8, bottom - 2);
  // Chamfer the base, leaving space for the thumb buttons on the left.
  line(x - 7, top, x + 7, top, 0.8f);
  line(x - 5, bottom, x + 5, bottom, 0.8f);
  for (int side : {-1, 1}) {
    float edge = x + 8 * side;
    line(x + 7 * side, top, edge, top + 1, 0.8f);
    line(edge, top + 1, edge, bottom - 3, 0.8f);
    line(edge, bottom - 3, x + 5 * side, bottom, 0.8f);
    color(button == (side < 0 ? 0 : 1) ? 1.f : 0.34f);
    fill_rect(x + (side < 0 ? -7 : 2), top + 1, x + (side < 0 ? -2 : 7), top + 9);
  }
  line(x - 8, top + 9, x + 8, top + 9, 0.65f);
  color(wheel || button == 2 ? 1.f : 0.52f);
  fill_rect(x - 1, top + 2, x + 1, top + 7);
  if (wheel) {
    float tip = wheel > 0 ? top - 5 : bottom + 5;
    line(x - 4, tip + 3 * wheel, x, tip, 1);
    line(x, tip, x + 4, tip + 3 * wheel, 1);
  } else if (button >= 3) {
    float side_y = top + (button == 3 ? 14 : 8);
    color(1);
    fill_rect(x - 11, side_y, x - 8, side_y + 5);
  }
}

void disc(float x, float y, float radius) {
  rounded_fill(x - radius, y - radius, x + radius, y + radius, radius);
}

void face_color(const keyguide::Icon& icon) {
  using enum keyguide::Control;
  bool xbox = icon.glyphs == keyguide::Glyphs::Xbox;
  if (icon.glyphs == keyguide::Glyphs::Nintendo) color(0.88f);
  else if (icon.control == Circle) color_rgba(1, 0.52f, 0.51f, 1);
  else if (icon.control == (xbox ? Cross : Triangle)) color_rgba(0.54f, 0.91f, 0.68f, 1);
  else if (icon.control == (xbox ? Square : Cross)) color_rgba(0.48f, 0.76f, 1, 1);
  else if (xbox) color_rgba(1, 0.85f, 0.42f, 1);
  else color_rgba(1, 0.63f, 0.83f, 1);
}

void guide_face(const keyguide::Icon& icon, float x, float y) {
  using enum keyguide::Control;
  bool xbox = icon.glyphs == keyguide::Glyphs::Xbox;
  face_color(icon);
  disc(x, y, 11);
  if (!xbox) {
    color(0.12f);
    disc(x, y, 9.5f);
  }
  if (icon.glyphs == keyguide::Glyphs::PlayStation) {
    face_color(icon);
    if (icon.control == Circle) {
      disc(x, y, 6.5f);
      color(0.12f);
      disc(x, y, 4.5f);
    } else if (icon.control == Square) {
      fill_rect(x - 5, y - 5, x + 5, y + 5);
      color(0.12f);
      fill_rect(x - 3, y - 3, x + 3, y + 3);
    } else if (icon.control == Cross) {
      segment(x - 5, y - 5, x + 5, y + 5, 2.3f);
      segment(x + 5, y - 5, x - 5, y + 5, 2.3f);
    } else {
      segment(x - 6, y + 5, x, y - 6.5f, 2);
      segment(x + 6, y + 5, x, y - 6.5f, 2);
      segment(x - 6.5f, y + 4, x + 6.5f, y + 4, 2);
    }
    return;
  }
  text(icon.key, g_gfx.cap, x - 9, y - 11, x + 9, y + 11, xbox ? 0.08f : 0.95f);
}

void guide_cap(const keyguide::Icon& icon, float x, float y, float width, bool pill) {
  float radius = pill ? 11.f : 5.f;
  color(0.84f);
  rounded_fill(x, y - 11, x + width, y + 11, radius);
  color(0.15f);
  rounded_fill(x + 1.5f, y - 9.5f, x + width - 1.5f, y + 9.5f, radius - 1.5f);
  if (pill && icon.glyphs == keyguide::Glyphs::Nintendo && (icon.key == "+" || icon.key == "-")) {
    float mid = x + width / 2;
    color(0.95f);
    fill_rect(mid - 6, y - 1, mid + 6, y + 1);
    if (icon.control == keyguide::Control::Start) fill_rect(mid - 1, y - 6, mid + 1, y + 6);
    return;
  }
  text(icon.key, g_gfx.cap, x + 2, y - 11, x + width - 2, y + 11, 0.95f);
}

void guide_stick(keyguide::Control control, float x, float y, bool press) {
  using enum keyguide::Control;
  color(0.82f);
  disc(x, y, 11);
  color(0.12f);
  disc(x, y, 9.5f);
  color(0.29f);
  disc(x, y, 8);
  text(control == LeftStick || control == L3 ? "L" : "R", g_gfx.cap, x - 9, y - 11, x + 9, y + 11, 1);
  if (press) {
    x += 2;
    color(0.95f);
    fill_rect(x + 16, y - 8, x + 18, y + 2);
    segment(x + 12.5f, y - 2, x + 17.5f, y + 3, 2);
    segment(x + 21.5f, y - 2, x + 16.5f, y + 3, 2);
    fill_rect(x + 12, y + 5, x + 22, y + 7);
  }
}

void guide_dpad(keyguide::Control control, float x, float y) {
  using enum keyguide::Control;
  color(0.42f);
  rounded_fill(x - 4, y - 11, x + 4, y + 11, 2);
  rounded_fill(x - 11, y - 4, x + 11, y + 4, 2);
  float dx = control == Left ? -7 : control == Right ? 7 : 0;
  float dy = control == Up ? -7 : control == Down ? 7 : 0;
  color(1);
  rounded_fill(x + dx - 4, y + dy - 4, x + dx + 4, y + dy + 4, 1.5f);
}

void draw_icon(const keyguide::Icon& icon, float x, float y, float width) {
  using enum keyguide::Kind;
  float mid = x + width / 2;
  if (auto shape = picture(icon); shape != Picture::None) {
    smooth_edges(true);
    switch (shape) {
      case Picture::Face: guide_face(icon, mid, y); break;
      case Picture::Cap: case Picture::Pill: guide_cap(icon, x, y, width, shape == Picture::Pill); break;
      case Picture::Stick: case Picture::Press: guide_stick(icon.control, x + 11, y, shape == Picture::Press); break;
      case Picture::Dpad: guide_dpad(icon.control, mid, y); break;
      case Picture::None: break;
    }
    smooth_edges(false);
    return;
  }
  if (icon.kind == MouseButton || icon.kind == Wheel) return guide_mouse(mid, y, icon);
  if (icon.kind == Dash) {
    color(0.45f);
    fill_rect(mid - 6, y - 1, mid + 6, y + 1);
    return;
  }
  color(0.17f);
  fill_rect(x, y - 11, x + width, y + 11);
  color(0.76f);
  stroke_rect(x + 0.5f, y - 10.5f, x + width - 0.5f, y + 10.5f);
  if (int mask = arrow_mask(icon)) {
    if (icon.kind == Hat && icon.index)
      text(icon.key, g_gfx.cap, x + 2, y - 11, x + width - 20, y + 11, 0.85f);
    guide_arrow(x + width - 11.5f, y + 0.5f, mask);
  } else {
    text(icon.key, g_gfx.cap, x, y - 11, x + width, y + 11, 0.85f);
  }
}

void draw_guide(keyguide::Guide guide, const std::vector<GuideLine>& rows) {
  if (rows.empty()) return;
  bool panel = guide == keyguide::Guide::Panel;
  Font* font = panel ? g_gfx.guide : g_gfx.strip;
  std::vector<keyguide::RowSize> sizes(rows.size());
  for (size_t i = 0; i < rows.size(); ++i) {
    sizes[i].description = text_width(rows[i].description, font);
    for (const auto& icon : rows[i].icons) sizes[i].icons.push_back({icon_width(icon), icon.rank});
  }
  auto positions = keyguide::layout(guide, sizes);
  for (size_t i = 0; i < rows.size(); ++i) {
    const auto& p = positions[i];
    for (size_t j = 0; j < p.x.size(); ++j)
      draw_icon(rows[i].icons[j], p.x[j], p.y, sizes[i].icons[j].width);
    guide_text(rows[i].description, font, {p.text, p.y - 15, panel ? 945.f : p.text + sizes[i].description, p.y + 15});
  }
}

void draw_guides(const GuideText& labels) {
  // Fade the finished panel once so overlapping strokes and keycap fills stay together.
  bool fade = labels.panel_opacity < 1;
#ifdef _WIN32
  if (fade) {
    auto layer = D2D1::LayerParameters1();
    layer.opacity = labels.panel_opacity;
    g_gfx.dc->PushLayer(&layer, nullptr);
  }
#endif
  draw_guide(keyguide::Guide::Panel, labels.panel);
#ifdef _WIN32
  if (fade) g_gfx.dc->PopLayer();
#else
  // The cleared image contains only the panel here. Scale its premultiplied colour and alpha in place.
  if (fade) {
    cairo_save(g_gfx.cr);
    cairo_set_operator(g_gfx.cr, CAIRO_OPERATOR_DEST_IN);
    cairo_set_source_rgba(g_gfx.cr, 0, 0, 0, labels.panel_opacity);
    cairo_paint(g_gfx.cr);
    cairo_restore(g_gfx.cr);
  }
#endif
  draw_guide(keyguide::Guide::Strip, labels.strip);
}

void draw(const Snapshot& s, u32 w, u32 h) {
  reset_transform();
  color(0);  // a page of its own, as the game's settings screens
  fill_rect(0, 0, float(w), float(h));
  if (s.closing) return;  // black while the dialog behind it is answered
  Canvas c = canvas_for(int(w), int(h));
  set_canvas(c);

  // Title block (as SYSTEM / GAME SETTINGS) and the line under it.
  bool zones = !s.rows.empty() && s.rows.front().id == kZone;
  text("PC SETTINGS", g_gfx.title, 0, 34, 326, 76, 0.86f);
  text(zones ? "DEAD ZONES" : kPages[s.page], g_gfx.subtitle, 0, 74, 326, 101, 0.86f);
  line(0, 74.5f, 348, 74.5f, 0.62f);
  line(348.5f, 0, 348.5f, 101, 0.62f);
  line(0, 101.5f, 348, 101.5f, 0.62f);
  line(364, 101.5f, kRowR + 1, 101.5f, 0.62f);
  // Page tabs (top right).
  for (int t = 0; t < kPageCount; ++t) {
    float x0 = kTabX[t], x1 = kTabX[t] + kTabW[t];
    if (t == s.page) selected_fill(x0, kTabY, x1, kTabY + kTabH);
    color(t == s.page ? 0.7f : 0.38f);
    stroke_rect(x0 + 0.5f, kTabY + 0.5f, x1 - 0.5f, kTabY + kTabH - 0.5f);
    text(kPages[t], g_gfx.tab, x0, kTabY, x1, kTabY + kTabH, t == s.page ? 0.9f : 0.5f);
  }

  // Rows.
  int n = int(s.rows.size()) - 1;
  const auto& setup = s.controller.setup;
  if (setup) draw_setup(*setup, s.controller.selection);
  if (s.page == kControllersPage) draw_inputs(s.controller);
  bool comparing = s.focus >= 0 && s.focus < n && grade_row(s.rows[size_t(s.focus)].id);
  for (int v = 0; !setup && v < kVisibleRows && s.scroll + v < n; ++v) {
    int i = s.scroll + v;
    const Row& r = s.rows[size_t(i)];
    float y0 = kListTop + float(v) * (s.page == kControllersPage ? kControllerPitch : kPitch);
    float y1 = y0 + (s.page == kControllersPage ? kControllerRowH : kRowH), ym = (y0 + y1) / 2;
    bool focused = i == s.focus;
    bool bind = r.kind == Kind::Binding;
    float divider = bind || (s.page == kControllersPage && r.kind == Kind::Action) ? kBindDivider : 332;
    float right = beside_preview(r.id) ? kGradeRowR : kRowR;
    float arrow = arrow_right(r.id), bar = bar_right(r.id);
    if (focused) selected_fill(kRowL + 1, y0 + 1, bind ? divider : right - 1, y1 - 1);
    frame(kRowL, y0, right, y1, 0.55f, 0.28f);
    float g = r.enabled ? 0.83f : 0.42f;
    text(r.label, g_gfx.label, 94, y0, divider - 6, y1, g);
    line(divider + 0.5f, y0 + 7, divider + 0.5f, y1 - 7, 0.4f);
    if (r.kind == Kind::Choice) {
      triangle(kArrowL, ym, -1, 0, r.enabled && r.index > 0 ? 0.6f : 0.25f);
      triangle(arrow, ym, 1, 0, r.enabled && r.index + 1 < int(r.options.size()) ? 0.6f : 0.25f);
      if (r.index >= 0 && r.index < int(r.options.size())) text(r.options[size_t(r.index)], g_gfx.value, kBarL, y0, bar, y1, g);
      if (r.id == kGrade && comparing && s.preview) {
        constexpr float x = 864, width = 336, height = 189, mid = x + width / 2;
        float y = y0 + 29;
        text("ORIGINAL", g_gfx.tab, x, y0, mid, y - 5, 0.83f);
        text(r.options[size_t(r.index)], g_gfx.tab, mid, y0, x + width, y - 5, 0.83f);
        frame(x - 4, y - 4, x + width + 4, y + height + 4, 0.55f, 0.28f);
        color(0.7f);
        fill_rect(x, y, x + width, y + height);  // visible through the gap between halves
        // Round both edges with the frame. Rounding the size alone can leave a strip uncovered.
        int left = int(std::round(c.ox + x * c.scale)), top = int(std::round(c.oy + y * c.scale));
        *s.preview = {left, top, int(std::round(c.ox + (x + width) * c.scale)) - left,
                      int(std::round(c.oy + (y + height) * c.scale)) - top};
      }
    } else if (r.kind == Kind::Action) {
      text(r.value_note, g_gfx.value, divider + 12, y0, right - 12, y1, g);
    } else if (r.kind == Kind::Slider) {
      text(r.value_note, g_gfx.value, 336, y0, 440, y1, 0.8f);
      if (!r.side_note.empty()) text(r.side_note, g_gfx.value, arrow + 16, y0, right - 8, y1, 0.8f);
      triangle(kArrowL, ym, -1, 0, 0.6f);
      triangle(arrow, ym, 1, 0, 0.6f);
      float f = float((r.value - r.lo) / (r.hi - r.lo));
      color(0.3f);
      fill_rect(kBarL, ym - 5, kBarL + (bar - kBarL) * f, ym + 6);
      color(0.5f);
      stroke_rect(kBarL + 0.5f, ym - 5.5f, bar - 0.5f, ym + 5.5f);
    } else if (bind) {
      text(r.tag, g_gfx.small, divider + 4, y0, kSlotX[0] - 10, y1, 0.55f);
      for (int k = 0; k < 2; ++k) {
        float x0 = kSlotX[k], x1 = kSlotX[k] + kSlotW;
        bool on = focused && s.slot == k;
        if (on) selected_fill(x0 + 1, y0 + 5, x1 - 1, y1 - 5);
        color(on ? 0.75f : 0.35f);
        stroke_rect(x0 + 0.5f, y0 + 5.5f, x1 - 0.5f, y1 - 5.5f);
        bool waiting = on && s.capturing;
        std::string t = waiting ? "PRESS A KEY" : r.slots[k].empty() ? "-" : r.slots[k];
        text(t, g_gfx.value, x0, y0, x1, y1, r.slots[k].empty() && !waiting ? 0.4f : 0.88f);
      }
    }
  }
  // More rows above / below.
  if (s.scroll > 0) triangle(kRowR - 12, kListTop - 12, 0, -1, 0.5f);
  if (s.scroll + kVisibleRows < n) triangle(kRowR - 12, kListBottom + 2, 0, 1, 0.5f);

  // Buttons.
  auto button = [](Box b, const char* name, bool on) {
    if (on) selected_fill(b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1);
    frame(b.x0, b.y0, b.x1, b.y1, 0.55f, 0.28f);
    text(name, g_gfx.button, b.x0, b.y0, b.x1, b.y1, 0.86f);
  };
  if (setup && setup->done()) {
    bool menus = setup->in_menus();
    const char* names[] = {menus ? "SHOWING: IN MENUS" : "SHOWING: IN A MISSION", "SAVE",
                           menus ? "SAME AS IN A MISSION" : "ASK ALL IN ORDER", "CANCEL"};
    for (int i = kView; i <= kCancel; ++i) button(setup_box(i), names[i - kView], s.controller.selection == i);
  } else if (!setup) {
    const char* names[] = {"DEFAULT", zones ? "BACK" : "CLOSE"};
    for (int i = s.page == kControllersPage ? 1 : 0; i < 2; ++i)
      button({kButtonX[i], kButtonsY, kButtonX[i] + kButtonW, kButtonsY + kRowH}, names[i], s.focus == n && s.slot == i);
  }

  // Help bar: messages (a moved binding, the second DEFAULT press, the keys of a rebinding), else
  // the focused row's note.
  line(0, 638.5f, kW, 638.5f, 0.62f);
  line(0, 676.5f, kW, 676.5f, 0.62f);
  std::string help = !s.toast.empty() ? s.toast
                     : setup && setup->editing() ? "ESC  CANCEL CHANGE"
                     : setup && setup->done() && s.controller.selection >= kView ? "ARROWS  CHOOSE    ENTER  ACCEPT    M  SWITCH VIEW    ESC  CANCEL"
                     : setup && setup->done() && setup->in_menus() ? "ENTER  CHANGE    DELETE / BACKSPACE  SAME AS IN A MISSION    M  SWITCH VIEW    ESC  CANCEL"
                     : setup && setup->done() ? "ENTER  CHANGE    DELETE / BACKSPACE  CLEAR    M  SWITCH VIEW    ESC  CANCEL"
                     : setup ? "SPACE  SKIP      BACKSPACE  BACK      ESC  CANCEL"
                     : comparing && !s.preview ? "The preview appears once the game has drawn a picture"
                     : s.capturing    ? "ESC  CANCEL      DELETE  CLEAR"
                     : s.focus >= 0 && s.focus < n ? s.rows[size_t(s.focus)].help
                                                    : "";
  bool note = setup && setup->done() && s.toast.empty() && bindings::describe_pad(setup->input(0)).using_default;
  if (note) text(kDefaultNote, g_gfx.date, 736, 640, kW - 40, 675, 0.7f);
  text(help, g_gfx.help, 96, 640, note ? 720 : kW - 40, 675, 0.9f);
}

void draw_dialog(const DialogView& v, u32 w, u32 h) {
  reset_transform();
  color_rgba(0, 0, 0, 0.6f);  // the game, dimmed, behind
  fill_rect(0, 0, float(w), float(h));
  Canvas c = canvas_for(int(w), int(h));
  set_canvas(c);
  DialogLayout L = dialog_layout(v);
  const Box& p = L.panel;
  color_rgba(0.035f, 0.04f, 0.05f, 0.97f);
  fill_rect(p.x0, p.y0, p.x1, p.y1);
  frame(p.x0, p.y0, p.x1, p.y1, 0.55f, 0.28f);
  wtext(wide(v.heading), g_gfx.dlg_title, L.heading, 0.86f);
  line(L.heading.x0, L.rule_y + 0.5f, L.heading.x1, L.rule_y + 0.5f, 0.62f);
  switch (v.kind) {
    case DialogView::List: {
      for (size_t i = 0; i < L.rows.size(); ++i) {
        int r = v.scroll + int(i);
        const Box& b = L.rows[i];
        if (r == v.focus) selected_fill(b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1);
        frame(b.x0, b.y0, b.x1, b.y1, 0.55f, 0.28f);
        wtext(wide(v.rows[size_t(r)]), g_gfx.row, Box{b.x0 + 16, b.y0, b.x1 - 200, b.y1}, 0.86f);
        if (size_t(r) < v.dates.size()) wtext(wide(v.dates[size_t(r)]), g_gfx.date, Box{b.x1 - 200, b.y0, b.x1 - 16, b.y1}, 0.62f);
      }
      if (!L.rows.empty()) {
        if (v.scroll > 0) triangle(L.rows.front().x1 + 13, L.rows.front().y0 + 12, 0, -1, 0.5f);
        if (v.scroll + kDialogListRows < int(v.rows.size())) triangle(L.rows.back().x1 + 13, L.rows.back().y1 - 12, 0, 1, 0.5f);
      }
      if (v.focus >= 0 && size_t(v.focus) < v.details.size()) wtext(wide(v.details[size_t(v.focus)]), g_gfx.body, L.detail, 0.72f);
      break;
    }
    case DialogView::Question:
    case DialogView::Message: wtext(wide(v.text), g_gfx.body, L.text, 0.86f); break;
    case DialogView::Text: {
      wtext(wide(v.text), g_gfx.body, L.text, 0.8f);
      const Box& e = L.edit;
      if (v.edit_selected) selected_fill(e.x0 + 1, e.y0 + 1, e.x1 - 1, e.y1 - 1);  // replaced by the first key
      frame(e.x0, e.y0, e.x1, e.y1, 0.55f, 0.28f);
      std::wstring typed(v.edit.begin(), v.edit.end());
      wtext(v.edit_selected ? typed : typed + L"_", g_gfx.row, Box{e.x0 + 16, e.y0, e.x1 - 110, e.y1}, 0.9f);
      wtext(std::to_wstring(v.edit.size()) + L" / " + std::to_wstring(v.max_chars), g_gfx.date, Box{e.x1 - 110, e.y0, e.x1 - 16, e.y1}, 0.55f);
      for (size_t i = 0; i < L.keys.size(); ++i) {
        const Box& b = L.keys[i];
        bool on = int(i) == v.key;
        if (on) selected_fill(b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1);
        color(on ? 0.75f : 0.35f);
        stroke_rect(b.x0 + 0.5f, b.y0 + 0.5f, b.x1 - 0.5f, b.y1 - 0.5f);
        std::wstring label = v.keys[i] == u' ' ? L"SPACE" : std::wstring(1, wchar_t(v.keys[i]));
        wtext(label, g_gfx.key, b, on ? 0.95f : 0.8f);
      }
      wtext(L"Keyboard: type, BACKSPACE deletes, ENTER is OK, ESC goes back.  Controller: D-pad and A type, X deletes, "
            L"Y adds a space, START is OK, B goes back.",
            g_gfx.body, L.help, 0.58f);
      break;
    }
  }
  static const char* const kNames[3][2] = {{"OK", "BACK"}, {"YES", "NO"}, {"OK", ""}};
  const char* const* names = kNames[v.kind == DialogView::Question ? 1 : v.kind == DialogView::Message ? 2 : 0];
  for (int b = 0; b < L.buttons_n; ++b) {
    const Box& r = L.buttons[b];
    if (v.button == b) selected_fill(r.x0 + 1, r.y0 + 1, r.x1 - 1, r.y1 - 1);
    frame(r.x0, r.y0, r.x1, r.y1, 0.55f, 0.28f);
    text(names[b], g_gfx.button, r.x0, r.y0, r.x1, r.y1, 0.86f);
  }
}

void draw_closing_notice(u32 w, u32 h) {
  reset_transform();
  set_canvas(canvas_for(int(w), int(h)));
  constexpr float x = kW / 2, y = kH / 2;
  color(0.04f, 0.92f);
  fill_rect(x - 84, y - 30, x + 84, y + 30);
  color(0.65f);
  smooth_edges(true);  // a canvas unit can be less than one pixel
  stroke_rect(x - 83.5f, y - 29.5f, x + 83.5f, y + 29.5f);
  smooth_edges(false);
  text("Closing...", g_gfx.notice, x - 84, y - 30, x + 84, y + 30, 0.94f);
}

}  // namespace

bool render(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* backbuffer, u32 w, u32 h,
            GradePreview* preview, const game::Guides& guides, Layers layers) {
  if (!backbuffer) return false;
  if (!g_gfx.tried) {
    g_gfx.ok = init_gfx(dev);
    if (!g_gfx.ok) LOG_W("ui", "PC SETTINGS cannot be drawn (%s unavailable)", kBackendName);
  }
  if (!g_gfx.ok) return false;
  Snapshot s;
  bool page = false, editing = false;
  if (layers != Layers::NoticeOnly) {
    std::lock_guard<std::recursive_mutex> lk(g_mu);
    State st = g_state.load();
    if (st != State::Closed) {
      page = true;
      editing = g_edit.valid();
      s.closing = st == State::Closing;
      s.rows = g_rows;
      s.page = g_page;
      if (g_page == kControllersPage) s.controller = g_pad_view;
      s.focus = g_focus;
      s.slot = g_slot;
      s.scroll = g_scroll;
      s.capturing = g_capturing;
      if (!g_toast.empty() && Clock::now() < g_toast_until) s.toast = g_toast;
    }
  }
  if (s.rows.empty() && !s.closing) page = false;
  DialogView dv;
  bool dialog = layers != Layers::NoticeOnly && sysdlg::view(&dv);
  if (dialog && editing && (dv.kind == DialogView::Question || dv.kind == DialogView::Message))
    dv.heading = s.page == kControllersPage ? "CONTROLLERS" : "ONLINE PLAY";
  if (!dialog) s.preview = preview;
  float cover = layers != Layers::NoticeOnly && !page ? game::ac_test_cover() : 0;
  bool guide = layers != Layers::NoticeOnly && !page && cover <= 0 && guides.visible();
  bool notice = layers != Layers::Normal;
  if (!page && !dialog && !guide && !notice && cover <= 0) return false;
  GuideText labels;
  if (guide) labels = resolve_guides(guides);
  auto draw_layers = [&] {
    if (cover > 0) {
      reset_transform();
      set_canvas(canvas_for(int(w), int(h)));
      color(0, cover);
      fill_rect(-kW, -kH, 2 * kW, 2 * kH);  // past the canvas: a window may be wider or taller
    }
    if (guide) {
      reset_transform();
      set_canvas(canvas_for(int(w), int(h)));
      draw_guides(labels);
    }
    if (page) draw(s, w, h);
    if (dialog) draw_dialog(dv, w, h);
    if (notice) draw_closing_notice(w, h);
  };
  ID3D11DeviceContext1* ctx1 = nullptr;
  if (FAILED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&ctx1)))) return false;
  ID3DDeviceContextState* prev = nullptr;
  ctx1->SwapDeviceContextState(g_gfx.state, &prev);
  bool drawn = false;
#ifdef _WIN32
  IDXGISurface* surface = nullptr;
  ID2D1Bitmap1* target = nullptr;
  if (SUCCEEDED(backbuffer->QueryInterface(__uuidof(IDXGISurface), reinterpret_cast<void**>(&surface)))) {
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (SUCCEEDED(g_gfx.dc->CreateBitmapFromDxgiSurface(surface, &bp, &target))) {
      g_gfx.dc->SetTarget(target);
      g_gfx.dc->BeginDraw();
      draw_layers();
      HRESULT hr = g_gfx.dc->EndDraw();
      drawn = SUCCEEDED(hr);
      if (FAILED(hr)) {
        if (preview) *preview = {};
        LOG_W("ui", "PC SETTINGS drawing failed (0x%08lx)", (unsigned long)hr);
      }
      g_gfx.dc->SetTarget(nullptr);
      target->Release();
    }
    surface->Release();
  }
#else
  if (image_for(dev, w, h)) {
    // The strip stays up across most menu frames. Reuse its texture until the resolved
    // inputs, rows, panel opacity, window size or layers change.
    bool only_guides = guide && !dialog && !notice;
    if (!only_guides || g_gfx.cached_guide != labels) {
      cairo_save(g_gfx.cr);
      cairo_set_operator(g_gfx.cr, CAIRO_OPERATOR_CLEAR);
      cairo_paint(g_gfx.cr);
      cairo_restore(g_gfx.cr);
      draw_layers();
      upload_image(ctx);
      if (only_guides) g_gfx.cached_guide = std::move(labels);
      else g_gfx.cached_guide.reset();
    }
    composite(ctx, gpu::device().backbuffer_rtv);
    drawn = true;
  }
#endif
  ctx1->SwapDeviceContextState(prev, nullptr);
  if (prev) prev->Release();
  ctx1->Release();
  return drawn;
}

}  // namespace rt::ui
