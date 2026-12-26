// The game's menu guides, captured with the picture on the RSX FIFO thread.
#pragma once
#include <string>
#include <vector>

namespace rt::game {

struct GuideRow {
  std::u16string glyphs;
  std::string description;
  bool empty() const { return glyphs.empty() && description.empty(); }
};

struct Guides {
  std::vector<GuideRow> panel, strip;  // empty if hidden or drawn by the game
  float panel_opacity = 1;
  bool panel_visible() const { return panel_opacity > 0 && !panel.empty(); }
  bool visible() const { return panel_visible() || !strip.empty(); }
};

Guides guides_for_frame();

}  // namespace rt::game
