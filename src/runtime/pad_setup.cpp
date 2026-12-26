#include "runtime/pad_setup.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <utility>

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

bool Setup::Input::parse(std::string_view value) {
  *this = {};
  auto number = [](std::string_view s, int& n) {
    if (s.empty() || s.front() == '-') return false;
    auto end = s.data() + s.size();
    auto result = std::from_chars(s.data(), end, n);
    return result.ec == std::errc{} && result.ptr == end;
  };
  if (value.empty()) {
    kind = Kind::Empty;
    return true;
  }
  if (value.starts_with('b')) {
    kind = Kind::Button;
    return number(value.substr(1), index);
  }
  if (value.starts_with('h')) {
    kind = Kind::Hat;
    auto dot = value.find('.');
    return dot != value.npos && number(value.substr(1, dot - 1), index) &&
           number(value.substr(dot + 1), direction) && direction > 0 && direction <= 15;
  }
  if (value.starts_with('+') || value.starts_with('-')) {
    kind = Kind::Half;
    direction = value.front() == '+' ? 1 : -1;
    value.remove_prefix(1);
  } else kind = Kind::Full;
  reversed = value.ends_with('~');
  if (reversed) value.remove_suffix(1);
  return value.starts_with('a') && number(value.substr(1), index);
}

namespace {

std::string_view take(std::string_view& mapping) {
  auto pos = mapping.find(',');
  auto field = mapping.substr(0, pos);
  mapping.remove_prefix(pos == mapping.npos ? mapping.size() : pos + 1);
  return field;
}

// SDL layouts can carry extra and empty fields. Menu choices must all name usable inputs.
bool read_fields(std::string_view mapping, Setup::Layout& answers, std::string* extras) {
  bool found = false;
  while (!mapping.empty()) {
    auto field = take(mapping);
    if (field.empty() && extras) continue;
    auto colon = field.find(':');
    if (colon == field.npos || !colon) return false;
    auto key = field.substr(0, colon);
    int i = 0;
    while (i < Setup::count && key != controls[i].field) ++i;
    if (i == Setup::count) {
      if (!extras) return false;
      *extras += field;
      *extras += ',';
    } else if (answers[i].kind != Setup::Kind::None || !answers[i].parse(field.substr(colon + 1)) ||
               (!extras && !answers[i].assigned())) return false;
    found = true;
  }
  return found;
}

}  // namespace

Setup::Setup(const RawState& raw, std::string_view guid, std::string_view mapping, std::string_view menu) : Setup(raw) {
  if (!read_fields(menu, menu_, nullptr)) menu_ = {};
  auto id = take(mapping), name = take(mapping);
  if (guid.size() != 32 || guid.find_first_not_of("0123456789abcdefABCDEF") != guid.npos ||
      !std::equal(guid.begin(), guid.end(), id.begin(), id.end(),
                  [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }) ||
      name.empty()) return;
  Layout answers{};
  std::string extras;
  if (read_fields(mapping, answers, &extras)) {
    answers_ = answers;
    extras_ = std::move(extras);
    step_ = count;
    releasing_ = mission_changed_ = false;
  }
}

Setup::Layout Setup::menu_layout() const {
  Layout result = answers_;
  for (int i = 0; i < count; ++i) {
    if (!has_choice(i)) continue;
    result[i] = menu_[i];
    for (int j = 0; j < count; ++j)
      if (!has_choice(j) && menu_[i].overlaps(answers_[j])) result[j] = {};
  }
  return result;
}

void Setup::toggle_view() {
  if (done()) menus_ = !menus_;
}

void Setup::clear_menu() {
  if (done()) menu_ = {};
}

uint32_t ContextGuard::blocked(bool menus, uint32_t mission_down, uint32_t menu_down) {
  uint32_t down = menus ? menu_down : mission_down;
  blocked_ &= down;
  if (started_ && menus != menus_) blocked_ |= down & ~(menus ? mission_down : menu_down);
  menus_ = menus;
  started_ = true;
  return blocked_;
}

int16_t Setup::Input::value(int step, int raw) const {
  Role role = controls[step].role;
  if (!assigned()) return 0;
  if (kind == Kind::Button || kind == Kind::Hat) {
    bool down = kind == Kind::Button ? raw != 0 : (raw & direction) != 0;
    return down ? (role == Button ? 1 : 32767) : 0;
  }
  int start = kind == Kind::Full ? -32768 : 0;
  int end = kind == Kind::Half && direction < 0 ? -32768 : 32767;
  if (raw < std::min(start, end) || raw > std::max(start, end)) return 0;
  if (reversed) std::swap(start, end);
  if (role == Button) {
    int threshold = start + (end - start) / 2;
    return start < end ? raw >= threshold : raw <= threshold;
  }
  if (role == Stick && kind == Kind::Full) return int16_t(reversed ? -1 - raw : raw);
  float travel = float(raw - start) / (end - start);
  // SDL truncates the distance along the output range before adding its low endpoint.
  return int16_t(role == Trigger ? int(travel * 32767) : int(travel * 65535) - 32768);
}

bool Setup::has_answers() const {
  return std::any_of(answers_.begin(), answers_.end(), [](Input a) { return a.assigned(); });
}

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
  moved_from_.clear();
  if (!done() && !editing_) {
    answers_[step_] = {};
    mission_changed_ = true;
  }
}

void Setup::ask_all(const RawState& raw) {
  if (!done() || menus_) return;
  answers_ = {};
  ask(0, raw);
}

void Setup::edit(int step, const RawState& raw) {
  if (!done() || step < 0 || step >= count) return;
  editing_ = true;
  ask(step, raw);
}

void Setup::cancel_edit() {
  if (!editing_) return;
  step_ = count;
  editing_ = releasing_ = false;
  pending_ = {};
}

void Setup::clear(int step) {
  if (!done() || step < 0 || step >= count) return;
  if (menus_) menu_[step] = {};
  else {
    answers_[step] = {};
    mission_changed_ = true;
  }
  moved_from_.clear();
}

void Setup::skip(const RawState& raw) {
  if (!editing_ && !done() && !releasing_ && pending_.kind == Kind::None && !pressed(raw)) ask(step_ + 1, raw);
}

void Setup::back(const RawState& raw) {
  if (!menus_ && !editing_ && step_ && !releasing_ && pending_.kind == Kind::None && !pressed(raw)) ask(step_ - 1, raw);
}

bool Setup::Input::overlaps(Input other) const {
  if (index != other.index) return false;
  if (kind == Kind::Hat && other.kind == Kind::Hat) return direction & other.direction;
  auto axis = [](Kind k) { return k == Kind::Full || k == Kind::Half; };
  if (axis(kind) && axis(other.kind) && (kind == Kind::Full || other.kind == Kind::Full)) return true;
  return kind == other.kind && direction == other.direction;
}

void Setup::choose(Input input) {
  pending_ = {};
  releasing_ = true;
  duplicate_ = -1;
  for (int i = 0; !editing_ && i < step_; ++i) {
    if (answers_[i].overlaps(input)) {
      duplicate_ = i;
      return;
    }
  }
  pending_ = input;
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
        // A stick points left or up at its low end. A trigger is fully pressed at its high end.
        bool full = whole_axis(axis);
        pending_ = {full ? Kind::Full : Kind::Half, axis, sign, full && ((sign > 0) == (role == Stick))};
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
    // Commit only at rest so cancelling a held input leaves the list untouched.
    if (pending_.kind != Kind::None) {
      auto& choices = menus_ ? menu_ : answers_;
      if (editing_) {
        auto previous = shown();
        for (int i = 0; i < count; ++i) {
          if (i == step_ || !previous[i].overlaps(pending_)) continue;
          moved_from_.push_back(i);
          choices[i] = {};
        }
      }
      choices[step_] = pending_;
      if (!menus_) mission_changed_ = true;
      pending_ = {};
      step_ = editing_ ? count : step_ + 1;
      editing_ = false;
    }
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

void Setup::uses(const RawState& raw, std::vector<RawUse>& out) const {
  auto layout = shown();
  out.assign(raw.signals(), {});
  for (size_t i = 0; i < raw.axes.size(); ++i) out[i].rest = rest(i);
  for (int i = 0; i < count; ++i) {
    auto a = !editing_ && i == step_ && releasing_ ? pending_ : layout[i];
    if (!a.assigned()) continue;
    bool warn = !done() && i != step_;
    if (a.kind == Kind::Button) {
      if (size_t(a.index) >= raw.buttons.size()) continue;
      auto& use = out[raw.button(a.index)];
      use.target[1] = input(i);
      use.conflict = warn && raw.buttons[a.index];
    } else if (a.kind == Kind::Hat) {
      if (size_t(a.index) >= raw.hats.size()) continue;
      for (int d = 0; d < 4; ++d) {
        if (!(a.direction & (1 << d))) continue;
        auto& use = out[raw.hat(a.index, d)];
        use.target[1] = input(i);
        use.conflict = warn && (raw.hats[a.index] & (1 << d));
      }
    } else {
      if (size_t(a.index) >= raw.axes.size()) continue;
      auto& use = out[a.index];
      if (a.kind == Kind::Full) {
        use.target[0] = use.target[1] = input(i);
        use.reversed = a.reversed;
      } else use.target[a.direction > 0] = input(i);
      int delta = raw.axes[a.index] - use.rest;
      if (warn && std::abs(delta) > kRelease &&
          (a.kind == Kind::Full || (delta > 0) == (a.direction > 0) || whole_axis(a.index)))
        use.conflict = true;
    }
  }
}

std::string Setup::Input::describe() const {
  std::string n = std::to_string(index);
  switch (kind) {
    case Kind::Button: return "Button " + n;
    case Kind::Hat: {
      const char* dirs[] = {" up", " right", " down", " left"};
      for (int d = 0; d < 4; ++d)
        if (direction & (1 << d)) n += dirs[d];
      return "Hat " + n;
    }
    case Kind::Half: return "Axis " + n + (direction > 0 ? " positive half" : " negative half") + (reversed ? ", reversed" : "");
    case Kind::Full: return "Axis " + n + (reversed ? " full, reversed" : " full");
    default: return "Unassigned";
  }
}

static std::string fields(const Setup::Layout& layout) {
  using Kind = Setup::Kind;
  std::string out;
  for (int i = 0; i < Setup::count; ++i) {
    auto a = layout[i];
    if (a.kind == Kind::None) continue;
    out += controls[i].field;
    out += ':';
    std::string n = std::to_string(a.index);
    switch (a.kind) {
      case Kind::Button: out += "b" + n; break;
      case Kind::Hat: out += "h" + n + "." + std::to_string(a.direction); break;
      case Kind::Half: out += (a.direction > 0 ? "+a" : "-a") + n; break;
      case Kind::Full: out += "a" + n; break;
      default: break;
    }
    if (a.reversed) out += '~';
    out += ',';
  }
  return out;
}

std::string Setup::menu_fields() const { return fields(menu_); }

std::string Setup::mapping(const std::string& guid, std::string name) const {
  if (!done()) return {};
  // Commas delimit SDL fields and a space followed by # starts an INI comment.
  for (size_t i = 0; i < name.size(); ++i) {
    char& c = name[i];
    if (c == ',' || c == '\r' || c == '\n' || (c == '#' && i && name[i - 1] == ' ')) c = ' ';
  }
  std::string out = guid + "," + name + ",";
  size_t header = out.size();
  out += fields(answers_);
  out += extras_;
  if (out.size() == header) return {};
  return out;
}

}  // namespace rt::pads
