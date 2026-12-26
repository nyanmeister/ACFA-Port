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
};

class Setup {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr int count = 20;
  explicit Setup(const RawState& raw);
  void sample(const RawState& raw, Clock::time_point now);
  void skip(const RawState& raw);
  void back(const RawState& raw);
  int step() const { return step_; }
  bool done() const { return step_ == count; }
  bool releasing() const { return releasing_; }
  int duplicate() const { return duplicate_; }  // index of the earlier answer, or -1
  static const char* label(int step);
  static bindings::PadInput input(int step);
  static bindings::PadInput input_for_field(std::string_view field);
  std::string hint() const;
  int rest(size_t axis) const { return axis < rest_.size() ? rest_[axis] : 0; }
  std::string describe(int step) const;
  // Empty until review, or if every prompt was skipped.
  std::string mapping(const std::string& guid, std::string name) const;

 private:
  enum class Kind { None, Button, Hat, Half, Full };
  struct Input {
    Kind kind = Kind::None;
    int index = 0;
    int direction = 0;  // hat bit or sign of the movement
  };
  std::array<Input, count> answers_{};
  std::vector<int16_t> rest_;
  int step_ = 0, duplicate_ = -1;
  bool releasing_ = false;
  Input pending_;
  Clock::time_point moved_;
  void choose(Input input);
  void ask(int step, const RawState& raw);
  bool reversed(int step) const;
};

}  // namespace rt::pads
