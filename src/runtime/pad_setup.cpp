#include "runtime/pad_setup.h"

#include <algorithm>
#include <bit>
#include <cstdlib>

namespace rt::pads {
namespace {

// A stick question names the negative end of a whole axis. SDL infers the other end.
enum Role { Button, Trigger, Stick };
using namespace rt::bindings;
constexpr struct {
  const char* label;
  const char* field;
  PadInput input;
  Role role = Button;
} controls[] = {
    {"CROSS", "a", kPadA}, {"CIRCLE", "b", kPadB}, {"SQUARE", "x", kPadX}, {"TRIANGLE", "y", kPadY},
    {"L1", "leftshoulder", kPadLB}, {"R1", "rightshoulder", kPadRB},
    {"L2", "lefttrigger", kPadLT, Trigger}, {"R2", "righttrigger", kPadRT, Trigger},
    {"LEFT STICK LEFT", "leftx", kPadLeftX, Stick}, {"LEFT STICK UP", "lefty", kPadLeftY, Stick},
    {"RIGHT STICK LEFT", "rightx", kPadRightX, Stick}, {"RIGHT STICK UP", "righty", kPadRightY, Stick},
    {"D-PAD UP", "dpup", kPadDpadUp}, {"D-PAD DOWN", "dpdown", kPadDpadDown},
    {"D-PAD LEFT", "dpleft", kPadDpadLeft}, {"D-PAD RIGHT", "dpright", kPadDpadRight},
    {"START", "start", kPadStart}, {"SELECT", "back", kPadBack}, {"L3", "leftstick", kPadLS}, {"R3", "rightstick", kPadRS},
};
static_assert(std::size(controls) == Setup::count);
constexpr int kTravel = 26000;
constexpr auto kHold = std::chrono::milliseconds(220);

bool pressed(const RawState& raw) {
  auto on = [](uint8_t v) { return v != 0; };
  return std::any_of(raw.buttons.begin(), raw.buttons.end(), on) || std::any_of(raw.hats.begin(), raw.hats.end(), on);
}

}  // namespace

Setup::Setup(const RawState& raw) : rest_(raw.axes), releasing_(pressed(raw)) {}

const char* Setup::label(int step) { return controls[step].label; }
bindings::PadInput Setup::input(int step) { return controls[step].input; }
bindings::PadInput Setup::input_for_field(std::string_view field) {
  for (const auto& c : controls)
    if (field == c.field) return c.input;
  return bindings::kPadInputCount;
}

void Setup::ask(int step, const RawState& raw) {
  step_ = step;
  rest_ = raw.axes;
  releasing_ = pressed(raw);
  pending_ = {};
  duplicate_ = -1;
  if (!done()) answers_[step_] = {};
}

void Setup::skip(const RawState& raw) {
  if (!done() && !releasing_ && pending_.kind == Kind::None && !pressed(raw)) ask(step_ + 1, raw);
}

void Setup::back(const RawState& raw) {
  if (step_ && !releasing_ && pending_.kind == Kind::None && !pressed(raw)) ask(step_ - 1, raw);
}

void Setup::choose(Input input) {
  pending_ = {};
  releasing_ = true;
  duplicate_ = -1;
  for (int i = 0; i < step_; ++i) {
    Input a = answers_[i];
    if (a.index != input.index) continue;
    auto axis = [](Kind k) { return k == Kind::Full || k == Kind::Half; };
    if ((a.kind == input.kind && a.direction == input.direction) ||
        (axis(a.kind) && axis(input.kind) && (a.kind == Kind::Full || input.kind == Kind::Full))) {
      duplicate_ = i;
      return;
    }
  }
  answers_[step_] = input;
}

bool Setup::whole_axis(size_t axis) const {
  Role role = controls[step_].role;
  return role == Stick || (role == Trigger && std::abs(rest(axis)) >= 16384);
}

void Setup::sample(const RawState& raw, Clock::time_point now) {
  if (done() || raw.axes.size() != rest_.size()) return;
  int axis = 0, delta = 0;
  for (int i = 0; i < int(rest_.size()); ++i) {
    int d = raw.axes[i] - rest_[i];
    if (std::abs(d) > std::abs(delta)) axis = i, delta = d;
  }
  bool down = pressed(raw);
  bool at_rest = std::abs(delta) <= kRelease && !down;
  if (!releasing_) {
    Role role = controls[step_].role;
    // A deliberate press wins over a stick brushed on the way to it.
    if (role != Stick && down) {
      for (int i = 0; i < int(raw.buttons.size()); ++i)
        if (raw.buttons[i]) return choose({Kind::Button, i});
      for (int i = 0; i < int(raw.hats.size()); ++i)
        if (int h = raw.hats[i]; h && !(h & (h - 1))) return choose({Kind::Hat, i, h});
      return;  // a diagonal does not identify one hat direction
    }
    if (std::abs(delta) >= kTravel) {
      int sign = delta < 0 ? -1 : 1;
      if (pending_.kind == Kind::None || pending_.index != axis || pending_.direction != sign) {
        pending_ = {whole_axis(axis) ? Kind::Full : Kind::Half, axis, sign};
        moved_ = now;
      }
      if (now - moved_ >= kHold) choose(pending_);
    } else if (at_rest && pending_.kind != Kind::None) {
      choose(pending_);
    } else {
      moved_ = now;  // a hold must stay beyond the threshold
    }
  }
  if (releasing_ && at_rest) {
    if (answers_[step_].kind != Kind::None) ++step_;
    rest_ = raw.axes;
    releasing_ = false;
  }
}

std::string Setup::hint() const {
  if (done()) return {};
  if (duplicate_ >= 0)
    return std::string("Already used for ") + label(duplicate_) + (releasing_ ? ". Release it" : ". Try another input");
  if (releasing_) return "Release all buttons and hats. Return each axis to the mark";
  if (controls[step_].role == Trigger) return "Use a button, or move from an end for full travel or from the centre for half";
  if (controls[step_].role == Stick) return "Move one axis in this direction. The other direction follows automatically";
  return "Use a button, a hat direction or an axis. Return the control to its starting point";
}

bool Setup::reversed(int step) const {
  // A stick points left or up at its low end. A trigger is fully pressed at its high end.
  return (answers_[step].direction > 0) == (controls[step].role == Stick);
}

void Setup::uses(const RawState& raw, std::vector<RawUse>& out) const {
  out.assign(raw.signals(), {});
  for (size_t i = 0; i < raw.axes.size(); ++i) out[i].rest = rest(i);
  // Include the answer awaiting release, but only earlier answers can conflict.
  for (int i = 0; i < std::min(count, step_ + 1); ++i) {
    auto a = answers_[i];
    if (a.kind == Kind::None) continue;
    bool warn = !done() && i < step_;
    if (a.kind == Kind::Button || a.kind == Kind::Hat) {
      bool button = a.kind == Kind::Button;
      if (size_t(a.index) >= (button ? raw.buttons.size() : raw.hats.size())) continue;
      int dir = button ? 0 : std::countr_zero(unsigned(a.direction));
      auto& use = out[button ? raw.button(a.index) : raw.hat(a.index, dir)];
      use.target[1] = input(i);
      use.conflict = warn && (button ? raw.buttons[a.index] : raw.hats[a.index] & a.direction);
    } else {
      if (size_t(a.index) >= raw.axes.size()) continue;
      auto& use = out[a.index];
      use.target[a.direction > 0] = input(i);
      if (a.kind == Kind::Full) {
        use.target[a.direction < 0] = input(i);
        use.reversed = reversed(i);
      }
      int delta = raw.axes[a.index] - use.rest;
      if (warn && std::abs(delta) > kRelease &&
          (a.kind == Kind::Full || (delta > 0) == (a.direction > 0) || whole_axis(a.index)))
        use.conflict = true;
    }
  }
}

std::string Setup::describe(int step) const {
  Input a = answers_[step];
  std::string n = std::to_string(a.index);
  switch (a.kind) {
    case Kind::Button: return "Button " + n;
    case Kind::Hat: return "Hat " + n + (a.direction == 1 ? " up" : a.direction == 2 ? " right" : a.direction == 4 ? " down" : " left");
    case Kind::Half: return "Axis " + n + (a.direction > 0 ? " positive half" : " negative half");
    case Kind::Full: return "Axis " + n + (reversed(step) ? " full, reversed" : " full");
    default: return "Unassigned";
  }
}

std::string Setup::mapping(const std::string& guid, std::string name) const {
  if (!done() || std::none_of(answers_.begin(), answers_.end(), [](Input a) { return a.kind != Kind::None; })) return {};
  // Commas delimit SDL fields and a space followed by # starts an INI comment.
  for (char& c : name)
    if (c == ',' || c == '#' || c == '\r' || c == '\n') c = ' ';
  std::string out = guid + "," + name + ",";
  for (int i = 0; i < step_; ++i) {
    Input a = answers_[i];
    if (a.kind == Kind::None) continue;
    out += controls[i].field;
    out += ':';
    std::string n = std::to_string(a.index);
    switch (a.kind) {
      case Kind::Button: out += "b" + n; break;
      case Kind::Hat: out += "h" + n + "." + std::to_string(a.direction); break;
      case Kind::Half: out += (a.direction > 0 ? "+a" : "-a") + n; break;
      case Kind::Full:
        out += "a" + n;
        if (reversed(i)) out += '~';
        break;
      default: break;
    }
    out += ',';
  }
  return out;
}

}  // namespace rt::pads
