#include "runtime/game/key_guide.h"

#include <filesystem>
#include <mutex>
#include <optional>

#include "ppu/ppu_recomp.h"
#include "runtime/key_guide.h"
#include "runtime/memory.h"
#include "runtime/rsx/rsx.h"
#include "runtime/settings.h"

namespace rt::game {
namespace {

constexpr u32 kPanel = 0x01210310, kStrip = 0x012102b0, kShown = 0x154;
constexpr u32 kPanelClock = 0x100, kPanelDirection = 0x108;
struct Dialog {
  u32 address = 0;
  bool hidden = false;  // we passed empty strings to the game's setters
  std::vector<GuideRow> rows;
};
std::mutex g_mu;
Dialog g_panel, g_strip;
std::optional<u64> g_open;

bool valid(u32 a, u32 size = 4) { return a >= 0x10000 && !(a & 3) && vm::committed(a, size); }

// Only a checked zero can stand in for the whole string. A string may end at a page boundary.
bool read_string(u32& address, size_t limit, std::u16string& out) {
  if (address < 0x10000 || (address & 1)) return false;
  for (size_t i = 0; i < limit; ++i) {
    if (!vm::committed(address, 2)) return false;
    char16_t unit = ppu::r16(address);
    if (!unit) return true;
    out.push_back(unit);
    if (address == 0xfffffffe) return false;
    address += 2;
  }
  return false;
}

void capture(ppu::Ctx& ctx) {
  u32 helper = u32(ctx.r[3]), i = u32(ctx.r[4]);
  if (!valid(helper, 8)) return;
  u32 dialog = ppu::r32(helper + 4);
  if (!valid(dialog)) return;
  u32 vt = ppu::r32(dialog);
  if (vt != kPanel && vt != kStrip) return;
  // The builder also clears one past the last displayed pair. Leave that call alone.
  if (i >= (vt == kPanel ? 14u : 5u)) return;

  u32 icons = u32(ctx.r[5]), text = u32(ctx.r[6]);
  GuideRow row;
  std::u16string description;
  bool enabled = settings::game().key_guide;
  bool hide = enabled && read_string(icons, 33, row.glyphs) && read_string(text, 80, description);
  if (hide) {
    try {
      auto bytes = std::filesystem::path(description).u8string();
      row.description.assign(bytes.begin(), bytes.end());
    } catch (const std::filesystem::filesystem_error&) {
      hide = false;
    }
  }

  std::lock_guard lock(g_mu);
  Dialog& d = vt == kPanel ? g_panel : g_strip;
  if (d.address != dialog || !enabled || (hide && i == 0 && row.empty())) d.rows.clear();
  d.address = dialog;
  // An unreadable pair stays with the game. Preserve every other pair we already hid.
  if (hide && !row.empty()) {
    if (d.rows.size() <= i) d.rows.resize(i + 1);
    d.rows[i] = std::move(row);
  } else if (i < d.rows.size()) {
    d.rows[i] = {};
    while (!d.rows.empty() && d.rows.back().empty()) d.rows.pop_back();
  }
  d.hidden = hide || !d.rows.empty();
  if (!hide) return;
  ctx.r[5] = icons;
  ctx.r[6] = text;
}

}  // namespace

Guides guides_for_frame() {
  // rsx::do_flip increments flips() AFTER present_buffer. Sample here, before Recorder::call
  // queues the picture: by the time Present runs the FIFO can be a frame ahead. The guest draw
  // can straddle the counter increment, so accept this flip or the preceding one. That bridges
  // a one-flip gap and expires after one missed draw, even at 30 Hz or during a stall. Vblanks
  // (up to 60 Hz outside missions) and wall time need not count rendered pictures.
  std::lock_guard lock(g_mu);
  Guides frame;
  if (g_panel.hidden && g_open && rsx::flips() - *g_open <= 1) {
    u32 panel = g_panel.address;
    if (valid(panel, kPanelDirection + 4) && ppu::r32(panel) == kPanel)
      frame.panel_opacity = keyguide::panel_opacity(ppu::rf64(panel + kPanelClock), ppu::rf32(panel + kPanelDirection));
    if (frame.panel_opacity > 0) frame.panel = g_panel.rows;
  }
  u32 a = g_strip.address;
  if (g_strip.hidden && valid(a, kShown + 4) && ppu::r32(a) == kStrip && ppu::r32(a + kShown) == 1)
    frame.strip = g_strip.rows;
  return frame;
}

}  // namespace rt::game

namespace ppu {

void hook_key_guide_row(Ctx& ctx, void (*orig)(Ctx&)) {
  rt::game::capture(ctx);
  orig(ctx);
}

void hook_key_guide_open(Ctx& ctx, void (*orig)(Ctx&)) {
  {
    std::lock_guard lock(rt::game::g_mu);
    rt::game::g_open = rt::rsx::flips();
  }
  orig(ctx);
}

}  // namespace ppu
