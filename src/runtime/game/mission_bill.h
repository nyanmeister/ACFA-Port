#pragma once

#include <cstdint>

namespace rt::game::mission_bill {

struct Snapshot {
  bool valid = false, estimated = false;
  int seconds = 0;
  std::int64_t repair = 0, ammo = 0, gross = 0, net = 0;
  char rank = '-';
  std::int64_t next = 0;  // additional balance before the companion split, zero at S
};

// Host data only. Safe to read on any thread.
Snapshot snapshot();

}  // namespace rt::game::mission_bill
