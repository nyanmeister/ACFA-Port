// HLE: sceNp (PlayStation Network). There is no PSN account. With online play off the library
// initializes and its local objects (callbacks, handlers, contexts) work, the manager status is
// OFFLINE, and every operation that needs the network fails with the error the library reports
// when the user is not signed in. With online play on (online/session.h) the player is reported
// as signed in, under the name from the settings.
#include <algorithm>
#include <chrono>
#include <cstring>
#include <optional>
#include <set>
#include <string_view>
#include <thread>

#include "runtime/hle.h"
#include "runtime/memory.h"
#include "runtime/online/np_layouts.h"
#include "runtime/online/session.h"
#include "runtime/sysutil.h"

namespace rt {
namespace {

constexpr s32 SCE_NP_ERROR_NOT_INITIALIZED = s32(0x8002aa01);
constexpr s32 SCE_NP_ERROR_ALREADY_INITIALIZED = s32(0x8002aa02);
constexpr s32 SCE_NP_ERROR_INVALID_ARGUMENT = s32(0x8002aa03);
constexpr s32 SCE_NP_ERROR_ID_NOT_FOUND = s32(0x8002aa06);
constexpr s32 SCE_NP_ERROR_OFFLINE = s32(0x8002aa0c);
constexpr s32 SCE_NP_ERROR_INSUFFICIENT_BUFFER = s32(0x8002aa0f);
constexpr s32 SCE_NP_BASIC_ERROR_NOT_INITIALIZED = s32(0x8002a662);
constexpr s32 SCE_NP_BASIC_ERROR_INVALID_ARGUMENT = s32(0x8002a665);
constexpr s32 SCE_NP_BASIC_ERROR_NO_EVENT = s32(0x8002a66a);
constexpr s32 SCE_NP_BASIC_ERROR_EXCEEDS_MAX = s32(0x8002a66b);
constexpr s32 SCE_NP_BASIC_ERROR_NOT_REGISTERED = s32(0x8002a66d);
constexpr s32 SCE_NP_UTIL_ERROR_INVALID_ARGUMENT = s32(0x8002ab01);
constexpr s32 SCE_NP_UTIL_ERROR_NOT_MATCH = s32(0x8002ab0f);
constexpr s32 SCE_NP_COMMUNITY_ERROR_ALREADY_INITIALIZED = s32(0x8002a101);
constexpr s32 SCE_NP_COMMUNITY_ERROR_NOT_INITIALIZED = s32(0x8002a102);
constexpr s32 SCE_NP_COMMUNITY_ERROR_INVALID_ARGUMENT = s32(0x8002a104);
constexpr s32 SCE_NP_COMMUNITY_ERROR_NO_LOGIN = s32(0x8002a106);
constexpr s32 SCE_NP_COMMUNITY_ERROR_TOO_MANY_OBJECTS = s32(0x8002a107);
constexpr s32 SCE_NP_COMMUNITY_ERROR_INVALID_ID = s32(0x8002a1a3);
constexpr s32 SCE_NP_MATCHING_ERROR_NOT_INITIALIZED = s32(0x8002a701);
constexpr s32 SCE_NP_MATCHING_ERROR_INVALID_ARG = s32(0x8002a703);
constexpr s32 SCE_NP_MATCHING_ERROR_CTX_NOT_FOUND = s32(0x8002a709);
constexpr s32 SCE_NP_MATCHING_ERROR_ROOM_NOT_FOUND = s32(0x8002a70b);
constexpr s32 SCE_NP_MATCHING_ERROR_CTX_MAX = s32(0x8002a716);
constexpr s32 SCE_NP_MATCHING_ERROR_BUSY = s32(0x8002a719);
constexpr s32 SCE_NP_SIGNALING_ERROR_NOT_INITIALIZED = s32(0x8002a801);
constexpr s32 SCE_NP_SIGNALING_ERROR_CTX_NOT_FOUND = s32(0x8002a805);
constexpr s32 SCE_NP_SIGNALING_ERROR_CONN_NOT_FOUND = s32(0x8002a80e);
constexpr s32 SCE_NP_SIGNALING_ERROR_CTX_MAX = s32(0x8002a812);
constexpr s32 SCE_NP_SIGNALING_ERROR_INVALID_ARGUMENT = s32(0x8002a815);
constexpr s32 SCE_NP_MANAGER_STATUS_OFFLINE = -1, SCE_NP_MANAGER_STATUS_ONLINE = 3;
constexpr u32 kMinPoolSize = 128 * 1024;

std::mutex g_mu;
bool g_init = false, g_score_init = false;
u32 g_manager_cb = 0, g_manager_cb_arg = 0;
u32 g_basic_handler = 0, g_basic_arg = 0;
// Local context ids (contexts hold no network state while offline).
std::map<s32, bool> g_score_title_ctx, g_score_trans_ctx;
s32 g_next_score_id = 1;
u32 g_next_matching_id = 1, g_next_signaling_id = 1;
bool g_logged_offline = false;

s32 offline_locked(const char* fn, s32 err) {
  if (!g_logged_offline) {
    g_logged_offline = true;
    LOG_W("np", "%s: PlayStation Network is unavailable in this port (offline); online features fail", fn);
  }
  return err;
}
s32 offline(const char* fn, s32 err) {
  std::lock_guard lk(g_mu);
  return offline_locked(fn, err);
}
void close_online_contexts();
bool np_init() {
  std::lock_guard lk(g_mu);
  return g_init;
}

// ---- core ----
s32 sceNpInit(u32 poolsize, u32 poolptr) {
  std::lock_guard lk(g_mu);
  if (g_init) return SCE_NP_ERROR_ALREADY_INITIALIZED;
  if (!poolsize || !poolptr) return SCE_NP_ERROR_INVALID_ARGUMENT;
  if (poolsize < kMinPoolSize) return SCE_NP_ERROR_INSUFFICIENT_BUFFER;
  g_init = true;
  if (online::active()) LOG_I("np", "sceNpInit: online as %s", online::endpoint().identity().id.c_str());
  else LOG_I("np", "sceNpInit: offline (no PSN account; manager status OFFLINE)");
  return CELL_OK;
}
s32 sceNpTerm() {
  std::lock_guard lk(g_mu);
  if (!g_init) return SCE_NP_ERROR_NOT_INITIALIZED;
  g_init = false;
  close_online_contexts();
  g_manager_cb = g_manager_cb_arg = 0;
  g_basic_handler = g_basic_arg = 0;
  return CELL_OK;
}

// ---- manager ----
s32 sceNpManagerGetStatus(Ptr<bes32> status) {
  if (!np_init()) return SCE_NP_ERROR_NOT_INITIALIZED;
  if (!status) return SCE_NP_ERROR_INVALID_ARGUMENT;
  *status = online::active() ? SCE_NP_MANAGER_STATUS_ONLINE : SCE_NP_MANAGER_STATUS_OFFLINE;
  return CELL_OK;
}
s32 sceNpManagerRegisterCallback(u32 cb, u32 arg) {
  std::lock_guard lk(g_mu);
  if (!g_init) return SCE_NP_ERROR_NOT_INITIALIZED;
  if (!cb) return SCE_NP_ERROR_INVALID_ARGUMENT;
  g_manager_cb = cb;
  g_manager_cb_arg = arg;
  return CELL_OK;
}
s32 sceNpManagerUnregisterCallback() {
  std::lock_guard lk(g_mu);
  if (!g_init) return SCE_NP_ERROR_NOT_INITIALIZED;
  g_manager_cb = g_manager_cb_arg = 0;
  return CELL_OK;
}
s32 manager_query(const char* fn, u32 out, u32 out2 = 1) {
  if (!np_init()) return SCE_NP_ERROR_NOT_INITIALIZED;
  if (!out || !out2) return SCE_NP_ERROR_INVALID_ARGUMENT;
  if (online::active()) {
    // The game asks for all three before it creates its matching and signaling contexts, and
    // goes on only when each succeeds (an empty avatar address included).
    const std::string f = fn;
    const auto me = online::endpoint().identity();
    if (f == "sceNpManagerGetNpId") {  // SceNpId: the id's text (16) + terminator and padding, 36 in all
      std::memset(ppu::mem() + out, 0, 36);
      std::memcpy(ppu::mem() + out, me.id.data(), std::min<size_t>(me.id.size(), 16));
    } else if (f == "sceNpManagerGetOnlineName") {  // text (48) + terminator and padding, 52 in all
      std::memset(ppu::mem() + out, 0, 52);
      std::memcpy(ppu::mem() + out, me.name.data(), std::min<size_t>(me.name.size(), 48));
    } else if (f == "sceNpManagerGetAvatarUrl") {  // text (127) + terminator
      std::memset(ppu::mem() + out, 0, 128);
    } else {  // network time: a CellRtcTick, microseconds since 0001-01-01
      const u64 kUnixEpoch = 62135596800000000ull;
      u64 us = u64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
      ppu::w64(out, kUnixEpoch + us);
    }
    return CELL_OK;
  }
  return offline(fn, SCE_NP_ERROR_OFFLINE);
}
s32 sceNpManagerGetNpId(u32 npid) { return manager_query("sceNpManagerGetNpId", npid); }
s32 sceNpManagerGetOnlineName(u32 name) { return manager_query("sceNpManagerGetOnlineName", name); }
s32 sceNpManagerGetAvatarUrl(u32 url) { return manager_query("sceNpManagerGetAvatarUrl", url); }
s32 sceNpManagerGetNetworkTime(u32 tick) { return manager_query("sceNpManagerGetNetworkTime", tick); }
// Parental-control state of the local user. This port configures no parental-control
// restrictions, so content and chat are reported as unrestricted (the age is then unused and
// reported as 0). Games read these outputs without checking the result.
bool g_logged_restrictions = false;
void log_restrictions(const char* fn) {
  std::lock_guard lk(g_mu);
  if (g_logged_restrictions) return;
  g_logged_restrictions = true;
  LOG_I("np", "%s: no parental-control restrictions are configured in this port; reported as unrestricted", fn);
}
s32 sceNpManagerGetChatRestrictionFlag(Ptr<bes32> restricted) {
  if (!np_init()) return SCE_NP_ERROR_NOT_INITIALIZED;
  if (!restricted) return SCE_NP_ERROR_INVALID_ARGUMENT;
  *restricted = 0;
  log_restrictions("sceNpManagerGetChatRestrictionFlag");
  return CELL_OK;
}
s32 sceNpManagerGetContentRatingFlag(Ptr<bes32> restricted, Ptr<bes32> age) {
  if (!np_init()) return SCE_NP_ERROR_NOT_INITIALIZED;
  if (!restricted || !age) return SCE_NP_ERROR_INVALID_ARGUMENT;
  *restricted = 0;
  *age = 0;
  log_restrictions("sceNpManagerGetContentRatingFlag");
  return CELL_OK;
}

// ---- basic (friends, presence, players history) ----
s32 sceNpBasicRegisterContextSensitiveHandler(u32 comm_id, u32 handler, u32 arg) {
  std::lock_guard lk(g_mu);
  if (!g_init) return SCE_NP_BASIC_ERROR_NOT_INITIALIZED;
  if (g_basic_handler) return SCE_NP_BASIC_ERROR_EXCEEDS_MAX;
  if (!comm_id || !handler) return SCE_NP_BASIC_ERROR_INVALID_ARGUMENT;
  g_basic_handler = handler;  // no events are ever delivered while offline
  g_basic_arg = arg;
  return CELL_OK;
}
s32 sceNpBasicUnregisterHandler() {
  std::lock_guard lk(g_mu);
  if (!g_init) return SCE_NP_BASIC_ERROR_NOT_INITIALIZED;
  if (!g_basic_handler) return SCE_NP_BASIC_ERROR_NOT_REGISTERED;
  g_basic_handler = g_basic_arg = 0;
  return CELL_OK;
}
s32 sceNpBasicGetEvent(u32 event, u32 from, u32 data, u32 size) {
  std::lock_guard lk(g_mu);
  if (!g_init) return SCE_NP_BASIC_ERROR_NOT_INITIALIZED;
  if (!g_basic_handler) return SCE_NP_BASIC_ERROR_NOT_REGISTERED;
  if (!event || !from || !data || !size) return SCE_NP_BASIC_ERROR_INVALID_ARGUMENT;
  return SCE_NP_BASIC_ERROR_NO_EVENT;
}
s32 sceNpBasicGetFriendListEntryCount(u32 count) {
  if (!np_init()) return SCE_NP_BASIC_ERROR_NOT_INITIALIZED;
  if (!count) return SCE_NP_BASIC_ERROR_INVALID_ARGUMENT;
  return offline("sceNpBasicGetFriendListEntryCount", SCE_NP_ERROR_ID_NOT_FOUND);
}
s32 sceNpBasicGetFriendListEntry(u32 index, u32 npid) {
  if (!np_init()) return SCE_NP_BASIC_ERROR_NOT_INITIALIZED;
  if (!npid) return SCE_NP_BASIC_ERROR_INVALID_ARGUMENT;
  return offline("sceNpBasicGetFriendListEntry", SCE_NP_ERROR_ID_NOT_FOUND);
}
s32 sceNpBasicGetMatchingInvitationEntryCount(u32 count) {
  {
    std::lock_guard lk(g_mu);
    if (!g_init) return SCE_NP_BASIC_ERROR_NOT_INITIALIZED;
    if (!g_basic_handler) return SCE_NP_BASIC_ERROR_NOT_REGISTERED;
  }
  if (!count) return SCE_NP_BASIC_ERROR_INVALID_ARGUMENT;
  return offline("sceNpBasicGetMatchingInvitationEntryCount", SCE_NP_ERROR_ID_NOT_FOUND);
}
s32 sceNpBasicAddPlayersHistory(u32 npid, u32 description) {
  if (!np_init()) return SCE_NP_BASIC_ERROR_NOT_INITIALIZED;
  if (!npid || !ppu::r8(npid)) return SCE_NP_BASIC_ERROR_INVALID_ARGUMENT;
  // Players met online are recorded by the system; there are none while offline.
  return offline("sceNpBasicAddPlayersHistory", SCE_NP_ERROR_OFFLINE);
}

// ---- utilities ----
s32 sceNpUtilCmpNpId(u32 id1, u32 id2) {
  if (!id1 || !id2) return SCE_NP_UTIL_ERROR_INVALID_ARGUMENT;
  // SceNpId: handle.data[16] + term + dummy[3], opt[8], reserved[8].
  std::string a = read_cstr(id1, 16), b = read_cstr(id2, 16);
  if (a != b) return SCE_NP_UTIL_ERROR_NOT_MATCH;
  u8 oa[8], ob[8];
  for (int i = 0; i < 8; ++i) {
    oa[i] = ppu::r8(id1 + 20 + i);
    ob[i] = ppu::r8(id2 + 20 + i);
  }
  if (std::memcmp(oa, ob, 4) != 0) return SCE_NP_UTIL_ERROR_NOT_MATCH;
  if (oa[4] && ob[4] && std::memcmp(oa + 4, ob + 4, 4) != 0) return SCE_NP_UTIL_ERROR_NOT_MATCH;
  return CELL_OK;
}

// ---- score (rankings) ----
s32 sceNpScoreInit() {
  std::lock_guard lk(g_mu);
  if (g_score_init) return SCE_NP_COMMUNITY_ERROR_ALREADY_INITIALIZED;
  if (!g_init) return SCE_NP_ERROR_NOT_INITIALIZED;
  g_score_init = true;
  return CELL_OK;
}
s32 sceNpScoreTerm() {
  std::lock_guard lk(g_mu);
  if (!g_score_init) return SCE_NP_COMMUNITY_ERROR_NOT_INITIALIZED;
  g_score_init = false;
  g_score_title_ctx.clear();
  g_score_trans_ctx.clear();
  return CELL_OK;
}
s32 sceNpScoreCreateTitleCtx(u32 comm_id, u32 passphrase, u32 self_npid) {
  std::lock_guard lk(g_mu);
  if (!g_score_init) return SCE_NP_COMMUNITY_ERROR_NOT_INITIALIZED;
  if (!comm_id || !passphrase || !self_npid) return SCE_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
  if (g_score_title_ctx.size() >= 32) return SCE_NP_COMMUNITY_ERROR_TOO_MANY_OBJECTS;
  s32 id = g_next_score_id++;
  g_score_title_ctx[id] = true;
  return id;
}
s32 sceNpScoreDestroyTitleCtx(s32 id) {
  std::lock_guard lk(g_mu);
  if (!g_score_init) return SCE_NP_COMMUNITY_ERROR_NOT_INITIALIZED;
  return g_score_title_ctx.erase(id) ? CELL_OK : SCE_NP_COMMUNITY_ERROR_INVALID_ID;
}
s32 sceNpScoreCreateTransactionCtx(s32 title_ctx) {
  std::lock_guard lk(g_mu);
  if (!g_score_init) return SCE_NP_COMMUNITY_ERROR_NOT_INITIALIZED;
  if (!g_score_title_ctx.count(title_ctx)) return SCE_NP_COMMUNITY_ERROR_INVALID_ID;
  // Creating a transaction needs a signed-in user.
  return offline_locked("sceNpScoreCreateTransactionCtx", SCE_NP_COMMUNITY_ERROR_NO_LOGIN);
}
s32 sceNpScoreDestroyTransactionCtx(s32 id) {
  std::lock_guard lk(g_mu);
  if (!g_score_init) return SCE_NP_COMMUNITY_ERROR_NOT_INITIALIZED;
  return g_score_trans_ctx.erase(id) ? CELL_OK : SCE_NP_COMMUNITY_ERROR_INVALID_ID;
}
s32 sceNpScoreAbortTransaction(s32 id) {
  std::lock_guard lk(g_mu);
  if (!g_score_init) return SCE_NP_COMMUNITY_ERROR_NOT_INITIALIZED;
  return g_score_trans_ctx.count(id) ? CELL_OK : SCE_NP_COMMUNITY_ERROR_INVALID_ID;
}
s32 score_request(const char* fn) {
  {
    std::lock_guard lk(g_mu);
    if (!g_score_init) return SCE_NP_COMMUNITY_ERROR_NOT_INITIALIZED;
  }
  return offline(fn, SCE_NP_COMMUNITY_ERROR_NO_LOGIN);
}
s32 sceNpScoreGetGameData(ppu::Ctx&) { return score_request("sceNpScoreGetGameData"); }
s32 sceNpScoreGetRankingByNpId(ppu::Ctx&) { return score_request("sceNpScoreGetRankingByNpId"); }
s32 sceNpScoreGetRankingByRange(ppu::Ctx&) { return score_request("sceNpScoreGetRankingByRange"); }
s32 sceNpScoreRecordGameData(ppu::Ctx&) { return score_request("sceNpScoreRecordGameData"); }
s32 sceNpScoreRecordScore(ppu::Ctx&) { return score_request("sceNpScoreRecordScore"); }

// ---- matching (rooms and lobby GUI) ----
namespace np = online::np;
using online::Attr;
using online::Room;
using online::RoomId;
constexpr RoomId kLobby{'N','P','W','R','0','0','2','7','5'};

struct Handler {
  u32 fn = 0, arg = 0;
};

// GUI results have no request id. Reserve key zero for the one outstanding GUI operation.
struct Result {
  u32 event = 0, start = 1, total = 0;
  Room room;
  std::vector<Room> rooms;
};

struct Gui {
  u32 ctx, event;
  Handler handler;
  u32 start = 1, limit = 20;
  RoomId id{};
  std::vector<Attr> attrs{};
  std::vector<np::Condition> conditions{};
};

struct Matching {
  u32 ctx = 0, next_req = 1;
  Handler handler;
  std::map<RoomId, online::Addr> hosts;
  std::map<u32, Result> results;
  std::optional<Gui> pending;
  bool busy = false;
} g_match;

struct Signaling {
  std::map<u32, Handler> handlers;
  std::map<u32, u32> contexts;  // connection id -> context
} g_signal;

std::condition_variable_any g_ready;
bool g_working = false;

// All context state and event posting are serialized by g_mu. Never hold it across guest code.
void log_call(const char* fn) {
  static std::set<std::string_view> seen;
  if (seen.insert(fn).second) LOG_I("np", "%s", fn);
}

const u8* read_bytes(u32 addr, u32 size) {
  return addr && vm::committed(addr, size) ? ppu::mem() + addr : nullptr;
}

s32 matching_request(const char* fn, u32 ctx, bool posted = false) {
  log_call(fn);
  if (!g_init) return SCE_NP_MATCHING_ERROR_NOT_INITIALIZED;
  if (!ctx || g_match.ctx != ctx) return SCE_NP_MATCHING_ERROR_CTX_NOT_FOUND;
  // The game fetches ROOM_DISAPPEARED twice after the link has gone down.
  return posted || online::active() ? CELL_OK : offline_locked(fn, SCE_NP_ERROR_OFFLINE);
}

bool live_matching(u32 ctx) {
  std::lock_guard lk(g_mu);
  return g_match.ctx == ctx;
}

void post_gui(u32 ctx, Handler h, u32 event, s32 error = 0) {
  LOG_D("np", "GUI ctx=%u event=%u error=0x%08x", ctx, event, u32(error));
  sysutil::post_callback([=](ppu::Ctx& cpu) {
    if (live_matching(ctx)) hle::call_guest(cpu, h.fn, {ctx, event, u64(s64(error)), h.arg});
  });
}

void post_room(u32 event, Room room = {}, u32 request_out = 0) {
  u32 ctx = g_match.ctx, req = g_match.next_req++;
  if (!g_match.next_req) g_match.next_req = 1;
  if (request_out) ppu::w32(request_out, req);
  Result& result = g_match.results[req];
  result.event = event;
  result.room = std::move(room);
  Handler h = g_match.handler;
  LOG_D("np", "room ctx=%u req=%u event=%u members=%zu", ctx, req, event, result.room.members.size());
  sysutil::post_callback([=](ppu::Ctx& cpu) {
    if (live_matching(ctx)) hle::call_guest(cpu, h.fn, {ctx, req, event, 0, h.arg});
  });
}

void close_matching() {
  online::endpoint().on_room_event({});
  online::endpoint().leave_room();
  g_signal.contexts.clear();
  g_match = {};
  g_ready.notify_all();
}

void close_online_contexts() {
  close_matching();
  online::endpoint().on_conn_event({});
  g_signal.handlers.clear();
}

// The worker owns copies of the inputs. Only search and join wait for network replies.
void matching_worker(std::stop_token stop) {
  auto& ep = online::endpoint();
  std::unique_lock lk(g_mu);
  for (;;) {
    g_working = false;
    g_ready.notify_all();
    if (!g_ready.wait(lk, stop, [] { return g_match.pending.has_value(); })) break;
    g_working = true;
    Gui q = std::move(*g_match.pending);
    g_match.pending.reset();
    Result result;
    result.event = q.event;
    s32 error = 0;
    if (q.event == 1) {
      u32 slots = 2;
      for (const Attr& a : q.attrs)
        if (a.type == 2 && a.id == 1) slots = a.number;
      result.room = ep.create_room(q.attrs, slots);
    }
    if (q.event == 11 || q.event == 4) {
      lk.unlock();
      auto rooms = ep.search();
      std::erase_if(rooms, [&](const Room& r) { return !np::matches(r, q.conditions); });
      result.start = q.start;
      result.total = u32(rooms.size());
      for (size_t i = q.start - 1; i < rooms.size() && result.rooms.size() < q.limit; ++i) {
        rooms[i].attrs = np::requested(rooms[i], q.attrs);
        result.rooms.push_back(std::move(rooms[i]));
      }
      lk.lock();
      if (q.ctx != g_match.ctx) continue;
      LOG_D("np", "search results=%zu total=%u", result.rooms.size(), result.total);
      g_match.hosts.clear();
      for (const Room& r : result.rooms) g_match.hosts[r.id] = r.host;
      if (q.event == 4 && !result.rooms.empty()) q.id = result.rooms.front().id;
    }
    if (q.event == 2 || q.event == 4) {
      auto it = g_match.hosts.find(q.id);
      if (it == g_match.hosts.end()) {
        error = SCE_NP_MATCHING_ERROR_ROOM_NOT_FOUND;
      } else {
        online::Addr host = it->second;
        std::string why;
        lk.unlock();
        bool joined = ep.join_room(q.id, host, &result.room, &why);
        lk.lock();
        if (q.ctx != g_match.ctx) {
          if (joined) ep.leave_room();
          continue;
        }
        if (!joined) {
          LOG_D("np", "join failed: %s", why.c_str());
          error = SCE_NP_MATCHING_ERROR_ROOM_NOT_FOUND;
        } else if (q.event == 4) {
          result.room.attrs = std::move(result.rooms.front().attrs);
          result.rooms.clear();
        }
      }
    }
    if (!online::active()) error = SCE_NP_ERROR_OFFLINE;
    if (!error) g_match.results.emplace(0, std::move(result));
    g_match.busy = false;
    post_gui(q.ctx, q.handler, q.event, error);
    post_gui(q.ctx, q.handler, 9);  // COMMON_UNLOAD wakes the waiter even on failure.
  }
  close_online_contexts();
}

s32 sceNpMatchingCreateCtx(u32 npid, u32 handler, u32 arg, Ptr<be32> ctx_id) {
  std::lock_guard lk(g_mu);
  log_call(__func__);
  if (!g_init) return SCE_NP_MATCHING_ERROR_NOT_INITIALIZED;
  if (!npid || !handler || !ctx_id) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
  if (g_match.ctx) return SCE_NP_MATCHING_ERROR_CTX_MAX;
  u32 id = g_next_matching_id++;
  if (!g_next_matching_id) g_next_matching_id = 1;
  g_match.ctx = id;
  g_match.handler = {handler, arg};
  *ctx_id = id;
  static std::jthread worker(matching_worker);
  online::endpoint().on_room_event([id](online::RoomEvent e, const Room& room, const online::Member& who) {
    std::lock_guard lk(g_mu);
    if (id != g_match.ctx) return;
    Room status;
    status.id = room.id;
    // The game removes every member listed in MEMBER_LEAVE.
    if (e != online::RoomEvent::RoomGone) status.members.push_back(who);
    post_room(e == online::RoomEvent::MemberJoined ? 5 : e == online::RoomEvent::MemberLeft ? 6 : 7,
              std::move(status));
  });
  return CELL_OK;
}

s32 sceNpMatchingDestroyCtx(u32 id) {
  std::lock_guard lk(g_mu);
  log_call(__func__);
  if (!g_init) return SCE_NP_MATCHING_ERROR_NOT_INITIALIZED;
  if (!id || id != g_match.ctx) return SCE_NP_MATCHING_ERROR_CTX_NOT_FOUND;
  close_matching();
  return CELL_OK;
}

s32 start_gui(const char* fn, Gui q, u32 attrs, u32 conditions = 0, u32 range = 0, u32 room = 0) {
  std::lock_guard lk(g_mu);
  if (s32 err = matching_request(fn, q.ctx)) return err;
  if (g_match.busy || g_match.results.count(0)) return SCE_NP_MATCHING_ERROR_BUSY;
  if (q.event != 11 && online::endpoint().in_room()) return SCE_NP_MATCHING_ERROR_BUSY;
  if (!q.handler.fn || !np::read_attributes(attrs, read_bytes, q.attrs, q.event != 1) ||
      !np::read_conditions(conditions, read_bytes, q.conditions)) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
  if (q.event == 11) {
    if (!read_bytes(range, 8)) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
    q.start = ppu::r32(range);
    q.limit = std::min(ppu::r32(range + 4), 20u);
    if (!q.start) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
  } else if (q.event == 2) {
    if (!read_bytes(room, 28)) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
    std::memcpy(q.id.data(), ppu::mem() + room, q.id.size());
  } else if (q.event == 4) q.limit = 1;
  post_gui(q.ctx, q.handler, 8);
  g_match.busy = true;
  g_match.pending = std::move(q);
  g_ready.notify_one();
  return CELL_OK;
}

s32 sceNpMatchingCreateRoomGUI(u32 ctx, u32 comm, u32 attrs, u32 handler, u32 arg) {
  return start_gui(__func__, {ctx, 1, {handler, arg}}, attrs);
}
s32 sceNpMatchingGetRoomListLimitGUI(u32 ctx, u32 comm, u32 range, u32 cond, u32 attrs, u32 handler, u32 arg) {
  return start_gui(__func__, {ctx, 11, {handler, arg}}, attrs, cond, range);
}
s32 sceNpMatchingJoinRoomGUI(u32 ctx, u32 room, u32 handler, u32 arg) {
  return start_gui(__func__, {ctx, 2, {handler, arg}}, 0, 0, 0, room);
}
s32 sceNpMatchingSearchJoinRoomGUI(u32 ctx, u32 comm, u32 cond, u32 attrs, u32 handler, u32 arg) {
  return start_gui(__func__, {ctx, 4, {handler, arg}}, attrs, cond);
}

s32 get_result(u32 req, u32 buf, u32 size, u32 event) {
  auto it = g_match.results.find(req);
  if (it == g_match.results.end()) return SCE_NP_ERROR_ID_NOT_FOUND;
  if (!read_bytes(size, 4) || !read_bytes(event, 4)) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
  const Result& r = it->second;
  std::vector<u8> bytes;
  if (!req) {
    if (r.event == 11) bytes = np::room_list(buf, kLobby, r.start, r.total, r.rooms);
    else bytes = np::joined_room(buf, kLobby, r.room, r.event == 4);
  } else if (r.event == 5 || r.event == 6 || r.event == 7) {
    bytes = np::room_status(buf, r.room);
  }
  u32 capacity = buf ? ppu::r32(size) : 0;
  ppu::w32(size, u32(bytes.size()));
  ppu::w32(event, r.event);
  if (!buf) return CELL_OK;
  if (capacity < bytes.size()) return SCE_NP_ERROR_INSUFFICIENT_BUFFER;
  if (!bytes.empty()) {
    if (!read_bytes(buf, u32(bytes.size()))) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
    std::memcpy(ppu::mem() + buf, bytes.data(), bytes.size());
  }
  g_match.results.erase(it);
  return CELL_OK;
}

s32 sceNpMatchingGetResult(u32 ctx, u32 req, u32 buf, u32 size, u32 event) {
  std::lock_guard lk(g_mu);
  if (s32 err = matching_request(__func__, ctx, g_match.results.contains(req))) return err;
  return req ? get_result(req, buf, size, event) : SCE_NP_MATCHING_ERROR_INVALID_ARG;
}

s32 sceNpMatchingGetResultGUI(u32 buf, u32 size, u32 event) {
  std::lock_guard lk(g_mu);
  if (s32 err = matching_request(__func__, g_match.ctx, g_match.results.contains(0))) return err;
  return get_result(0, buf, size, event);
}

s32 change_room(const char* fn, u32 ctx, u32 id, u32 req, u32 event, u32 value) {
  std::lock_guard lk(g_mu);
  if (s32 err = matching_request(fn, ctx)) return err;
  if (!read_bytes(req, 4) || !read_bytes(id, 28)) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
  Room room;
  auto& ep = online::endpoint();
  if (!ep.in_room(&room) || std::memcmp(room.id.data(), ppu::mem() + id, room.id.size()))
    return SCE_NP_MATCHING_ERROR_ROOM_NOT_FOUND;
  if (event == 2) {
    ep.leave_room();
    g_signal.contexts.clear();
  } else {
    if (std::none_of(room.members.begin(), room.members.end(), [me = ep.identity()](const online::Member& m) {
          return m.owner && m.id == me.id;
        }))
      return SCE_NP_MATCHING_ERROR_INVALID_ARG;
    std::vector<Attr> attrs;
    if (event == 16) attrs.push_back({2, 7, false, value, {}});
    else if (!np::read_attributes(value, read_bytes, attrs)) return SCE_NP_MATCHING_ERROR_INVALID_ARG;
    ep.set_room_attrs(attrs);
  }
  post_room(event, {}, req);
  return CELL_OK;
}

s32 sceNpMatchingLeaveRoom(u32 ctx, u32 id, u32 req) {
  return change_room(__func__, ctx, id, req, 2, 0);
}
s32 sceNpMatchingSetRoomInfo(u32 ctx, u32 lobby, u32 id, u32 attrs, u32 req) {
  return change_room(__func__, ctx, id, req, 10, attrs);
}
s32 sceNpMatchingSetRoomSearchFlag(u32 ctx, u32 lobby, u32 id, u32 hidden, u32 req) {
  return change_room(__func__, ctx, id, req, 16, hidden);
}

// There is no invitation service, ownership transfer or kick. Fail before accepting a request
// so the game never waits for a completion.
s32 unsupported(const char* fn, u32 ctx) {
  std::lock_guard lk(g_mu);
  if (s32 err = matching_request(fn, ctx)) return err;
  return SCE_NP_ERROR_OFFLINE;
}
s32 sceNpMatchingAcceptInvitationGUI(u32 ctx) { return unsupported(__func__, ctx); }
s32 sceNpMatchingSendInvitationGUI(u32 ctx) { return unsupported(__func__, ctx); }
s32 sceNpMatchingGrantOwnership(u32 ctx) { return unsupported(__func__, ctx); }
s32 sceNpMatchingKickRoomMember(u32 ctx) { return unsupported(__func__, ctx); }

// ---- signaling (peer-to-peer connections) ----
void connection_event(u32 conn, online::ConnEvent e) {
  std::lock_guard lk(g_mu);
  auto it = g_signal.contexts.find(conn);
  if (it == g_signal.contexts.end()) return;
  u32 ctx = it->second;
  Handler h = g_signal.handlers.at(ctx);
  u32 event = e == online::ConnEvent::Established ? 1 : 0;
  if (!event) g_signal.contexts.erase(it);
  if (!h.fn) return;
  LOG_D("np", "signaling ctx=%u conn=%u event=%u", ctx, conn, event);
  sysutil::post_callback([=](ppu::Ctx& cpu) {
    {
      std::lock_guard lk(g_mu);
      if (!g_signal.handlers.count(ctx)) return;
    }
    hle::call_guest(cpu, h.fn, {ctx, conn, event, 0, h.arg});
  });
}

s32 sceNpSignalingCreateCtx(u32 npid, u32 handler, u32 arg, Ptr<be32> ctx_id) {
  std::lock_guard lk(g_mu);
  log_call(__func__);
  if (!g_init) return SCE_NP_SIGNALING_ERROR_NOT_INITIALIZED;
  if (!npid || !ctx_id) return SCE_NP_SIGNALING_ERROR_INVALID_ARGUMENT;
  if (g_signal.handlers.size() >= 8) return SCE_NP_SIGNALING_ERROR_CTX_MAX;
  u32 id = g_next_signaling_id++;
  if (!g_next_signaling_id) g_next_signaling_id = 1;
  g_signal.handlers[id] = {handler, arg};
  *ctx_id = id;
  online::endpoint().on_conn_event(connection_event);
  return CELL_OK;
}

s32 sceNpSignalingDestroyCtx(u32 id) {
  std::lock_guard lk(g_mu);
  log_call(__func__);
  if (!g_init) return SCE_NP_SIGNALING_ERROR_NOT_INITIALIZED;
  if (!g_signal.handlers.erase(id)) return SCE_NP_SIGNALING_ERROR_CTX_NOT_FOUND;
  std::erase_if(g_signal.contexts, [id](const auto& entry) {
    if (entry.second != id) return false;
    online::endpoint().disconnect(entry.first);
    return true;
  });
  if (g_signal.handlers.empty()) online::endpoint().on_conn_event({});
  return CELL_OK;
}

s32 signaling_request(const char* fn, u32 ctx, u32 conn = 0) {
  log_call(fn);
  if (!g_init) return SCE_NP_SIGNALING_ERROR_NOT_INITIALIZED;
  if (!g_signal.handlers.count(ctx)) return SCE_NP_SIGNALING_ERROR_CTX_NOT_FOUND;
  if (!online::active()) return offline_locked(fn, SCE_NP_SIGNALING_ERROR_CONN_NOT_FOUND);
  auto it = g_signal.contexts.find(conn);
  if (conn && (it == g_signal.contexts.end() || it->second != ctx)) return SCE_NP_SIGNALING_ERROR_CONN_NOT_FOUND;
  return CELL_OK;
}

s32 sceNpSignalingActivateConnection(u32 ctx, u32 npid, u32 out) {
  std::lock_guard lk(g_mu);
  if (s32 err = signaling_request(__func__, ctx)) return err;
  if (!read_bytes(npid, 16) || !read_bytes(out, 4)) return SCE_NP_SIGNALING_ERROR_INVALID_ARGUMENT;
  // Each connect opens a fresh id, including for an active peer. Its HelloAck establishes it.
  auto& ep = online::endpoint();
  u32 conn = ep.connect(read_cstr(npid, 16));
  if (!conn) return SCE_NP_SIGNALING_ERROR_CONN_NOT_FOUND;
  online::Addr peer;
  ep.status(conn, &peer);
  if (peer.ip == 0x7f000001) {  // The game reserves 127.0.0.1 for itself.
    ep.disconnect(conn);
    return SCE_NP_SIGNALING_ERROR_INVALID_ARGUMENT;
  }
  g_signal.contexts[conn] = ctx;
  ppu::w32(out, conn);
  return CELL_OK;
}

s32 sceNpSignalingGetConnectionStatus(u32 ctx, u32 conn, u32 status, u32 addr, u32 port) {
  std::lock_guard lk(g_mu);
  if (s32 err = signaling_request(__func__, ctx, conn)) return err;
  if (!read_bytes(status, 4) || !read_bytes(addr, 4) || !read_bytes(port, 2))
    return SCE_NP_SIGNALING_ERROR_INVALID_ARGUMENT;
  online::Addr peer;
  int state = online::endpoint().status(conn, &peer);
  if (!state) return SCE_NP_SIGNALING_ERROR_CONN_NOT_FOUND;
  ppu::w32(status, state);
  if (state == 2) {
    // Same host-order values and big-endian stores as P2pSockets::recvfrom.
    ppu::w32(addr, peer.ip);
    ppu::w16(port, peer.port);
    LOG_D("np", "conn=%u active peer=%s", conn, online::to_string(peer).c_str());
  }
  return CELL_OK;
}

s32 sceNpSignalingTerminateConnection(u32 ctx, u32 conn) {
  std::lock_guard lk(g_mu);
  if (s32 err = signaling_request(__func__, ctx, conn)) return err;
  if (!conn) return SCE_NP_SIGNALING_ERROR_CONN_NOT_FOUND;
  online::endpoint().disconnect(conn);
  g_signal.contexts.erase(conn);
  return CELL_OK;
}

}  // namespace

void online::np_changed(bool on) {
  std::unique_lock lk(g_mu);
  if (!on) {
    // stop() wakes search and join. Finish their GUI callbacks (including UNLOAD)
    // before a restart can let an old search join a room in the new session.
    g_ready.wait(lk, [] { return !g_working && !g_match.pending; });
    g_match.hosts.clear();
  }
  if (!g_manager_cb) return;
  const s32 status = on ? SCE_NP_MANAGER_STATUS_ONLINE : SCE_NP_MANAGER_STATUS_OFFLINE;
  sysutil::post_callback([cb = g_manager_cb, arg = g_manager_cb_arg, status](ppu::Ctx& cpu) {
    {
      std::lock_guard lk(g_mu);
      if (cb != g_manager_cb || arg != g_manager_cb_arg) return;
    }
    hle::call_guest(cpu, cb, {u64(s64(status)), 0, arg});
  });
}

static hle::Module s_module("sceNp", {
    HLE_FN(sceNpBasicAddPlayersHistory),
    HLE_FN(sceNpBasicGetEvent),
    HLE_FN(sceNpBasicGetFriendListEntry),
    HLE_FN(sceNpBasicGetFriendListEntryCount),
    HLE_FN(sceNpBasicGetMatchingInvitationEntryCount),
    HLE_FN(sceNpBasicRegisterContextSensitiveHandler),
    HLE_FN(sceNpBasicUnregisterHandler),
    HLE_FN(sceNpInit),
    HLE_FN(sceNpManagerGetAvatarUrl),
    HLE_FN(sceNpManagerGetChatRestrictionFlag),
    HLE_FN(sceNpManagerGetContentRatingFlag),
    HLE_FN(sceNpManagerGetNetworkTime),
    HLE_FN(sceNpManagerGetNpId),
    HLE_FN(sceNpManagerGetOnlineName),
    HLE_FN(sceNpManagerGetStatus),
    HLE_FN(sceNpManagerRegisterCallback),
    HLE_FN(sceNpManagerUnregisterCallback),
    HLE_FN(sceNpMatchingAcceptInvitationGUI),
    HLE_FN(sceNpMatchingCreateCtx),
    HLE_FN(sceNpMatchingCreateRoomGUI),
    HLE_FN(sceNpMatchingDestroyCtx),
    HLE_FN(sceNpMatchingGetResult),
    HLE_FN(sceNpMatchingGetResultGUI),
    HLE_FN(sceNpMatchingGetRoomListLimitGUI),
    HLE_FN(sceNpMatchingGrantOwnership),
    HLE_FN(sceNpMatchingJoinRoomGUI),
    HLE_FN(sceNpMatchingKickRoomMember),
    HLE_FN(sceNpMatchingLeaveRoom),
    HLE_FN(sceNpMatchingSearchJoinRoomGUI),
    HLE_FN(sceNpMatchingSendInvitationGUI),
    HLE_FN(sceNpMatchingSetRoomInfo),
    HLE_FN(sceNpMatchingSetRoomSearchFlag),
    HLE_FN(sceNpScoreAbortTransaction),
    HLE_FN(sceNpScoreCreateTitleCtx),
    HLE_FN(sceNpScoreCreateTransactionCtx),
    HLE_FN(sceNpScoreDestroyTitleCtx),
    HLE_FN(sceNpScoreDestroyTransactionCtx),
    HLE_FN(sceNpScoreGetGameData),
    HLE_FN(sceNpScoreGetRankingByNpId),
    HLE_FN(sceNpScoreGetRankingByRange),
    HLE_FN(sceNpScoreInit),
    HLE_FN(sceNpScoreRecordGameData),
    HLE_FN(sceNpScoreRecordScore),
    HLE_FN(sceNpScoreTerm),
    HLE_FN(sceNpSignalingActivateConnection),
    HLE_FN(sceNpSignalingCreateCtx),
    HLE_FN(sceNpSignalingDestroyCtx),
    HLE_FN(sceNpSignalingGetConnectionStatus),
    HLE_FN(sceNpSignalingTerminateConnection),
    HLE_FN(sceNpTerm),
    HLE_FN(sceNpUtilCmpNpId),
});

}  // namespace rt
