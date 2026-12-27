#include "common/settings_file.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>
#include <system_error>

#include "common/bytes.h"
#include "common/file.h"

namespace acfa::settings {
namespace {

const char* const kHead =
    "# ARMORED CORE for Answer (native port): settings, shared by the launcher and the game's\n"
    "# PC SETTINGS screen (SYSTEM > PC SETTINGS in the game's menu). Command-line options override\n"
    "# them for one run.\n";

const char* const kDisplay =
    "[display]\n"
    "# Frame rate in missions: 30, 60 (as on the console), 120, 144, display (the display's refresh\n"
    "# rate) or uncapped. Menus and movies run at 60 (some menu fades count frames).\n"
    "fps = 60\n"
    "# windowed, fullscreen or borderless (borderless fullscreen); F11 or Alt+Enter switch\n"
    "mode = borderless\n"
    "# Window size in windowed mode (client area), such as 1280x720 or 1920x1080\n"
    "window = 1280x720\n"
    "# Fullscreen display mode: WIDTHxHEIGHT@HZ, such as 1920x1080@60, or desktop\n"
    "fullscreen_mode = desktop\n"
    "# Monitor for the game (its device name, such as \\\\.\\DISPLAY2; empty: the primary monitor)\n"
    "monitor =\n"
    "# Render scale in percent of the output resolution (50 to 200): the game renders its 3D scene and\n"
    "# its interface at the window's or screen's resolution times this\n"
    "render_scale = 100\n"
    "# Source of the game's vertical blank: auto (the display's own when its refresh is a whole\n"
    "# multiple of fps, else a clock, with tearing allowed for variable-refresh displays), display\n"
    "# or clock\n"
    "pacing = auto\n"
    "# Colour grade on the finished picture: off (the game's own colours), horizon (cool shadows,\n"
    "# pale highlights), ember (cool shadows, warm fog and highlights) or clarity (more contrast and\n"
    "# stronger existing colours). The cyan interface is left as it is.\n"
    "grade = off\n"
    "# How much of the grade is applied, in percent (0 to 100)\n"
    "grade_strength = 100\n";

const char* const kMouse =
    "[mouse]\n"
    "# How the mouse turns and looks in missions: stick (as the controller's right stick: the AC\n"
    "# turns as far as the mouse moves, as fast as it can turn) or camera (only the camera turns, at\n"
    "# once and freely; the AC turns after it, and aims and moves as in the game)\n"
    "mode = stick\n"
    "# Rotation per raw mouse count relative to the default (1.0): x turns, y looks up and down.\n"
    "# Raw input: no acceleration, smoothing or dead zone.\n"
    "sensitivity_x = 1.0\n"
    "sensitivity_y = 1.0\n"
    "invert_x = false\n"
    "invert_y = false\n";

const char* const kGame =
    "[game]\n"
    "# Changes to the game itself (false: as on the console).\n"
    "# ORDER MATCH AI fixes: slips in some opponents' AI scripts corrected when the match loads\n"
    "# them (misspelled names that end their AI layers with a script error, Fragile's back weapon\n"
    "# taking the arm weapon's weight, ...). The opponents then do what their scripts were\n"
    "# written to do: some fight harder than on the console.\n"
    "arena_ai_fixes = true\n"
    "# Skip the intro: the save notice, the rating text, the publisher's and developer's logos and the\n"
    "# opening and title movies pass by themselves, up to the title screen (false: as on the console)\n"
    "skip_intro = true\n"
    "# Show your inputs in the menu KEY GUIDE and the strip at the top right.\n"
    "# Set to false for PS3 buttons. Each guide changes the next time the game fills it.\n"
    "key_guide = true\n";

const char* const kOnline =
    "[online]\n"
    "# Online play with other copies of this port: PARTNERSHIP (two-player missions) and the ONLINE\n"
    "# menu, without the PlayStation Network. There is no server: whoever creates a room hosts it, and\n"
    "# a search asks the players listed under peers (and, with lan, the local network). Every player\n"
    "# must be able to reach every other on the UDP port, as on a LAN or a VPN.\n"
    "enabled = false\n"
    "# PC SETTINGS remembers when you agree to turn on online play, even if you turn it off again\n"
    "confirmed = false\n"
    "# Choose a different name from the other players (1-16 letters, digits, - or _, empty uses Lynx)\n"
    "name =\n"
    "# The other players: addresses or names, separated by commas, each with :port if not the one below\n"
    "peers =\n"
    "# Search the local network as well, and answer players on private addresses not listed above\n"
    "lan = true\n"
    "# UDP port (1024-65535), and the local address to use (empty: all)\n"
    "port = 3658\n"
    "bind =\n";

const char* const kGamepadHead =
    "[gamepad]\n"
    "# Controller bindings: <control> = <input>[, <input>...], with the controls of [keyboard].\n"
    "# Inputs, in the Xbox layout's names (PlayStation: A Cross, B Circle, X Square, Y Triangle, LB / RB\n"
    "#   L1 / R1, LT / RT L2 / R2, LS / RS L3 / R3, Back Share or Create, Start Options):\n"
    "#   A B X Y LB RB LT RT LS RS Back Start DpadUp DpadDown DpadLeft DpadRight Guide Touchpad\n"
    "#   Paddle1 Paddle2 Paddle3 Paddle4 (back paddles: upper right, lower right, upper left, lower\n"
    "#   left) Misc1 (Share on Xbox Series, microphone on DualSense) Misc2 Misc3 Misc4 Misc5 Misc6\n"
    "# A button presses its control everywhere, menus included, as that button of the PS3's\n"
    "# controller: what it does in a mission is the game's own KEY ASSIGN (ACSIS > OPTION). A trigger\n"
    "# on l2 or r2 passes its travel on (the quick boost's half press). The key-only actions at the\n"
    "# end work in missions and can go on any button, such as a back paddle.\n"
    "# The controller's stick that moves (lstick) and the one that turns and looks (rstick): left,\n"
    "# right or none\n"
    "lstick = left\n"
    "rstick = right\n"
    "# Controllers drive the game while another window has the focus (false: only while the game's\n"
    "# window has it)\n"
    "background = true\n"
    "# START + SELECT opens and closes PC SETTINGS offline (on or off). F2 works either way.\n"
    "settings_combo = on\n"
    "# Controllers the game leaves alone: parts of their names as the log shows them (\"... connected\"),\n"
    "# separated by commas; for a device that is not the controller you play with\n"
    "ignore =\n";

const char* const kGamepadDefaults =
    "cross = A\n"
    "circle = B\n"
    "square = X\n"
    "triangle = Y\n"
    "l1 = LB\n"
    "r1 = RB\n"
    "l2 = LT\n"
    "r2 = RT\n"
    "l3 = LS\n"
    "r3 = RS\n"
    "start = Start\n"
    "select = Back, Touchpad\n"
    "up = DpadUp\n"
    "down = DpadDown\n"
    "left = DpadLeft\n"
    "right = DpadRight\n"
    "# Buttons as stick directions (full deflection), for controllers without a second stick\n"
    "lstick_up =\n"
    "lstick_down =\n"
    "lstick_left =\n"
    "lstick_right =\n"
    "rstick_up =\n"
    "rstick_down =\n"
    "rstick_left =\n"
    "rstick_right =\n"
    "# Key-only actions (see [keyboard])\n"
    "quick_turn_left =\n"
    "quick_turn_right =\n"
    "two_stage_turn_left =\n"
    "two_stage_turn_right =\n"
    "two_stage_boost =\n"
    "half_boost =\n"
    "assault_armor =\n";

const char* const kKeyboardHead =
    "[keyboard]\n"
    "# Keyboard and mouse bindings onto the controller: <control> = <input>[, <input>...]\n"
    "# Controls: cross circle square triangle l1 l2 l3 r1 r2 r3 start select up down left right\n"
    "#   lstick_up lstick_down lstick_left lstick_right rstick_up rstick_down rstick_left rstick_right\n"
    "#   quick_turn_left quick_turn_right two_stage_turn_left two_stage_turn_right two_stage_boost\n"
    "#   half_boost assault_armor\n"
    "# Inputs: A-Z, 0-9, F3-F10, F12, Num0-Num9, Space, Enter, Escape, Tab, Backspace, Shift, Ctrl,\n"
    "#   Alt, Up, Down, Left, Right, Home, End, PageUp, PageDown, Insert, Delete, CapsLock, Mouse1\n"
    "#   (left), Mouse2 (right), Mouse3 (middle), Mouse4, Mouse5, WheelUp, WheelDown\n"
    "# Mouse buttons and the wheel count while the game window has the mouse (click into it). In\n"
    "# missions a button's keys do that button's action of the SIMPLE / REGULAR-A layout (cross: right\n"
    "# arm weapon, ...) whatever control type the game is set to; the mouse turns and looks.\n";

// The default keys (user's layout, 2026-10-16): the mouse turns and looks, so the right stick has
// no keys of its own.
const char* const kKeyboardDefaults =
    "# Movement (left stick); the mouse turns and looks (right stick: no keys by default)\n"
    "lstick_up = W\n"
    "lstick_down = S\n"
    "lstick_left = A\n"
    "lstick_right = D\n"
    "rstick_up =\n"
    "rstick_down =\n"
    "rstick_left =\n"
    "rstick_right =\n"
    "# Weapons (SIMPLE layout): Cross right arm, Square left arm, R1 shoulder; Circle / Triangle switch\n"
    "# the right / left arm weapon\n"
    "cross = Mouse2\n"
    "square = Mouse1\n"
    "r1 = E\n"
    "circle = C\n"
    "triangle = Ctrl\n"
    "# Boosts: L2 boost (hold to rise), R2 quick boost, L1 overed boost\n"
    "l2 = Space\n"
    "r2 = Shift\n"
    "l1 = Q\n"
    "# R3 view reset, L3, START (pause), SELECT, the D-pad\n"
    "r3 = V\n"
    "l3 = Mouse3\n"
    "start = Tab, Escape\n"
    "select = Enter\n"
    "up = Up\n"
    "down = Down\n"
    "left = Left\n"
    "right = Right\n"
    "# Key-only actions in missions: quick turns (the right stick sideways with a quick boost and the\n"
    "# left stick at rest; hold to keep turning), two-stage quick turns and the two-stage quick boost\n"
    "# (the quick boost half pressed for its charge, then fully), the quick boost held half pressed\n"
    "# (press the quick boost key while holding it for the second stage), assault armor (both weapon\n"
    "# switches and overed boost together)\n"
    "quick_turn_left = Z\n"
    "quick_turn_right = X\n"
    "two_stage_turn_left =\n"
    "two_stage_turn_right =\n"
    "two_stage_boost =\n"
    "half_boost =\n"
    "assault_armor =\n";

// The defaults of 0.4.0 and earlier: a [keyboard] section that still holds exactly these is moved
// to the current defaults (a player who changed any key keeps all of them).
const char* const kKeyboardDefaults040 =
    "lstick_up = W\nlstick_down = S\nlstick_left = A\nlstick_right = D\nrstick_up = Num8\nrstick_down = Num5, Num2\n"
    "rstick_left = Num4\nrstick_right = Num6\ncross = Mouse1, Enter\nsquare = Mouse2\nr1 = F, Mouse3\ncircle = R, Backspace\n"
    "triangle = Q\nl2 = Space\nr2 = Shift\nl1 = E\nr3 = C\nl3 = Z\nstart = Escape\nselect = Tab\nup = Up\ndown = Down\n"
    "left = Left\nright = Right\n";

const char* const kMenuHead =
    "[menu]\n"
    "# Keys in the game's menus (where a menu item is highlighted), as in [keyboard]: an input listed\n"
    "# here drives this control in menus; inputs not listed keep their [keyboard] control there. The\n"
    "# mouse points and clicks (left: choose, right: back, wheel: up and down). The same keys work on\n"
    "# the screens without a menu (briefings, the mission report); on the title screen and in movies\n"
    "# the confirm and back keys press Start as well.\n";

const char* const kMenuDefaults =
    "cross = Enter, Space\n"
    "circle = Escape, Backspace\n"
    "start = Tab\n"
    "up = Up, W\n"
    "down = Down, S\n"
    "left = Left, A\n"
    "right = Right, D\n"
    "l1 = Q\n"
    "r1 = E\n";

bool truthy(const std::string& v) { return v == "1" || v == "true" || v == "yes" || v == "on"; }

}  // namespace

std::filesystem::path file_in(const std::filesystem::path& data_dir) { return data_dir / "config" / "settings.ini"; }

const char* default_keyboard_text() { return kKeyboardDefaults; }
const char* default_menu_text() { return kMenuDefaults; }
const char* default_gamepad_text() { return kGamepadDefaults; }

Ini load_or_create(const std::filesystem::path& file, std::vector<std::string>* notes) {
  auto note = [&](const std::string& s) {
    if (notes) notes->push_back(s);
  };
  Ini ini = Ini::load(file);
  bool changed = false;
  std::error_code ec;
  // Layout before the launcher: fps/pacing/fullscreen at the top of settings.ini, bindings and
  // mouse settings in input.ini beside it.
  bool old_layout = !ini.empty() && !ini.has_section("display") &&
                    (ini.get("", "fps") || ini.get("", "pacing") || ini.get("", "fullscreen"));
  if (ini.empty() || old_layout) {
    std::filesystem::path old_input = file.parent_path() / "input.ini";
    std::string keyboard = kKeyboardDefaults;
    std::vector<std::pair<std::string, std::string>> mouse;
    bool imported = false;
    if (std::filesystem::exists(old_input, ec)) {
      try {
        Ini in = Ini::load(old_input);
        if (auto keys = in.entries(""); !keys.empty()) {
          keyboard.clear();
          for (const auto& [k, v] : keys) keyboard += k + " = " + v + "\n";
        }
        mouse = in.entries("mouse");
        imported = true;
      } catch (const std::exception& e) {
        note(std::string("settings: input.ini not imported: ") + e.what());
      }
    }
    Ini fresh = Ini::parse(std::string(kHead) + "\n" + kDisplay + "\n" + kMouse + "\n" + kKeyboardHead + keyboard + "\n" + kMenuHead +
                           kMenuDefaults + "\n" + kGamepadHead + kGamepadDefaults + "\n" + kGame + "\n" + kOnline);
    for (const auto& [k, v] : mouse) fresh.set("mouse", k, v);
    if (old_layout) {
      if (auto v = ini.get("", "fps")) fresh.set("display", "fps", *v);
      if (auto v = ini.get("", "pacing")) fresh.set("display", "pacing", *v);
      if (auto v = ini.get("", "fullscreen")) fresh.set("display", "mode", truthy(*v) ? "borderless" : "windowed");
      try {
        std::filesystem::path kept = file;
        kept += ".migrated";
        write_text(kept, ini.text());
      } catch (const std::exception&) {
      }
      note("settings: fps/pacing/fullscreen migrated from the earlier layout (old file kept as settings.ini.migrated)");
    }
    if (imported) {
      std::filesystem::path done = old_input;
      done += ".migrated";
      try {
        guard_write(done);
        std::filesystem::rename(old_input, done, ec);
      } catch (const std::exception&) {
      }
      note("settings: keyboard bindings and mouse settings imported from input.ini (renamed to input.ini.migrated)");
    }
    if (ini.empty() && !old_layout) note("settings: wrote the defaults to " + file.string());
    ini = std::move(fresh);
    changed = true;
  } else {
    // A file written by the launcher before the game ever ran may lack sections: add them.
    auto add_missing = [&](const char* name, const std::string& text) {
      if (ini.has_section(name)) return;
      Ini d = Ini::parse(text);
      for (const auto& [k, v] : d.entries(name)) ini.set(name, k, v);
      changed = true;
    };
    add_missing("display", kDisplay);
    add_missing("mouse", kMouse);
    add_missing("keyboard", std::string(kKeyboardHead) + kKeyboardDefaults);
    // The keys of 0.4.0 and earlier, never changed: the current default layout's keys (the file's
    // notes stay as they were).
    auto squeeze = [](const std::string& v) {
      std::string s;
      for (char ch : v)
        if (ch != ' ' && ch != '\t') s += char(std::tolower(static_cast<unsigned char>(ch)));
      return s;
    };
    auto map_of = [&](const std::vector<std::pair<std::string, std::string>>& e) {
      std::map<std::string, std::string> m;
      for (const auto& [k, v] : e) m[squeeze(k)] = squeeze(v);
      return m;
    };
    if (map_of(ini.entries("keyboard")) == map_of(Ini::parse(std::string("[keyboard]\n") + kKeyboardDefaults040).entries("keyboard"))) {
      for (const auto& [k, v] : Ini::parse(std::string("[keyboard]\n") + kKeyboardDefaults).entries("keyboard")) ini.set("keyboard", k, v);
      note("settings: the keyboard's default keys of 0.4.0 replaced by the new default layout (no key had been changed)");
      changed = true;
    }
    // Controls added since the file was written (the key-only actions, 0.7.3): their default keys
    // where no other control has them.
    {
      std::set<std::string> used;
      for (const auto& [k, v] : ini.entries("keyboard")) {
        std::istringstream items(v);
        for (std::string item; std::getline(items, item, ',');)
          if (!squeeze(item).empty()) used.insert(squeeze(item));
      }
      for (const auto& [k, v] : Ini::parse(std::string("[keyboard]\n") + kKeyboardDefaults).entries("keyboard")) {
        if (ini.get("keyboard", k)) continue;
        std::string keep;
        std::istringstream items(v);
        for (std::string item; std::getline(items, item, ',');) {
          std::string t = item;
          while (!t.empty() && t.front() == ' ') t.erase(t.begin());
          while (!t.empty() && t.back() == ' ') t.pop_back();
          if (t.empty() || used.count(squeeze(t))) continue;
          keep += (keep.empty() ? "" : ", ") + t;
        }
        ini.set("keyboard", k, keep);
        changed = true;
      }
    }
    // Sections added since the file was written, with their notes, as in a new file: [menu] (menu
    // keys), [game] (0.7.3).
    auto append = [&](const std::string& section) {
      std::string text = ini.text();
      bool blank_end = text.empty() || (text.size() >= 4 && text.compare(text.size() - 4, 4, "\r\n\r\n") == 0);
      ini = Ini::parse(text + (blank_end ? "" : "\r\n") + section);
      changed = true;
    };
    if (!ini.has_section("menu")) append(std::string(kMenuHead) + kMenuDefaults);
    if (!ini.has_section("gamepad")) append(std::string(kGamepadHead) + kGamepadDefaults);
    if (!ini.has_section("game")) append(kGame);
    if (!ini.has_section("online")) append(kOnline);
    if (!ini.get("online", "confirmed")) {
      ini.set("online", "confirmed", "false");
      changed = true;
    }
    // Keys added to [game] since the file was written, with their defaults.
    for (const auto& [k, v] : Ini::parse(kGame).entries("game")) {
      if (ini.get("game", k)) continue;
      ini.set("game", k, v);
      changed = true;
    }
  }
  // Include the notes in existing settings files as well as new ones.
  auto add_display = [&](const char* key, int value, const char* comment) {
    if (ini.get("display", key)) return;
    ini.set("display", key, std::to_string(value), comment);
    changed = true;
  };
  const Display defaults;
  add_display("color_restore", defaults.color_restore, "Put back 0 to 100 percent of the colour the game removes in its last step");
  add_display("haze", defaults.haze, "Keep 0 to 100 percent of each map's haze");
  for (auto key : kDeadzoneKeys) {
    if (ini.get("gamepad", key)) continue;
    ini.set("gamepad", key, "0");
    changed = true;
  }
  constexpr auto zone_note = "# Each dead zone ignores the first 0 to 50 percent of travel from rest on all controllers.";
  if (ini.text().find(zone_note) == std::string::npos) {
    ini.add_line("gamepad", zone_note);
    changed = true;
  }
  constexpr auto mapping_note = "# PC SETTINGS > CONTROLLERS saves each Linux controller setup as mapping.<guid> = <SDL mapping>.";
  if (ini.text().find(mapping_note) == std::string::npos) {
    ini.add_line("gamepad", mapping_note);
    changed = true;
  }
  constexpr auto menu_note = "# menu.<guid> = a:b1,dpup:h0.4, sets only menu choices. Other controls keep unused mission inputs.";
  if (ini.text().find(menu_note) == std::string::npos) {
    ini.add_line("gamepad", menu_note);
    changed = true;
  }
  constexpr auto glyph_note = "# BUTTON PICTURES: glyphs.<guid> = auto | playstation | xbox | nintendo | numbers";
  if (ini.text().find(glyph_note) == std::string::npos) {
    ini.add_line("gamepad", glyph_note);
    changed = true;
  }
  if (changed) {
    try {
      ini.save(file);
    } catch (const std::exception& e) {
      note(std::string("settings: not saved: ") + e.what());
    }
  }
  return ini;
}

Display read_display(const Ini& ini) {
  Display d;
  std::string fps = ini.get_or("display", "fps", "60");
  if (fps == "display") d.fps = 0;
  else if (fps == "uncapped") d.fps = kFpsUncapped;
  else if (double v = std::atof(fps.c_str()); v >= 30 && v <= 1000) d.fps = v;
  std::string pacing = ini.get_or("display", "pacing", "auto");
  if (pacing == "auto" || pacing == "display" || pacing == "clock") d.pacing = pacing;
  std::string mode = ini.get_or("display", "mode", "windowed");
  d.mode = mode == "borderless" ? Mode::Borderless : mode == "fullscreen" ? Mode::Fullscreen : Mode::Windowed;
  std::string fs = ini.get_or("display", "fullscreen_mode", "desktop");
  int fw = 0, fh = 0, hz = 0;
  if (std::sscanf(fs.c_str(), "%dx%d@%d", &fw, &fh, &hz) >= 2 && fw >= 640 && fh >= 360 && fw <= 16384 && fh <= 16384) {
    d.fs_width = fw;
    d.fs_height = fh;
    d.fs_hz = hz > 0 && hz <= 1000 ? hz : 0;
  }
  if (int v = std::atoi(ini.get_or("display", "render_scale", "100").c_str()); v >= kRenderScaleMin && v <= kRenderScaleMax)
    d.render_scale = v;
  d.monitor = ini.get_or("display", "monitor", "");
  if (std::string g = ini.get_or("display", "grade", "off"); grade_known(g)) d.grade = g;
  if (int v = std::atoi(ini.get_or("display", "grade_strength", "100").c_str()); v >= 0 && v <= 100) d.grade_strength = v;
  auto percent = [&](const char* key, int& value) {
    auto text = ini.get("display", key);
    if (!text) return;
    int v;
    auto [end, error] = std::from_chars(text->data(), text->data() + text->size(), v);
    if (error == std::errc{} && end == text->data() + text->size() && v >= 0 && v <= 100) value = v;
  };
  percent("color_restore", d.color_restore);
  percent("haze", d.haze);
  std::string win = ini.get_or("display", "window", "1280x720");
  int w = 0, h = 0;
  if (std::sscanf(win.c_str(), "%dx%d", &w, &h) == 2 && w >= 640 && h >= 360 && w <= 16384 && h <= 16384) {
    d.width = w;
    d.height = h;
  }
  return d;
}

void write_display(Ini& ini, const Display& d) {
  ini.set("display", "fps", fps_text(d.fps));
  ini.set("display", "pacing", d.pacing);
  ini.set("display", "mode", mode_name(d.mode));
  ini.set("display", "window", strprintf("%dx%d", d.width, d.height));
  ini.set("display", "fullscreen_mode", fullscreen_text(d));
  ini.set("display", "render_scale", std::to_string(d.render_scale));
  ini.set("display", "monitor", d.monitor);
  ini.set("display", "grade", d.grade);
  ini.set("display", "grade_strength", std::to_string(d.grade_strength));
  ini.set("display", "color_restore", std::to_string(d.color_restore));
  ini.set("display", "haze", std::to_string(d.haze));
}

bool grade_known(const std::string& name) { return name == "off" || name == "horizon" || name == "ember" || name == "clarity"; }

const char* mode_name(Mode m) { return m == Mode::Borderless ? "borderless" : m == Mode::Fullscreen ? "fullscreen" : "windowed"; }

std::string fullscreen_text(const Display& d) {
  if (!d.fs_width) return "desktop";
  return d.fs_hz ? strprintf("%dx%d@%d", d.fs_width, d.fs_height, d.fs_hz) : strprintf("%dx%d", d.fs_width, d.fs_height);
}

const std::vector<FpsChoice>& fps_choices() {
  static const std::vector<FpsChoice> v = {
      {30, "30"}, {60, "60"}, {120, "120"}, {144, "144"}, {0, "Display refresh rate"}, {kFpsUncapped, "Uncapped"},
  };
  return v;
}

std::string fps_text(double fps) {
  if (fps < 0) return "uncapped";
  if (fps == 0) return "display";
  return std::fabs(fps - std::round(fps)) < 1e-6 ? strprintf("%.0f", fps) : strprintf("%.2f", fps);
}

const std::vector<Size>& window_sizes() {
  static const std::vector<Size> v = {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3200, 1800}, {3840, 2160}};
  return v;
}

Game read_game(const Ini& ini) {
  Game g;
  g.arena_ai_fixes = truthy(ini.get_or("game", "arena_ai_fixes", g.arena_ai_fixes ? "true" : "false"));
  g.skip_intro = truthy(ini.get_or("game", "skip_intro", g.skip_intro ? "true" : "false"));
  g.key_guide = truthy(ini.get_or("game", "key_guide", g.key_guide ? "true" : "false"));
  return g;
}

int online_port(std::string_view text) {
  if (text.empty() || text.size() > 5) return 0;
  int port = 0;
  auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), port);
  return error == std::errc{} && end == text.data() + text.size() && port >= 1024 && port <= 65535 ? port : 0;
}

Online read_online(const Ini& ini) {
  Online o;
  o.enabled = truthy(ini.get_or("online", "enabled", "false"));
  o.confirmed = truthy(ini.get_or("online", "confirmed", "false"));
  o.name = ini.get_or("online", "name", "");
  if (int p = online_port(ini.get_or("online", "port", ""))) o.port = p;
  o.bind = ini.get_or("online", "bind", "");
  o.lan = truthy(ini.get_or("online", "lan", "true"));
  std::istringstream items(ini.get_or("online", "peers", ""));
  for (std::string item; std::getline(items, item, ',');) {
    while (!item.empty() && std::isspace(static_cast<unsigned char>(item.front()))) item.erase(item.begin());
    while (!item.empty() && std::isspace(static_cast<unsigned char>(item.back()))) item.pop_back();
    if (!item.empty()) o.peers.push_back(item);
  }
  return o;
}

void write_online(Ini& ini, const Online& o) {
  std::string players;
  for (const auto& p : o.peers) players += (players.empty() ? "" : ", ") + p;
  ini.set("online", "enabled", o.enabled ? "true" : "false");
  ini.set("online", "confirmed", o.confirmed ? "true" : "false");
  ini.set("online", "name", o.name);
  ini.set("online", "port", std::to_string(o.port));
  ini.set("online", "bind", o.bind);
  ini.set("online", "peers", players);
  ini.set("online", "lan", o.lan ? "true" : "false");
}

void write_game(Ini& ini, const Game& g) {
  ini.set("game", "arena_ai_fixes", g.arena_ai_fixes ? "true" : "false");
  ini.set("game", "skip_intro", g.skip_intro ? "true" : "false");
  ini.set("game", "key_guide", g.key_guide ? "true" : "false");
}

}  // namespace acfa::settings
