#include "runtime/pad_setup.h"

#include <algorithm>
#include <cstdlib>

namespace rt::pads {
namespace {

// A stick question names the negative end of a whole axis. SDL infers the other end.
enum Role { Button, Trigger, Stick };
constexpr struct {
  const char* label;
  const char* field;
  Role role = Button;
} controls[] = {
    {"CROSS", "a"}, {"CIRCLE", "b"}, {"SQUARE", "x"}, {"TRIANGLE", "y"},
    {"L1", "leftshoulder"}, {"R1", "rightshoulder"}, {"L2", "lefttrigger", Trigger}, {"R2", "righttrigger", Trigger},
    {"LEFT STICK LEFT", "leftx", Stick}, {"LEFT STICK UP", "lefty", Stick},
    {"RIGHT STICK LEFT", "rightx", Stick}, {"RIGHT STICK UP", "righty", Stick},
    {"D-PAD UP", "dpup"}, {"D-PAD DOWN", "dpdown"}, {"D-PAD LEFT", "dpleft"}, {"D-PAD RIGHT", "dpright"},
    {"START", "start"}, {"SELECT", "back"}, {"L3", "leftstick"}, {"R3", "rightstick"},
};
static_assert(std::size(controls) == Setup::count);
constexpr int kTravel = 26000, kRelease = 5000;
constexpr auto kHold = std::chrono::milliseconds(220);

bool pressed(const RawState& raw) {
  auto on = [](uint8_t v) { return v != 0; };
  return std::any_of(raw.buttons.begin(), raw.buttons.end(), on) || std::any_of(raw.hats.begin(), raw.hats.end(), on);
}

}  // namespace

Setup::Setup(const RawState& raw) : rest_(raw.axes), releasing_(pressed(raw)) {}

const char* Setup::label(int step) { return controls[step].label; }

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
        bool full = role == Stick || (role == Trigger && std::abs(rest_[axis]) >= 16384);
        pending_ = {full ? Kind::Full : Kind::Half, axis, sign};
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
