// The shared settings file at run time (common/settings_file.h): loaded at startup, changed by
// the PC SETTINGS screen (ui/overlay.h) and the window's own keys (F11 / Alt+Enter, resizing),
// saved after each change. Online settings apply at the next start.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "common/settings_file.h"

namespace rt::keyguide { enum class Glyphs; }

namespace rt::settings {

// Loads (or creates/migrates) the file; notes are for the log, which may not be open yet.
void init(const std::string& file, std::vector<std::string>* notes);
// Safe mode (launcher option, --safe-mode): this run uses the default display settings in a
// 1280x720 window (60 fps, render scale 100 %, the primary monitor); the file keeps its values
// unless the player changes them in PC SETTINGS.
void use_safe_display();
const std::string& file();

acfa::settings::Display display();
// Each applies the change to the running game and saves the file.
void set_fps(double fps);  // 0: the display's refresh rate
void set_mode(acfa::settings::Mode m);
void set_window_size(int w, int h);
void set_fullscreen_mode(int w, int h, int hz);  // 0, 0, 0: the desktop's
void set_render_scale(int percent);  // the renderer picks it up at the next frame
void set_grade(const std::string& name);
void set_grade_strength(int percent);
void set_color_restore(int percent);
void set_haze(int percent);
// Presenting thread: the initial choice (including command line overrides), then only changes.
bool take_grade_change(std::string& name, int& percent);
void set_monitor(const std::string& device);  // moves the game there (exclusive fullscreen: re-entered there)
// F11 / Alt+Enter: windowed <-> the last fullscreen kind (borderless at first).
void toggle_fullscreen();
// Window thread: the window takes the configured mode (at startup; after exclusive fullscreen
// was left on the presenting thread).
void apply_window_mode();
// The user resized the window: saved, nothing to apply.
void note_window_size(int w, int h);
// Keyboard bindings or mouse settings changed (bindings.h): saved.
void save_bindings();
// [game]: optional changes to the game (the ORDER MATCH AI fixes take effect when a match loads
// its scripts).
acfa::settings::Game game();
void set_game(const acfa::settings::Game& g);
acfa::settings::Online online();  // [online] for the next start
bool set_online(const acfa::settings::Online& o);  // false if the change could not be saved
// [gamepad] background: controllers drive the game while another window has the focus.
void set_pad_background(bool on);
void set_settings_combo(bool on);
bool set_deadzone(size_t axis, int percent);  // index in kDeadzoneKeys
// Each part can be absent independently. Save both in one update.
struct PadMapping {
  std::string mapping, menu;
};
std::map<std::string, PadMapping> take_pad_mappings();
bool save_pad_mapping(const std::string& guid, const PadMapping& pad);
// Independent of both layouts, including when a setup is forgotten.
keyguide::Glyphs pad_glyphs(const std::string& guid);
bool set_pad_glyphs(const std::string& guid, keyguide::Glyphs choice);

}  // namespace rt::settings
