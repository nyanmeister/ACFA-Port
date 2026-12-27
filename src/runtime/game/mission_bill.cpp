// Observe a mission on the game thread. All addresses are for BLUS30187, update 01.35.
#include "runtime/game/mission_bill.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "common/file.h"
#include "ppu/ppu_recomp.h"
#include "runtime/game/mission_bill_calc.h"
#include "runtime/log.h"
#include "runtime/memory.h"
#include "runtime/online/session.h"

namespace rt::game::mission_bill {
namespace {

using ppu::r8;
using ppu::r16;
using ppu::r32;
using ppu::rf32;
using calc::Money;
using acfa::strprintf;
using Clock = std::chrono::steady_clock;

std::mutex g_snapshot_mutex;
Snapshot g_snapshot;

void write_line(const char* path, const std::string& line);

// The g13pad health feed (its docs/notes/feed-contract.md): armor as the health bar and up to
// three readouts on one row of 26 characters, so the labels are short: the rank the pay would
// earn (EST while the reward is estimated, DEBT below zero) with the net pay, AM ammunition,
// RP repairs. The line expires by its ttl if the game dies; "wait" when a mission ends.
std::string g13_line(const Snapshot& s) {
  if (!s.valid) return "wait ttl 4\n";
  std::string pay = s.net < 0 ? strprintf("DEBT %lld", (long long)-s.net)
                    : s.estimated ? strprintf("EST %lld", (long long)s.net)
                                  : strprintf("%c %lld", s.rank, (long long)s.net);
  return strprintf("%d/%d count %s count AM %lld count RP %lld ttl 4\n", std::max(s.ap, 0), std::max(s.ap_max, 1),
                   pay.c_str(), (long long)s.ammo, (long long)s.repair);
}

void publish(Snapshot s) {
  {
    std::lock_guard lock(g_snapshot_mutex);
    g_snapshot = s;
  }
  // Written in place, not by temp file and rename: a launcher that sandboxes the game binds this
  // one file, and a bound file cannot be renamed over. The feed's reader tolerates a short read.
  if (const char* feed = std::getenv("ACFA_G13_FEED"); feed && *feed) {
    std::string line = g13_line(s);
    if (FILE* file = std::fopen(feed, "wb")) {
      std::fwrite(line.data(), 1, line.size(), file);
      std::fclose(file);
    } else {
      static bool warned = false;
      if (!warned) LOG_W("bill", "cannot write the G13 feed %s", feed);
      warned = true;
    }
  }
  const char* path = std::getenv("ACFA_BILL_FILE");
  if (!path || !*path) return;
  write_line(path, s.valid ? strprintf("valid=1 est=%d t=%d repair=%lld ammo=%lld gross=%lld net=%lld rank=%c next=%lld\n",
      s.estimated, s.seconds, (long long)s.repair, (long long)s.ammo, (long long)s.gross, (long long)s.net,
      s.rank, (long long)s.next) : "valid=0\n");
}

void write_line(const char* path, const std::string& line) {
  std::string tmp = path + strprintf(".%lld.tmp", (long long)Clock::now().time_since_epoch().count());
  try {
    acfa::guard_write(path);
    acfa::guard_write(tmp);
  } catch (const std::exception& e) {
    LOG_W("bill", "cannot publish %s (%s)", path, e.what());
    return;
  }
  FILE* file = std::fopen(tmp.c_str(), "wbx");
  if (!file) {
    LOG_W("bill", "cannot create %s", tmp.c_str());
    return;
  }
  bool complete = std::fwrite(line.data(), 1, line.size(), file) == line.size();
  std::error_code error;
  if (std::fclose(file) || !complete) error = std::make_error_code(std::errc::io_error);
  else std::filesystem::rename(tmp, path, error);
  if (error) {
    std::remove(tmp.c_str());
    LOG_W("bill", "cannot publish %s (%s)", path, error.message().c_str());
  }
}

// Abort the entire sample at the first unreadable link. Nulls are handled explicitly
// only where the settlement treats an absent object as empty equipment.
struct Unavailable { std::string reason; };

u32 checked(const char* name, u32 address, u32 size, u32 vtable = 0) {
  if (address < 0x10000 || (address & 3) || !vm::committed(address, size))
    throw Unavailable{strprintf("%s address=0x%x size=%u", name, address, size)};
  if (vtable) {
    u32 actual = r32(address);
    if (actual != vtable)
      throw Unavailable{strprintf("%s address=0x%x vt=0x%x expected=0x%x", name, address, actual, vtable)};
  }
  return address;
}

// 0x73160 returns this singleton (TOC 0x12e0030 - 21124). 0xe27b8 and
// 0x735f8 use the resource's virtual +32 (0x6f758), then its index at +16.
// File offsets are relative to the loaded header, not the resource or index.
constexpr u32 kParams = 0x177dc90;
u32 parameter(u32 slot, u32 id, bool friends = false) {
  u32 resource = checked("parameter resource", r32(kParams + slot), 320, 0x1204038);
  u32 table = checked("parameter table", r32(resource + 316), 24);
  u32 header = checked("parameter header", r32(table + 16), 48);
  int count = s16(r16(header + 10));
  if (count <= 0) throw Unavailable{strprintf("parameter slot=%u count=%d", slot, count)};
  u32 stride = r8(header + 45) || s16(r16(header + 46)) > 100 ? 12 : 8;
  u32 index = checked("parameter index", r32(table + 20), count * stride);
  for (int i = 0; i < count; ++i) {
    u32 entry = index + i * stride;
    if (!friends && r32(entry) != id) continue;
    u32 offset = r32(entry + 4);
    if (!offset || offset > UINT32_MAX - header)
      throw Unavailable{strprintf("parameter header=0x%x offset=0x%x", header, offset)};
    if (!friends) return checked("estimate row", header + offset, 128);
    // FriendAcInfo uses the first indexed row and searches the records by byte ID.
    u32 first = checked("friend records", header + offset, count * 24);
    for (int j = 0; j < count; ++j)
      if (r8(first + 24 * j) == id) return first + 24 * j;
    break;
  }
  throw Unavailable{strprintf("parameter slot=%u id=%u count=%d", slot, id, count)};
}

calc::Row estimate(u32 id, u32 difficulty) {
  u32 a = parameter(difficulty == 1 ? 236 : 232, id);
  calc::Row row;
  row.basic = s32(r32(a));
  row.basic_type = r8(a + 4);
  row.waive_ammo = r8(a + 5);
  row.waive_repair = r8(a + 6);
  row.special = s32(r32(a + 8));
  row.special_type = r8(a + 12);
  int selector = r8(a + 13);
  if ((row.basic_type != 0 && row.basic_type != 2) || (row.special_type != 1 && row.special_type != 4) ||
      selector != 3 || row.nominal() <= 0)
    throw Unavailable{strprintf("estimate id=%u basic=%d type=%d special=%d type=%d selector=%d",
                                id, row.basic, row.basic_type, row.special, row.special_type, selector)};
  for (unsigned i = 0; i < row.thresholds.size(); ++i) row.thresholds[i] = s16(r16(a + 14 + 2 * i));
  for (unsigned i = 0; i < row.times.size(); ++i) row.times[i] = r16(a + 24 + 2 * i);
  for (unsigned i = 0; i < row.weights.size(); ++i) row.weights[i] = s32(r32(a + 84 + 4 * i));
  return row;
}

struct StartAP {
  float base, scaled;
};

struct Prediction {
  calc::Bill bill;
  int lost;
};

struct Mission {
  u32 scene = 0, sortie = 0;
  std::map<u32, StartAP> ap;
  std::optional<Prediction> last;
  Clock::time_point next_log{};
};

std::mutex g_mutex;
Mission g_mission;
std::atomic<Clock::time_point> g_next{Clock::time_point::max()};

Money charge(int position, u32 vt, Money capacity, int price, Money left, std::string* log) {
  if (log) *log += strprintf("\n  weapon position=%d vt=0x%x capacity=%lld price=%d left=%lld",
                             position, vt, (long long)capacity, price, (long long)left);
  return calc::weapon(capacity, left, price);
}

// 0x7af7f0 asks the weapon for its first descriptor and current pools. The
// descriptor points to a plain parameter record. The wrapper flag overrides both pools.
Money weapon(int position, u32 w, bool empty, std::string* log) {
  if (!w) return 0;
  checked("weapon", w, 4);
  u32 vt = r32(w);
  if (vt != 0x1229060 && vt != 0x1228fc8)
    throw Unavailable{strprintf("weapon position=%d address=0x%x vt=0x%x", position, w, vt)};
  // Constructors 0x7b2d38 and 0x7aa878 embed a list of two 8-byte entries.
  u32 offset = vt == 0x1229060 ? 28 : 20;
  checked("weapon layout", w, offset + 24);
  u32 list = checked("weapon descriptors", w + offset, 24, 0x120bed8);
  int count = s32(r32(list + 20));
  if (count <= 0 || count > 2) throw Unavailable{strprintf("weapon address=0x%x descriptors=%d", w, count)};
  u32 p = checked("weapon descriptor", r32(list + 4), 48);
  Money capacity = Money(r16(p + 44)) * r16(p + 46);
  Money left = 0;
  u32 n = checked("ammunition state", r32(w + 8), 8);
  switch (r32(n)) {
    case 0x1231cf8: {
      u32 pools = checked("ammunition pools", r32(n + 4), 40, 0x1231d48);
      left = Money(s32(r32(pools + 28))) + s32(r32(pools + 36));
      break;
    }
    case 0x1231ce0:
      left = s32(r32(n + 4));
      if (left == 99999) left = 1;
      break;
    default:
      throw Unavailable{strprintf("ammunition state address=0x%x vt=0x%x", n, r32(n))};
  }
  return charge(position, vt, capacity, r16(p + 40), empty ? 0 : left, log);
}

Money ammunition(u32 controller, std::string* log) {
  Money total = 0;
  if (u32 inventory = r32(controller + 212)) {
    checked("inventory", inventory, 1356, 0x1228780);
    for (int i = 0; i < 6; ++i) {
      u32 slot = r32(inventory + 1332 + 4 * i);
      if (!slot) continue;
      checked("weapon slot", slot, 12, 0x1228750);
      total += weapon(i, r32(slot + 4), r32(slot + 8), log);
    }
  }
  // 0x7c6cc0 adds one more virtual charge (+56) to the six from 0x776528.
  u32 z = r32(controller + 288);
  if (!z) return total;
  checked("additional equipment", z, 4);
  u32 vt = r32(z);
  if (vt == 0x1228b80 || vt == 0x1228b38) {
    u32 offset = vt == 0x1228b80 ? 12 : 8;
    checked("additional weapon", z, offset + 4);
    return total + weapon(6, r32(z + offset), r32(z + 4), log);
  }
  if (vt != 0x1228bc8) throw Unavailable{strprintf("additional equipment address=0x%x vt=0x%x", z, vt)};
  checked("additional launcher", z, 32);
  u32 quantity = checked("launcher quantity", r32(z + 24), 18);
  u32 price = checked("launcher price", r32(z + 28), 42);
  int left = r32(z + 4) ? 0 : s32(r32(z + 20));
  return total + charge(6, vt, s16(r16(quantity + 16)), r16(price + 40), left, log);
}

calc::Expenses participant(u32 vector, u32 index, u32 common, std::string* log, int* base_out = nullptr) {
  u32 pilot = checked("participant", r32(vector + 4 * index), 12, 0x1223770);
  u32 ac = checked("AC", r32(pilot + 8), 736, 0x122fdf0);
  checked("AP component", ac + 716, 20, 0x1227168);
  auto it = g_mission.ap.find(ac);
  if (it == g_mission.ap.end())
    throw Unavailable{strprintf("participant=%u AC=0x%x missing AP capture at lr=0x88dce8", index, ac)};
  auto [base, scaled] = it->second;
  float current = rf32(ac + 728);
  if (!(base >= 1 && base < 0x1p31f && scaled > 0 && std::isfinite(scaled) && current >= 0 && current < 0x1p31f))
    throw Unavailable{strprintf("AC=0x%x base=%g scaled=%g current=%g", ac, base, scaled, current)};
  int lost = int(base) - int(current + 0.5f);
  if (base_out) *base_out = int(base);

  u32 controller = checked("AC controller", r32(ac + 256), 688 + 132, 0x1229ca8);
  u32 assembly = checked("assembly", controller + 688, 132, 0x120a580);
  int prices[4];
  Money frame = 0;
  for (int i = 0; i < 4; ++i) {
    u32 part = checked("frame part", assembly + 4 + 40 * i, 8, 0x120a7f0);
    u32 record = checked("frame record", r32(part + 4), 8);
    prices[i] = s32(r32(record + 4));
    frame += prices[i];
  }
  float rate = calc::repair_rate(frame, int(base), rf32(common), rf32(common + 8));
  if (log) *log += strprintf("\n  participant=%u AC=0x%x base_ap=%d scaled=%g multiplier=%g max_ap=%g "
                             "head=%d core=%d arms=%d legs=%d rate=%.9g",
                             index, ac, int(base), scaled, scaled / base, rf32(ac + 732),
                             prices[0], prices[1], prices[2], prices[3], rate);
  return {lost, ammunition(controller, log), calc::repair_charge(lost, rate)};
}

void sample(u32 sortie, Clock::time_point now) {
  Mission& m = g_mission;
  if (online::in_room()) throw Unavailable{"online room=1"};
  u32 scene = checked("mission scene", m.scene, 116, 0x121d810);
  if (r32(scene + 72) != sortie || r32(scene + 20) != sortie)
    throw Unavailable{strprintf("sortie=0x%x child=0x%x active=0x%x", sortie, r32(scene + 72), r32(scene + 20))};
  checked("sortie", sortie, 16236, 0x12141a8);
  u32 context = checked("mission context", r32(scene + 112), 44, 0x1214a50);
  checked("mission settings", context + 20, 24, 0x12147c8);
  u32 difficulty = r32(context + 36), id = r32(context + 40);
  if (r32(context + 32) || difficulty > 1 || !id)
    throw Unavailable{strprintf("mission id=%u difficulty=%u mode=%u", id, difficulty, r32(context + 32))};

  u32 manager = checked("gameplay manager", r32(sortie + 16232), 112, 0x1223b30);
  u32 timer = checked("mission timer", r32(manager + 96), 56, 0x1223a48);
  checked("embedded timer", timer + 8, 48, 0x1223a30);
  float seconds = rf32(timer + 52);
  if (!(seconds >= 0 && seconds < 0x1p31f)) throw Unavailable{strprintf("timer=0x%x seconds=%g", timer, seconds)};
  u32 begin = r32(manager + 104), end = r32(manager + 108), local = r32(manager + 88);
  bool pair = !r32(sortie + 16136);
  if (end <= begin || (end - begin) % 4 || local >= (end - begin) / 4 || (pair && end - begin < 8))
    throw Unavailable{strprintf("participants begin=0x%x end=0x%x local=%u pair=%d", begin, end, local, pair)};
  checked("participants", begin, end - begin);

  checked("parameter manager", kParams, 252, 0x1204020);
  calc::Row row = estimate(id, difficulty);
  // 0xe23c8 uses virtual +28 (0x6fd90), unlike the indexed resources.
  u32 resource = checked("common resource", r32(kParams + 240), 324, 0x1204068);
  u32 common = checked("common parameters", r32(resource + 320), 12);
  if (rf32(common) != 0.08f || rf32(common + 8) != 7.8f || !r8(common + 4))
    throw Unavailable{strprintf("common factor=%g overhead=%g enable_d=%u", rf32(common), rf32(common + 8), r8(common + 4))};
  int percent = 0;
  if (pair) {
    u32 friend_id = r32(sortie + 16156);
    percent = r8(parameter(248, friend_id, true) + 19);
    if (percent > 100) throw Unavailable{strprintf("friend id=%u share=%d", friend_id, percent)};
  }

  std::string details;
  bool first = m.next_log == Clock::time_point{};
  if (first) {
    auto& t = row.thresholds;
    details = strprintf("bill start: mission=%u difficulty=%u basic=%d type=%d special=%d type=%d "
                        "waive_ammo=%d waive_repair=%d thresholds=D:%d C:%d B:%d A:%d S:%d companion_pct=%d",
                        id, difficulty, row.basic, row.basic_type, row.special, row.special_type,
                        row.waive_ammo, row.waive_repair, t[0], t[1], t[2], t[3], t[4], percent);
  }
  int base_ap = 0;
  auto player = participant(begin, pair ? 0 : local, common, first ? &details : nullptr, &base_ap);
  calc::Expenses companion;
  if (pair) companion = participant(begin, 1, common, first ? &details : nullptr);
  // 0xe4db0 dispatches class-specific visitors. Until those are identified,
  // use nominal objective rewards and expose the uncertainty to both readers.
  auto bill = calc::settle(row, seconds, player, companion, percent);
  m.last = Prediction{bill, player.lost};
  Snapshot s{true, bill.estimated, int(seconds), bill.repair, bill.ammo, bill.gross, bill.net,
             calc::letter(bill.rank), calc::next_rank(row, bill.balance, bill.rank), base_ap - player.lost, base_ap};
  if (first) LOG_I("bill", "%s", details.c_str());
  if (now >= m.next_log) {
    LOG_I("bill", "bill: t=%d ap_lost=%d repair=%lld ammo=%lld gross=%lld net=%lld rank=%c estimated=%d",
          s.seconds, player.lost, (long long)s.repair, (long long)s.ammo, (long long)s.gross, (long long)s.net,
          s.rank, s.estimated);
    m.next_log = now + std::chrono::seconds(5);
  }
  publish(s);
}

void compare(u32 scene, u32 result) {
  checked("debrief mission", scene, 196, 0x121d810);
  if (result != scene + 120)
    throw Unavailable{strprintf("result=0x%x expected=0x%x", result, scene + 120)};
  checked("debrief result", result, 76);
  if (!g_mission.last) throw Unavailable{strprintf("no valid sample for mission=0x%x", scene)};
  const auto& [bill, lost] = *g_mission.last;
  auto field = [](const char* name, Money port, Money game) {
    LOG_I("bill", "bill check %s port=%lld game=%lld %s", name, (long long)port, (long long)game,
          port == game ? "match" : "differs");
  };
  auto value = [result](u32 offset) -> Money { return s32(r32(result + offset)); };
  field("basic", bill.basic, value(0));
  field("special", bill.special, value(4));
  field("ammo", bill.ammo, value(12) + value(32));
  field("repair", bill.repair, value(16) + value(36));
  field("ap_lost", lost, value(24));
  field("balance", bill.balance, value(60));
  field("net", bill.net, value(64));
  int rank = s32(r32(result + 68));
  LOG_I("bill", "bill check rank port=%c game=%c (%d) %s", calc::letter(bill.rank),
        rank >= 0 && rank <= 5 ? calc::letter(rank) : '?', rank, rank == bill.rank ? "match" : "differs");
}

void finish() {
  if (!g_mission.scene) return;
  g_next.store(Clock::time_point::max(), std::memory_order_relaxed);
  g_mission = {};
  publish({});
}

void start(u32 scene) {
  std::lock_guard lock(g_mutex);
  finish();
  try {
    checked("mission scene", scene, 116, 0x121d810);
    u32 sortie = checked("mission sortie", r32(scene + 72), 16236, 0x12141a8);
    g_mission.scene = scene;
    g_mission.sortie = sortie;
    g_next.store(Clock::time_point{}, std::memory_order_relaxed);
  } catch (const Unavailable& e) {
    LOG_I("bill", "bill unavailable: %s", e.reason.c_str());
    publish({});
  }
}

void update(u32 sortie) {
  auto now = Clock::now();
  if (now < g_next.load(std::memory_order_relaxed)) return;
  std::lock_guard lock(g_mutex);
  if (!g_mission.scene || now < g_next.load(std::memory_order_relaxed)) return;
  if (sortie != g_mission.sortie) {
    LOG_I("bill", "bill unavailable: sortie=0x%x expected=0x%x", sortie, g_mission.sortie);
    finish();
    return;
  }
  g_next.store(now + std::chrono::seconds(1), std::memory_order_relaxed);
  try {
    sample(sortie, now);
  } catch (const Unavailable& e) {
    g_mission.last.reset();
    LOG_I("bill", "bill unavailable: %s", e.reason.c_str());
    publish({});
  }
}

}  // namespace

Snapshot snapshot() {
  std::lock_guard lock(g_snapshot_mutex);
  return g_snapshot;
}

}  // namespace rt::game::mission_bill

namespace ppu {
namespace bill = rt::game::mission_bill;

void hook_bill_mission(Ctx& ctx, void (*orig)(Ctx&)) {
  bill::start(u32(ctx.r[3]));
  orig(ctx);
}

void hook_bill_ap(Ctx& ctx, void (*orig)(Ctx&)) {
  // 0x88db08 keeps unscaled AP in FPR31 only on this branch. No guest
  // dereference here. The sample validates the AC before using its capture.
  if (ctx.lr == 0x88dce8 && u32(ctx.r[3]) >= 716) {
    std::lock_guard lock(bill::g_mutex);
    if (bill::g_mission.scene)
      bill::g_mission.ap[u32(ctx.r[3]) - 716] = {float(ctx.f[31]), float(ctx.f[1])};
  }
  orig(ctx);
}

void hook_bill_update(Ctx& ctx, void (*orig)(Ctx&)) {
  u32 sortie = u32(ctx.r[3]);
  orig(ctx);
  bill::update(sortie);
}

void hook_bill_result(Ctx& ctx, void (*orig)(Ctx&)) {
  {
    std::lock_guard lock(bill::g_mutex);
    if (bill::g_mission.scene) {
      try {
        if (bill::g_mission.scene != u32(ctx.r[3]))
          throw bill::Unavailable{acfa::strprintf("debrief mission=0x%x expected=0x%x", u32(ctx.r[3]), bill::g_mission.scene)};
        bill::compare(u32(ctx.r[3]), u32(ctx.r[4]));
      } catch (const bill::Unavailable& e) {
        LOG_I("bill", "bill check unavailable: %s", e.reason.c_str());
      }
      bill::finish();
    }
  }
  orig(ctx);
}

// 0x44f978 releases the gameplay manager, including on exits without a debrief.
void hook_bill_exit(Ctx& ctx, void (*orig)(Ctx&)) {
  {
    std::lock_guard lock(bill::g_mutex);
    if (bill::g_mission.sortie == u32(ctx.r[3])) bill::finish();
  }
  orig(ctx);
}

}  // namespace ppu
