#include "runtime/settings.h"

#include <algorithm>
#include <atomic>
#include <mutex>

#include "common/ini.h"
#include "runtime/bindings.h"
#include "runtime/config.h"
#include "runtime/gpu/d3d11_device.h"
#include "runtime/gpu/window.h"
#include "runtime/key_guide.h"
#include "runtime/log.h"

namespace rt::settings {
namespace {

using acfa::settings::Mode;

std::mutex g_mu;  // settings, the live grade and the file; never held while calling into the window
std::atomic<bool> g_grade_changed{true};
std::string g_file;
acfa::settings::Display g_display;
acfa::settings::Game g_game;
acfa::settings::Online g_online;
std::map<std::string, PadMapping> g_pad_mappings;
std::map<std::string, keyguide::Glyphs> g_glyphs;
Mode g_last_full = Mode::Borderless;  // what F11 / Alt+Enter switch to from a window

// Re-reads the file (it may have been edited since), changes the given values and saves it.
template <class F>
bool update_file(F&& change) {
  if (g_file.empty()) return false;
  try {
    acfa::Ini ini = acfa::Ini::load(g_file);
    change(ini);
    ini.save(g_file);
    return true;
  } catch (const std::exception& e) {
    LOG_W("settings", "not saved: %s", e.what());
    return false;
  }
}

}  // namespace

void init(const std::string& file, std::vector<std::string>* notes) {
  std::lock_guard lk(g_mu);
  g_file = file;
  acfa::Ini ini = acfa::settings::load_or_create(file, notes);
  g_display = acfa::settings::read_display(ini);
  if (g_display.mode != Mode::Windowed) g_last_full = g_display.mode;
  g_game = acfa::settings::read_game(ini);
  g_online = acfa::settings::read_online(ini);
  // The bindings reader expects PS3 controls. Take the device mappings out of its copy.
  g_pad_mappings.clear();
  g_glyphs.clear();
  for (const auto& [key, value] : ini.entries("gamepad")) {
    if (key.starts_with("mapping.")) g_pad_mappings[key.substr(8)].mapping = value;
    else if (key.starts_with("menu.")) g_pad_mappings[key.substr(5)].menu = value;
    else if (key.starts_with("glyphs.")) {
      auto it = std::ranges::find(keyguide::glyph_names, value);
      if (it == std::end(keyguide::glyph_names)) LOG_W("settings", "ignoring invalid [gamepad] %s", key.c_str());
      else g_glyphs[key.substr(7)] = keyguide::Glyphs(it - keyguide::glyph_names);
    } else continue;
    ini.remove("gamepad", key);
  }
  bindings::load(ini);
  LOG_I("settings", "ORDER MATCH AI fixes %s; skip intro %s", g_game.arena_ai_fixes ? "on" : "off (scripts as on the console)",
        g_game.skip_intro ? "on" : "off");
}

void use_safe_display() {
  std::lock_guard lk(g_mu);
  g_display = acfa::settings::Display{};
  g_display.mode = Mode::Windowed;
}

const std::string& file() { return g_file; }

acfa::settings::Display display() {
  std::lock_guard lk(g_mu);
  return g_display;
}

acfa::settings::Online online() {
  std::lock_guard lk(g_mu);
  return g_online;
}

bool set_online(const acfa::settings::Online& o) {
  {
    std::lock_guard lk(g_mu);
    if (!update_file([&](acfa::Ini& ini) { acfa::settings::write_online(ini, o); })) return false;
    g_online = o;
  }
  LOG_I("settings", "online play %s, name '%s', UDP port %d, local search %s, %zu players",
        o.enabled ? "on" : "off", o.player_name().c_str(), o.port, o.lan ? "on" : "off", o.peers.size());
  return true;
}

acfa::settings::Game game() {
  std::lock_guard lk(g_mu);
  return g_game;
}

void set_game(const acfa::settings::Game& g) {
  acfa::settings::Game was;
  {
    std::lock_guard lk(g_mu);
    was = g_game;
    g_game = g;
    update_file([&](acfa::Ini& ini) { acfa::settings::write_game(ini, g); });
  }
  if (g.arena_ai_fixes != was.arena_ai_fixes)
    LOG_I("settings", "ORDER MATCH AI fixes %s (from the next match on)", g.arena_ai_fixes ? "on" : "off");
  if (g.skip_intro != was.skip_intro) LOG_I("settings", "skip intro %s (from the next start on)", g.skip_intro ? "on" : "off");
}

std::map<std::string, PadMapping> take_pad_mappings() {
  std::lock_guard lk(g_mu);
  return std::move(g_pad_mappings);
}

bool save_pad_mapping(const std::string& guid, const PadMapping& pad) {
  std::lock_guard lk(g_mu);
  return update_file([&](acfa::Ini& ini) {
    if (pad.mapping.empty()) ini.remove("gamepad", "mapping." + guid);
    else ini.set("gamepad", "mapping." + guid, pad.mapping);
    if (pad.menu.empty()) ini.remove("gamepad", "menu." + guid);
    else ini.set("gamepad", "menu." + guid, pad.menu);
  });
}

keyguide::Glyphs pad_glyphs(const std::string& guid) {
  std::lock_guard lk(g_mu);
  auto it = g_glyphs.find(guid);
  return it == g_glyphs.end() ? keyguide::Glyphs::Auto : it->second;
}

bool set_pad_glyphs(const std::string& guid, keyguide::Glyphs choice) {
  std::lock_guard lk(g_mu);
  if (guid.empty() || size_t(choice) >= std::size(keyguide::glyph_names)) return false;
  if (!update_file([&](acfa::Ini& ini) {
    ini.set("gamepad", "glyphs." + guid, std::string(keyguide::glyph_names[size_t(choice)]));
  })) return false;
  g_glyphs[guid] = choice;
  return true;
}

bool set_deadzone(size_t axis, int percent) {
  std::lock_guard lk(g_mu);
  auto input = bindings::kPadAxes[axis];
  bindings::set_deadzone(input, percent);
  return update_file([&](acfa::Ini& ini) {
    ini.set("gamepad", acfa::settings::kDeadzoneKeys[axis], std::to_string(bindings::deadzone(input)));
  });
}

void set_pad_background(bool on) {
  cfg().pad_background = on;
  {
    std::lock_guard lk(g_mu);
    update_file([&](acfa::Ini& ini) { ini.set("gamepad", "background", on ? "true" : "false"); });
  }
  LOG_I("settings", "controllers in the background %s", on ? "on" : "off");
}

void set_settings_combo(bool on) {
  cfg().settings_combo = on;
  std::lock_guard lk(g_mu);
  update_file([&](acfa::Ini& ini) { ini.set("gamepad", "settings_combo", on ? "on" : "off"); });
}

void set_fps(double fps) {
  cfg().fps = fps;
  {
    std::lock_guard lk(g_mu);
    g_display.fps = fps;
    update_file([&](acfa::Ini& ini) { ini.set("display", "fps", acfa::settings::fps_text(fps)); });
  }
  LOG_I("settings", "frame rate %s", acfa::settings::fps_text(fps).c_str());
}

void set_mode(Mode m) {
  acfa::settings::Display d;
  {
    std::lock_guard lk(g_mu);
    if (m != Mode::Windowed) g_last_full = m;
    g_display.mode = m;
    d = g_display;
    update_file([&](acfa::Ini& ini) { ini.set("display", "mode", acfa::settings::mode_name(m)); });
  }
  LOG_I("settings", "display mode %s", acfa::settings::mode_name(m));
  if (m == Mode::Fullscreen) {
    gpu::window_set_fullscreen(false);  // DXGI takes the window as it is
    gpu::request_exclusive(true, u32(d.fs_width), u32(d.fs_height), u32(d.fs_hz));
  } else if (gpu::exclusive_active()) {
    gpu::request_exclusive(false);  // the window then applies its mode (apply_window_mode)
  } else {
    gpu::request_exclusive(false);
    gpu::window_set_fullscreen(m == Mode::Borderless);
  }
}

void set_window_size(int w, int h) {
  {
    std::lock_guard lk(g_mu);
    g_display.width = w;
    g_display.height = h;
    update_file([&](acfa::Ini& ini) { ini.set("display", "window", acfa::strprintf("%dx%d", w, h)); });
  }
  gpu::window_set_client_size(w, h);  // a window not shown as one keeps the size for later
  LOG_I("settings", "window size %dx%d", w, h);
}

void set_fullscreen_mode(int w, int h, int hz) {
  acfa::settings::Display d;
  {
    std::lock_guard lk(g_mu);
    g_display.fs_width = w;
    g_display.fs_height = h;
    g_display.fs_hz = hz;
    d = g_display;
    update_file([&](acfa::Ini& ini) { ini.set("display", "fullscreen_mode", acfa::settings::fullscreen_text(d)); });
  }
  if (d.mode == Mode::Fullscreen) gpu::request_exclusive(true, u32(w), u32(h), u32(hz));
  LOG_I("settings", "fullscreen mode %s", acfa::settings::fullscreen_text(d).c_str());
}

void set_render_scale(int percent) {
  percent = std::clamp(percent, acfa::settings::kRenderScaleMin, acfa::settings::kRenderScaleMax);
  {
    std::lock_guard lk(g_mu);
    g_display.render_scale = percent;
    update_file([&](acfa::Ini& ini) { ini.set("display", "render_scale", std::to_string(percent)); });
  }
  LOG_I("settings", "render scale %d%%", percent);
}

void set_grade(const std::string& name) {
  if (!acfa::settings::grade_known(name)) return;
  {
    std::lock_guard lk(g_mu);
    cfg().grade = g_display.grade = name;
    update_file([&](acfa::Ini& ini) { ini.set("display", "grade", name); });
    g_grade_changed = true;
  }
  LOG_I("settings", "colour grade %s", name.c_str());
}

void set_grade_strength(int percent) {
  percent = std::clamp(percent, 0, 100);
  {
    std::lock_guard lk(g_mu);
    cfg().grade_strength = g_display.grade_strength = percent;
    update_file([&](acfa::Ini& ini) { ini.set("display", "grade_strength", std::to_string(percent)); });
    g_grade_changed = true;
  }
  LOG_I("settings", "grade strength %d%%", percent);
}

void set_color_restore(int percent) {
  percent = std::clamp(percent, 0, 100);
  {
    std::lock_guard lk(g_mu);
    cfg().color_restore = g_display.color_restore = percent;
    update_file([&](acfa::Ini& ini) { ini.set("display", "color_restore", std::to_string(percent)); });
  }
  LOG_I("settings", "game colour %d%%", percent);
}

void set_haze(int percent) {
  percent = std::clamp(percent, 0, 100);
  {
    std::lock_guard lk(g_mu);
    cfg().haze = g_display.haze = percent;
    update_file([&](acfa::Ini& ini) { ini.set("display", "haze", std::to_string(percent)); });
  }
  LOG_I("settings", "game haze %d%%", percent);
}

bool take_grade_change(std::string& name, int& percent) {
  if (!g_grade_changed.load()) return false;
  std::lock_guard lk(g_mu);
  name = cfg().grade;
  percent = cfg().grade_strength;
  g_grade_changed = false;
  return true;
}

void set_monitor(const std::string& device) {
  acfa::settings::Display d;
  {
    std::lock_guard lk(g_mu);
    if (g_display.monitor == device) return;
    g_display.monitor = device;
    g_display.fs_width = g_display.fs_height = g_display.fs_hz = 0;  // the new monitor's desktop mode
    d = g_display;
    update_file([&](acfa::Ini& ini) {
      ini.set("display", "monitor", device);
      ini.set("display", "fullscreen_mode", acfa::settings::fullscreen_text(d));
    });
  }
  LOG_I("settings", "monitor %s", device.empty() ? "primary" : device.c_str());
  if (d.mode == Mode::Fullscreen && gpu::exclusive_active()) {
    gpu::request_exclusive(false);  // leaves exclusive mode; apply_window_mode re-enters it on the new monitor
  } else {
    gpu::window_move_to_monitor(device);
  }
}

void toggle_fullscreen() {
  Mode now, next;
  {
    std::lock_guard lk(g_mu);
    now = g_display.mode;
    next = now == Mode::Windowed ? g_last_full : Mode::Windowed;
  }
  set_mode(next);
}

void apply_window_mode() {
  acfa::settings::Display cur = display();
  Mode m = cur.mode;
  gpu::window_move_to_monitor(cur.monitor);
  if (m == Mode::Fullscreen) {  // exclusive fullscreen left for another monitor: entered again there
    if (!gpu::exclusive_active()) gpu::request_exclusive(true, u32(cur.fs_width), u32(cur.fs_height), u32(cur.fs_hz));
    return;
  }
  gpu::window_set_fullscreen(m == Mode::Borderless);
  if (m == Mode::Windowed) {
    acfa::settings::Display d = display();
    gpu::window_set_client_size(d.width, d.height);
  }
}

void note_window_size(int w, int h) {
  std::lock_guard lk(g_mu);
  if (g_display.width == w && g_display.height == h) return;
  g_display.width = w;
  g_display.height = h;
  update_file([&](acfa::Ini& ini) { ini.set("display", "window", acfa::strprintf("%dx%d", w, h)); });
}

void save_bindings() {
  std::lock_guard lk(g_mu);
  update_file([](acfa::Ini& ini) { bindings::store(ini); });
}

}  // namespace rt::settings
