#include "runtime/game/ac_test.h"

#include <cstdio>
#include <map>

namespace {
using namespace rt::game::ac_test;

int checks = 0, failures = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #expr); } } while (0)

void menus() {
  constexpr u32 hub = 0x10000, selector = 0x20000, manager = 0x30000, context = 0x40000;
  std::map<u32, u32> words = {
      {hub, 0x121d048}, {hub + 4, 100}, {hub + 20, selector}, {hub + 68, context}, {hub + 72, selector},
      {selector, 0x1221b90}, {selector + 4, 4600}, {selector + 12, hub}};
  Buttons buttons;
  auto top = [&] {
    return recognize(selector, selector + 28, buttons, [&](u32 address) { return words[address]; });
  };
  buttons.add(710, 123);
  CHECK(top() == Menu::Other);
  buttons.add(712, 321);
  buttons.add(713, 432);
  CHECK(top() == Menu::Hub && buttons.acsis == 123);
  for (u32 offset : {hub + 24, hub + 28, context + 32, context + 424, context + 428}) {
    words[offset] = 1;
    CHECK(top() == Menu::Other);
    words[offset] = 0;
  }
  words[hub + 20] = words[hub + 80] = manager;
  words[manager] = 0x1222108;
  words[manager + 4] = 2000;
  words[manager + 12] = hub;
  words[manager + 20] = selector;
  words[selector + 4] = 2001;
  words[selector + 12] = manager;
  CHECK(top() == Menu::Other);
  buttons = {};
  buttons.add(900, 1);
  buttons.add(905, 2);
  CHECK(top() == Menu::Acsis && !buttons.test);
  buttons.add(906, 3);
  CHECK(top() == Menu::Acsis && buttons.test == 3);
  words[manager + 24] = 1;
  CHECK(top() == Menu::Other);
  words[manager + 24] = 0;
  words[selector + 4] = 2002;
  CHECK(top() == Menu::Other);
  words[selector] = 0x121fdd0;
  words[selector + 4] = 5001;
  words[manager + 4] = 4601;
  words[hub + 84] = manager;
  buttons = {};
  buttons.add(9006, 1);
  CHECK(top() == Menu::Other);
  buttons.add(9000, 2);
  buttons.add(9027, 3);
  CHECK(top() == Menu::System);
  words[hub + 20] = selector;
  CHECK(top() == Menu::Other);
}

void walk() {
  CHECK(!take_edge(0x4000, false, false));
  CHECK(!take_edge(0x4000, true, true));
  CHECK(!take_edge(0x4001, true, false));
  CHECK(!take_edge(0x0008, true, false));
  CHECK(!take_edge(0, true, false));
  CHECK(take_edge(0x2000, true, false));
  // As the running game reports them (Circle 0x22000, Cross 0x11000): the face bit plus a second bit in 0x30000.
  CHECK(take_edge(0x22000, true, false));
  CHECK(take_edge(0x11000, true, false));  // Cross, as seen
  CHECK(!take_edge(0x26000, true, false));  // two face buttons
  CHECK(!take_edge(0x20000, true, false));  // the second bit alone
  CHECK(!take_edge(0x42000, true, false));  // a bit outside the pair
  Walk w{Menu::System};
  CHECK(w.step(0, false, Menu::System, 0, false, 1, false) == Action::Wait);
  CHECK(w.step(0, false, Menu::System, 0, false, 1, true) == Action::Circle);
  CHECK(w.step(50, false, Menu::System, 0, false, 1, true) == Action::Wait);
  CHECK(w.step(100, false, Menu::None, 0, false, 0, true) == Action::Wait);
  CHECK(w.step(500, false, Menu::Hub, 2, true, 1, true) == Action::Focus);
  CHECK(w.step(649, false, Menu::Hub, 2, true, 2, true) == Action::Wait);
  CHECK(w.step(650, false, Menu::Hub, 2, true, 2, true) == Action::Cross);
  CHECK(w.step(750, false, Menu::Hub, 2, true, 2, true) == Action::Wait);
  CHECK(w.step(800, false, Menu::Acsis, 3, true, 3, false) == Action::Wait);
  CHECK(w.step(900, false, Menu::Acsis, 3, true, 3, true) == Action::Cross);
  CHECK(w.step(950, false, Menu::Acsis, 3, true, 3, true) == Action::Wait);
  CHECK(w.step(1000, true, Menu::None, 0, false, 0, true) == Action::Done);
  w = {Menu::Acsis};
  CHECK(w.step(0, false, Menu::Other, 3, true, 3, true) == Action::Unexpected);
  CHECK(w.step(0, false, Menu::Hub, 3, true, 3, true) == Action::Unexpected);
  CHECK(w.step(0, false, Menu::Acsis, 0, true, 0, true) == Action::Missing);
  CHECK(w.step(0, false, Menu::Acsis, 3, false, 3, true) == Action::Disabled);
  CHECK(w.step(0, false, Menu::Acsis, 3, true, 1, true) == Action::Focus);
  CHECK(w.step(150, false, Menu::Acsis, 3, true, 1, true) == Action::LostFocus);
  CHECK(w.step(150, false, Menu::Acsis, 4, true, 4, true) == Action::LostFocus);
  CHECK(w.step(4999, false, Menu::None, 0, false, 0, true) == Action::Wait);
  CHECK(w.step(5000, false, Menu::Acsis, 3, true, 3, true) == Action::Stalled);
  w.progress = 29000;
  CHECK(w.step(30000, false, Menu::Acsis, 3, true, 3, true) == Action::Timeout);
}
}  // namespace

int main() {
  menus();
  walk();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures != 0;
}
