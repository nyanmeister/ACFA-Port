// g++ -std=c++20 -Isrc tests/menu_walk_test.cpp -o /tmp/menu_walk_test && /tmp/menu_walk_test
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
  bool changing = false;
  auto top = [&] {
    return recognize(selector, selector + 28, buttons, [&](u32 address) { return words[address]; }, &changing);
  };
  buttons.add(710, 123);
  CHECK(top() == Menu::Other);
  buttons.add(712, 321);
  buttons.add(713, 432);
  CHECK(top() == Menu::Hub && buttons.acsis == 123);
  for (u32 offset : {hub + 24, hub + 28, context + 32, context + 424, context + 428}) {
    words[offset] = 1;
    Menu menu = top();
    CHECK(menu == Menu::Other);
    Trip trip{Menu::Hub};
    CHECK(trip.enter(menu, changing, false) == (offset == hub + 24 || offset == hub + 28 ? Step::Wait : Step::Walk));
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
  words[hub + 24] = 0x50000;
  Trip trip{Menu::System};
  Menu menu = top();
  CHECK(trip.enter(menu, changing, false) == Step::Wait);
  words[hub + 24] = 0;
  menu = top();
  CHECK(trip.enter(menu, changing, true) == Step::Hub);
  words[hub + 20] = selector;
  CHECK(top() == Menu::Other);
}

void routes() {
  constexpr u32 manager = 0x30000;
  for (Menu origin : {Menu::System, Menu::Hub}) {
    Trip t{origin};
    CHECK(t.enter(Menu::None, false, false) == Step::Wait);
    CHECK(t.enter(Menu::Other, true, false) == Step::Wait);  // hub still changing
    CHECK(t.enter(origin, false, true) == Step::Hub);
    t.manager = manager;
    t.original_child = 0x20000;
    CHECK(t.select(manager + 4, 2000, 2001, true) == Step::Wait);
    CHECK(t.select(manager, 4601, 2001, true) == Step::Wait);
    CHECK(t.select(manager, 2000, 2001, true) == Step::Rewrite);
    CHECK(t.select(manager, 2000, 2001, true) == Step::Wait);
    CHECK(t.enter(Menu::Acsis, false, true) == Step::Wait);
    t.running();
    CHECK(t.back(true, Menu::Other, true) == Step::Wait);  // PAUSE
    CHECK(t.back(false, Menu::None, true) == Step::Wait);  // RESTART, no quit
    CHECK(t.back(true, Menu::None, true) == Step::Wait);
    t.quit(100);
    CHECK(t.back(true, Menu::Other, true) == Step::Wait);
    CHECK(t.back(false, Menu::None, true) == Step::Wait);
    CHECK(t.back(false, Menu::Acsis, true) == Step::Return);
    CHECK(t.back(false, Menu::Acsis, true) == Step::Wait);
    CHECK(t.back(false, origin, true) == Step::Open);
    CHECK(t.back(false, origin, true) == Step::Wait);
  }
  Trip selector{Menu::Acsis};
  CHECK(selector.enter(Menu::Acsis, false, true) == Step::Test);
  selector.running();
  selector.quit(200);
  CHECK(selector.back(false, Menu::Acsis, true) == Step::Open);
  Trip walked{Menu::System};
  CHECK(walked.enter(Menu::System, false, false) == Step::Walk);
  walked.running();
  walked.quit(100);
  CHECK(walked.back(false, Menu::Acsis, true) == Step::Open);
  Trip forced{Menu::Hub};
  CHECK(forced.enter(Menu::Hub, false, true, true) == Step::Walk);
  Trip other{Menu::Other};
  CHECK(other.enter(Menu::Other, false, true) == Step::Walk);
  Trip missing{Menu::Hub};
  CHECK(missing.enter(Menu::Hub, false, true) == Step::Hub);
  missing.manager = manager;
  missing.original_child = 0x20000;
  CHECK(missing.select(manager, 2000, 2001, false) == Step::Walk);
  CHECK(missing.select(manager, 2000, 2001, true) == Step::Wait);
  missing.running();
  missing.quit(100);
  CHECK(missing.back(false, Menu::Acsis, true) == Step::Open);
  Trip missed_hook{Menu::System};
  CHECK(missed_hook.enter(Menu::System, false, true) == Step::Hub);
  CHECK(missed_hook.enter(Menu::Acsis, false, true) == Step::Walk);
  Trip manual;
  manual.quit(100);
  CHECK(manual.back(false, Menu::Acsis, true) != Step::Open);
  Trip failed_check{Menu::Acsis};
  CHECK(failed_check.enter(Menu::Acsis, false, false) == Step::Walk);
  failed_check.running();
  failed_check.quit(100);
  CHECK(failed_check.back(false, Menu::Acsis, false) == Step::Stop);
  Trip stray{Menu::Acsis};
  CHECK(stray.enter(Menu::Acsis, false, true) == Step::Test);
  stray.running();
  stray.quit(100);
  CHECK(stray.back(false, Menu::System, true) == Step::Stop);
  CHECK(stray.back(false, Menu::Acsis, true) == Step::Wait);
}

void child_map() {
  // Big-endian tree. The root is above 2008 and its left child below it.
  constexpr u32 mgr = 0x10000, head = 0x20000, root = 0x30000, left = 0x40000, test = 0x50000;
  std::map<u32, u32> words = {
      {mgr + 84, head}, {head + 4, root}, {head + 20, 0x01010000},
      {root + 12, 2010}, {root, left}, {left + 12, 2001}, {left + 8, test},
      {test + 12, 2008}, {test + 16, 0x60000}, {test, head}, {test + 20, 0x01000000}};
  auto lookup = [&] { return test_child(mgr, [&](u32 at) { return words[at]; }); };
  CHECK(lookup() == 0x60000);
  words[test + 12] = 2009;
  CHECK(lookup() == 0);
  words[test + 12] = 2008;
  words[test] = root;  // the guest continues down the left branch even on equality
  CHECK(lookup() == 0);
  words[test] = head;
  words[head + 20] = 0x01000000;
  CHECK(lookup() == 0);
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
  routes();
  child_map();
  walk();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures != 0;
}
