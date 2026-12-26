// START + SELECT on one merged controller, sampled only when the game reads its data.
#pragma once
#include <algorithm>
#include <chrono>
#include <vector>

namespace rt::pads {

class Combo {
 public:
  using Clock = std::chrono::steady_clock;
  struct Result {
    bool start, select, toggle;
  };

  Result sample(Clock::time_point now, bool start, bool select, bool enabled) {
    if (!enabled) {
      *this = {};
      return {start, select, false};
    }
    if (consumed_) {
      consumed_ = start || select;
      return {};
    }
    bool a = start_.sample(now, start);
    bool b = select_.sample(now, select);
    if (start && select && !start_.passed && !select_.passed) {
      suppress();
      return {false, false, true};
    }
    return {a, b, false};
  }

  // A change of input owner must also discard any tap still waiting for delivery.
  void suppress() {
    *this = {};
    consumed_ = true;
  }

 private:
  struct Button {
    bool down = false, passed = false;
    Clock::time_point ready{};
    std::vector<Clock::time_point> taps;  // another press can start before a tap is delivered

    bool sample(Clock::time_point now, bool pressed) {
      using namespace std::chrono_literals;
      if (pressed && !down) ready = now + 150ms;
      if (!pressed && down && !passed) taps.push_back(std::max(ready, now));
      down = pressed;
      passed = down && now >= ready;
      std::erase_if(taps, [now](auto at) { return now >= at + 50ms; });
      return passed || (!taps.empty() && now >= taps.front());
    }
  };

  Button start_, select_;
  bool consumed_ = false;
};

}  // namespace rt::pads
