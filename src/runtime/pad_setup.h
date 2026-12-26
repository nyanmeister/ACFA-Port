// Raw joystick samples and the in-game setup, independent of the device reader.
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "runtime/bindings.h"

namespace rt::pads {

struct RawState {
  std::vector<int16_t> axes;
  std::vector<uint8_t> buttons, hats;  // hat bits clockwise from up: 1, 2, 4, 8

  // The readout has one signal per axis, button and individual hat direction.
  size_t button(size_t n) const { return axes.size() + n; }
  size_t hat(size_t n, int dir) const { return button(buttons.size()) + 4 * n + dir; }
  size_t signals() const { return hat(hats.size(), 0); }
};

inline constexpr int kRelease = 5000;
struct RawUse {
  // Buttons and hat directions use the positive side. A whole axis owns both.
  bindings::PadInput target[2] = {bindings::kPadInputCount, bindings::kPadInputCount};
  int rest = 0;
  bool reversed = false;
  bool conflict = false;
};

// Compare both meanings of the same sample at a transition. Sticks have no down bit.
class ContextGuard {
 public:
  bool needs_menu(bool menus) const { return menus || menus_; }
  uint32_t blocked(bool menus, uint32_t mission_down, uint32_t menu_down);

 private:
  bool started_ = false, menus_ = false;
  uint32_t blocked_ = 0;
};

class Setup {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr int count = 20;
  enum class Kind { None, Empty, Button, Hat, Half, Full };  // SDL can explicitly leave a field empty
  struct Input {
    Kind kind = Kind::None;
    int index = 0;
    int direction = 0;  // hat mask or sign of the movement
    bool reversed = false;
    bool assigned() const { return kind != Kind::None && kind != Kind::Empty; }
    bool parse(std::string_view value);
    bool overlaps(Input other) const;
    std::string describe() const;
    // One raw sample in SDL units, before XInput conversion.
    int16_t value(int step, int raw) const;
  };
  using Layout = std::array<Input, count>;
  explicit Setup(const RawState& raw);
  Setup(const RawState& raw, std::string_view guid, std::string_view mapping, std::string_view menu = {});
  const Layout& mission() const { return answers_; }
  Layout menu_layout() const;
  Layout shown() const { return menus_ ? menu_layout() : answers_; }
  bool has_choice(int step) const { return menu_[step].assigned(); }
  std::string menu_fields() const;
  bool in_menus() const { return menus_; }
  void toggle_view();
  void clear_menu();
  bool mission_changed() const { return mission_changed_; }
  void sample(const RawState& raw, Clock::time_point now);
  void skip(const RawState& raw);
  void back(const RawState& raw);
  void edit(int step, const RawState& raw);
  void cancel_edit();
  void clear(int step);
  void ask_all(const RawState& raw);
  const std::vector<int>& moved_from() const { return moved_from_; }
  bool editing() const { return editing_; }
  int step() const { return step_; }
  bool done() const { return step_ == count; }
  bool has_answers() const;
  bool releasing() const { return releasing_; }
  int duplicate() const { return duplicate_; }  // index of the earlier answer, or -1
  static const char* label(int step);
  static bindings::PadInput input(int step);
  static bindings::PadInput input_for_field(std::string_view field);
  std::string hint() const;
  int rest(size_t axis) const { return axis < rest_.size() ? rest_[axis] : 0; }
  std::string describe(int step) const { return shown()[step].describe(); }
  void uses(const RawState& raw, std::vector<RawUse>& out) const;
  // Empty until review, or if there are no fields to save.
  std::string mapping(const std::string& guid, std::string name) const;

 private:
  Layout answers_{}, menu_{};
  bool menus_ = false, mission_changed_ = true;
  std::string extras_;  // SDL fields outside the questions, in source order
  std::vector<int> moved_from_;
  std::vector<int16_t> rest_;
  int step_ = 0, duplicate_ = -1;
  bool releasing_ = false, editing_ = false;
  Input pending_;
  Clock::time_point moved_;
  void choose(Input input);
  void ask(int step, const RawState& raw);
  bool whole_axis(size_t axis) const;
};

}  // namespace rt::pads
