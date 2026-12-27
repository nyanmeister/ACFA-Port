// The shared settings file of the launcher and the game (<data>\config\settings.ini): display
// settings, mouse settings and keyboard bindings. Both sides change single values in place
// (acfa::Ini), so neither overwrites what the other set. Older layouts are migrated on load:
// top-level fps/pacing/fullscreen keys (settings.ini before the launcher) and input.ini beside
// it (bindings and mouse settings), which is renamed to input.ini.migrated afterwards.
#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "common/ini.h"

namespace acfa::settings {

std::filesystem::path file_in(const std::filesystem::path& data_dir);  // <data>\config\settings.ini

// Loads `file`, migrating older layouts and adding missing sections with their defaults; when
// anything was added or migrated the result is saved. Notes describe what happened (for logs).
Ini load_or_create(const std::filesystem::path& file, std::vector<std::string>* notes);

// The default [keyboard] lines (the game's SIMPLE layout), shared with the runtime's bindings.
const char* default_keyboard_text();
const char* default_menu_text();  // [menu]: keys in the game's menus
const char* default_gamepad_text();  // [gamepad]: the controller's buttons (each on its own control)
inline constexpr const char* kDeadzoneKeys[] = {
    "deadzone.leftx", "deadzone.lefty", "deadzone.rightx", "deadzone.righty", "deadzone.l2", "deadzone.r2"};

enum class Mode { Windowed, Fullscreen, Borderless };
const char* mode_name(Mode m);  // as in the file: windowed, fullscreen, borderless

struct Display {
  double fps = 60;              // frame rate target in missions; 0 = the display's refresh rate, kFpsUncapped
  std::string pacing = "auto";  // auto | display | clock
  Mode mode = Mode::Borderless;  // fullscreen: exclusive, in the display mode below; borderless: the monitor as it is
  int width = 1280, height = 720;  // window client size (windowed)
  int fs_width = 0, fs_height = 0, fs_hz = 0;  // fullscreen display mode (0: the desktop's resolution / refresh rate)
  // The game renders at the output resolution (the 16:9 picture's size in the window or on the
  // screen) times this percentage: 100 = the output's own pixels.
  int render_scale = 100;
  std::string monitor;  // fullscreen / borderless / the window's monitor: its device name ("" = the primary)
  // Colour grade on the finished picture (gpu/d3d11_device.cpp): off = the game's own colours.
  std::string grade = "off";  // off | horizon | ember | clarity
  int grade_strength = 100;   // percent of the grade's full effect, 0 to 100
  int color_restore = 0;      // percent of the colour removed by the game to put back
  int haze = 100;             // percent of the map's haze to keep
};
bool grade_known(const std::string& name);
constexpr int kRenderScaleMin = 50, kRenderScaleMax = 200;
Display read_display(const Ini& ini);
void write_display(Ini& ini, const Display& d);
std::string fullscreen_text(const Display& d);  // "desktop", "1920x1080@60"

// Frame rate choices offered by the launcher and the PC SETTINGS screen, in display order: only
// rates checked by game execution (movement, turn rate and fire rate in a mission match 60 fps;
// docs/STATUS.md). A rate set in the file by hand is shown as untested.
constexpr double kFpsUncapped = -1;  // no frame rate limit in missions
struct FpsChoice {
  double fps;  // 0 = display refresh, kFpsUncapped
  const char* label;
};
const std::vector<FpsChoice>& fps_choices();
std::string fps_text(double fps);  // "60", "display", "uncapped"

// Window sizes offered for windowed mode.
struct Size {
  int w, h;
};
const std::vector<Size>& window_sizes();

// [game]: changes to the game itself that the player can turn off.
struct Game {
  // The ORDER MATCH AI scripts' slips corrected when they are loaded (runtime game/script_fixes.h);
  // on by default (user decision 2026-10-24).
  bool arena_ai_fixes = true;
  // The boot sequence (the save notice, the rating text, the two logos, the opening and title
  // movies) passes without the player, up to the title screen (runtime game/intro_skip.h); on by
  // default (asked 2026-12-25).
  bool skip_intro = true;
  bool key_guide = true;  // menu guides show the inputs of the last device used
};
Game read_game(const Ini& ini);
void write_game(Ini& ini, const Game& g);

// [online]: play with other copies of this port (runtime online/online.h). Off unless enabled.
struct Online {
  bool enabled = false;
  std::string name;  // shown to other players; empty uses Lynx
  int port = 3658;   // local UDP port, and the default port of the peers
  std::string bind;  // local address ("" = every interface)
  std::vector<std::string> peers;  // the other players' addresses
  bool lan = true;   // search the local network too
  bool confirmed = false;  // the player accepted the one-time question in PC SETTINGS

  std::string player_name() const { return name.empty() ? "Lynx" : name; }
};
int online_port(std::string_view text);  // 0 outside the range 1024-65535
Online read_online(const Ini& ini);
void write_online(Ini& ini, const Online& o);

}  // namespace acfa::settings
