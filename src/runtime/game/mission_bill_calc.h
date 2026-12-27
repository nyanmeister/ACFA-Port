// Settlement for the mission estimate rows used by BLUS30187 (0xe6d00).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>

namespace rt::game::mission_bill::calc {

using Money = std::int64_t;

constexpr Money Q(Money amount) {
  return ((amount > 0 ? amount + 90 : amount) / 100) * 100;
}

inline float repair_rate(Money frame_price, int base_ap, float factor = 0.08f, float overhead = 7.8f) {
  Money part = Money(float(frame_price) * factor);
  return float(part) / float(base_ap) + overhead;
}

inline Money repair_charge(int lost, float rate) { return Q(Money(float(lost) * rate)); }

constexpr Money weapon(Money capacity, Money left, int price) { return (capacity - left) * price; }

struct Row {
  int basic = 0, basic_type = 0;
  bool waive_ammo = false, waive_repair = false;
  int special = 0, special_type = 1;
  std::array<int, 5> thresholds{};  // D through S
  std::array<int, 10> times{};
  std::array<int, 8> weights{};

  Money nominal() const { return Money(basic) + (special_type == 1 ? 0 : special); }
  bool needs_objectives() const {
    return basic_type == 2 || std::any_of(weights.begin(), weights.end(), [](int w) { return w != 0; });
  }
};

struct Objectives {
  int numerator = 1, denominator = 1;
  std::array<int, 8> counts{};
};

inline Money basic_reward(const Row& row, const Objectives& progress) {
  if (row.basic_type == 0) return Q(row.basic);
  float fraction = float(progress.numerator) / float(progress.denominator);
  return Q(Money(float(row.basic) * fraction));
}

inline Money special_reward(const Row& row, const Objectives& progress, float seconds) {
  if (row.special_type == 4) {
    int tenths = 10;
    for (int limit : row.times) {
      if (seconds <= float(limit)) break;
      --tenths;
    }
    return Q(Money(row.special) * tenths / 10);
  }
  Money amount = row.special;
  for (unsigned i = 0; i < row.weights.size(); ++i) amount += Money(row.weights[i]) * progress.counts[i];
  return Q(amount);
}

// Selector 3 (0xe6420). Even with a companion the numerator is the undivided balance.
inline float score(Money balance, Money nominal) { return (float(balance) / float(nominal)) * 100.0f; }

inline int rank(const Row& row, Money balance) {
  float value = score(balance, row.nominal());
  for (int i = 4; i >= 0; --i)
    if (value >= float(row.thresholds[i])) return i + 1;
  return 0;
}

constexpr char letter(int rank) { return "EDCBAS"[rank]; }

// Find the first integer that actually passes the game's float comparison. Rounding
// the inverse formula can be off by one credit, even for ordinary mission amounts.
inline Money next_rank(const Row& row, Money balance, int current) {
  if (current == 5) return 0;
  Money lo = balance, hi = INT32_MAX;
  while (hi - lo > 1) {
    Money mid = std::midpoint(lo, hi);
    if (score(mid, row.nominal()) >= float(row.thresholds[current])) hi = mid;
    else lo = mid;
  }
  return hi - balance;
}

struct Expenses {
  int lost = 0;
  Money ammo = 0, repair = 0;
};

struct Bill {
  Money basic, special, gross, ammo, repair, balance, companion_pay, net;
  int rank;
  bool estimated;
};

inline Bill settle(const Row& row, float seconds, Expenses player, Expenses companion = {},
                   int percent = 0, const Objectives* progress = nullptr) {
  bool estimated = !progress && row.needs_objectives();
  Objectives nominal;
  const auto& objectives = progress ? *progress : nominal;
  Money basic = basic_reward(row, objectives);
  Money special = special_reward(row, objectives, seconds);
  Money gross = basic + special;
  Money ammo = row.waive_ammo ? 0 : player.ammo + companion.ammo;
  Money repair = row.waive_repair ? 0 : player.repair + companion.repair;
  Money balance = gross - ammo - repair;
  Money share = balance > 0 ? balance * percent / 100 : 0;
  return {basic, special, gross, ammo, repair, balance, share, balance - share, rank(row, balance), estimated};
}

}  // namespace rt::game::mission_bill::calc
