// g++ -std=c++20 -Isrc tests/mission_bill_test.cpp -o /tmp/mission_bill_test && /tmp/mission_bill_test
#include "runtime/game/mission_bill_calc.h"

#include <cstdio>

namespace {
using namespace rt::game::mission_bill::calc;
int checks = 0, failures = 0;
#define CHECK(expr) do { ++checks; if (!(expr)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #expr); } } while (0)

void expenses() {
  CHECK(Q(9) == 0);
  CHECK(Q(10) == 100);
  CHECK(Q(100) == 100);
  CHECK(Q(109) == 100);
  CHECK(Q(110) == 200);
  CHECK(Q(-150) == -100);
  CHECK(Q(-99) == 0);
  CHECK(weapon(8 * 30, 239, 80) == 80);
  CHECK(weapon(300, 0, 40) == 12000);
  // 100012 * .08 = 8000.96 -> 8000, then 8000 / 20000 + 7.8.
  float rate = repair_rate(100012, 20000);
  CHECK(rate == 0.4f + 7.8f);
  CHECK(repair_charge(13, rate) == 100);
  CHECK(repair_charge(14, rate) == 200);
  CHECK(repair_charge(-13, rate) == -100);
  CHECK(repair_charge(1, 9.9f) == 0);
}

void payout() {
  Row row{.basic = 200000, .thresholds = {-60, -30, 0, 40, 70}};
  CHECK(letter(rank(row, 140000)) == 'S');
  CHECK(letter(rank(row, 139999)) == 'A');
  CHECK(letter(rank(row, 80000)) == 'A');
  CHECK(letter(rank(row, 0)) == 'B');
  // -0.3f * 100 and -0.6f * 100 land just below -30 and -60.
  CHECK(letter(rank(row, -59999)) == 'C');
  CHECK(letter(rank(row, -60000)) == 'D');
  CHECK(letter(rank(row, -119999)) == 'D');
  CHECK(letter(rank(row, -120000)) == 'E');
  CHECK(letter(rank(row, -120001)) == 'E');
  CHECK(next_rank(row, 140000, 5) == 0);
  CHECK(next_rank(row, 139999, 4) == 1);
  CHECK(next_rank(row, -130000, 0) == 10001);
  auto solo = settle(row, 0, {.ammo = 80});
  CHECK(!solo.estimated && solo.ammo == 80 && solo.net == 199920);
  Expenses player{14, 80, 200}, ally{17, 41, 300};
  auto pair = settle(row, 0, player, ally, 30);
  CHECK(pair.ammo == 121 && pair.repair == 500 && pair.balance == 199379);
  CHECK(pair.companion_pay == 59813 && pair.net == 139566 && letter(pair.rank) == 'S');
  auto debt = settle(row, 0, {.ammo = 200001}, ally, 40);
  CHECK(debt.net == -342 && debt.companion_pay == 0);
  row.waive_ammo = true;
  CHECK(settle(row, 0, player, ally).balance == 199500);
  row.waive_repair = true;
  CHECK(settle(row, 0, player, ally).balance == 200000);
}

void rewards() {
  Row row{.basic = 200000, .special = 40000, .special_type = 4, .thresholds = {-60, -30, 0, 40, 70},
          .times = {50, 70, 90, 110, 130, 150, 170, 190, 210, 300}};
  CHECK(settle(row, 50, {}).special == 40000);
  CHECK(settle(row, 50.01f, {}).special == 36000);
  CHECK(settle(row, 51, {}).special == 36000);
  CHECK(settle(row, 300, {}).special == 4000);
  CHECK(settle(row, 301, {}).special == 0);
  CHECK(row.nominal() == 240000 && letter(rank(row, 140000)) == 'A');
  row.special_type = 1;
  row.weights[1] = -960;
  row.weights[7] = 10;
  CHECK(row.nominal() == 200000);
  auto estimate = settle(row, 0, {});
  CHECK(estimate.estimated && estimate.gross == 240000);
  Objectives progress{1, 3, {0, 2, 0, 0, 0, 0, 0, 5}};
  row.basic_type = 2;
  auto bill = settle(row, 0, {}, {}, 0, &progress);
  CHECK(!bill.estimated && bill.basic == 66700 && bill.special == 38200);
  row.special = 0;
  CHECK(settle(row, 0, {}, {}, 0, &progress).special == -1800);
  row.weights = {};
  CHECK(settle(row, 0, {}).estimated);
  // 53/100 rounds down to 0.529999971f. Multiplying by 7000 gives
  // 3709.99976f, so truncation puts this just below Q's 3710 boundary.
  row.basic = 7000;
  CHECK(basic_reward(row, {53, 100}) == 3700);
}
}  // namespace

int main() {
  expenses();
  payout();
  rewards();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures != 0;
}
