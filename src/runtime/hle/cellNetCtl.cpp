// HLE: cellNetCtl and cellGameUpdate follow the current online session.
#include <cstring>

#include <atomic>

#include "runtime/hle.h"
#include "runtime/online/session.h"
#include "runtime/sysutil.h"

namespace rt {
namespace {

constexpr s32 CELL_NET_CTL_ERROR_NOT_INITIALIZED = s32(0x80130101);
constexpr s32 CELL_NET_CTL_ERROR_NOT_TERMINATED = s32(0x80130102);
constexpr s32 CELL_NET_CTL_ERROR_HANDLER_MAX = s32(0x80130103);
constexpr s32 CELL_NET_CTL_ERROR_ID_NOT_FOUND = s32(0x80130104);
constexpr s32 CELL_NET_CTL_ERROR_INVALID_CODE = s32(0x80130106);
constexpr s32 CELL_NET_CTL_ERROR_INVALID_ADDR = s32(0x80130107);
constexpr s32 CELL_NET_CTL_ERROR_NOT_CONNECTED = s32(0x80130108);
constexpr s32 CELL_NET_CTL_ERROR_INVALID_TYPE = s32(0x8013010a);
constexpr s32 CELL_NET_CTL_ERROR_INVALID_SIZE = s32(0x8013010b);
constexpr s32 CELL_NET_CTL_ERROR_NET_NOT_CONNECTED = s32(0x80130182);
constexpr s32 CELL_GAMEUPDATE_ERROR_NOT_INITIALIZED = s32(0x8002cc01);
constexpr s32 CELL_GAMEUPDATE_ERROR_ALREADY_INITIALIZED = s32(0x8002cc02);
constexpr s32 CELL_GAMEUPDATE_ERROR_INVALID_ADDR = s32(0x8002cc03);

constexpr u64 kNetStartLoaded = 0x0801, kNetStartFinished = 0x0802, kNetStartUnloaded = 0x0803;
constexpr s32 kGameUpdateStatusNoUpdate = 0, kGameUpdateStatusFinished = 5;
constexpr int kHandlerMax = 3;
constexpr s32 kStateIpObtained = 3;

std::mutex g_mu;
bool g_init = false, g_update_init = false;
struct Handler {
  u32 func = 0, arg = 0;
  bool connected = false;
};
Handler g_handlers[kHandlerMax];

// The game takes "network up" from this callback alone. Remember the last state per
// registration so a handler added during startup hears the transition only once.
void notify(Handler& h, bool on) {
  if (!h.func || h.connected == on) return;
  h.connected = on;
  sysutil::post_callback([slot = &h, func = h.func, arg = h.arg, on](ppu::Context& ctx) {
    {
      std::lock_guard lk(g_mu);
      if (slot->func != func || slot->arg != arg) return;
    }
    // (previous state, new state, event, error, user argument). Link disconnected = 5.
    if (on) hle::call_guest(ctx, func, {0, kStateIpObtained, 3, 0, arg});
    else hle::call_guest(ctx, func, {kStateIpObtained, 0, 5, 0, arg});
  });
}

s32 cellNetCtlInit() {
  std::lock_guard lk(g_mu);
  if (g_init) return CELL_NET_CTL_ERROR_NOT_TERMINATED;
  g_init = true;
  LOG_I("netctl", "cellNetCtlInit: %s", online::active() ? "connected" : "disconnected");
  return CELL_OK;
}
s32 cellNetCtlTerm() {
  std::lock_guard lk(g_mu);
  if (!g_init) return CELL_NET_CTL_ERROR_NOT_INITIALIZED;
  g_init = false;
  for (Handler& h : g_handlers) h = {};
  return CELL_OK;
}
s32 cellNetCtlGetState(Ptr<bes32> state) {
  std::lock_guard lk(g_mu);
  if (!g_init) return CELL_NET_CTL_ERROR_NOT_INITIALIZED;
  if (!state) return CELL_NET_CTL_ERROR_INVALID_ADDR;
  *state = online::active() ? kStateIpObtained : 0;  // 0: Disconnected
  return CELL_OK;
}
s32 cellNetCtlAddHandler(u32 func, u32 arg, Ptr<bes32> hid) {
  std::lock_guard lk(g_mu);
  if (!g_init) return CELL_NET_CTL_ERROR_NOT_INITIALIZED;
  if (!func || !hid) return CELL_NET_CTL_ERROR_INVALID_ADDR;
  for (int i = 0; i < kHandlerMax; ++i) {
    if (g_handlers[i].func) continue;
    g_handlers[i] = {func, arg};
    *hid = i;
    notify(g_handlers[i], online::active());
    return CELL_OK;
  }
  return CELL_NET_CTL_ERROR_HANDLER_MAX;
}
s32 cellNetCtlDelHandler(s32 hid) {
  std::lock_guard lk(g_mu);
  if (!g_init) return CELL_NET_CTL_ERROR_NOT_INITIALIZED;
  if (hid < 0 || hid >= kHandlerMax || !g_handlers[hid].func) return CELL_NET_CTL_ERROR_ID_NOT_FOUND;
  g_handlers[hid] = {};
  return CELL_OK;
}
s32 cellNetCtlGetInfo(s32 code, Ptr<be32> info) {
  {
    std::lock_guard lk(g_mu);
    if (!g_init) return CELL_NET_CTL_ERROR_NOT_INITIALIZED;
  }
  if (!info) return CELL_NET_CTL_ERROR_INVALID_ADDR;
  if (code < 1 || code > 26) return CELL_NET_CTL_ERROR_INVALID_CODE;
  if (online::active()) {
    // The game lists its adapters with the MAC address (2), the host name (14), the IP address
    // (16) and the netmask (17); the rest is answered for completeness. Texts are 16 bytes at most.
    auto text = [&](const std::string& s) { write_cstr(info.addr, s, 16); };
    const online::Addr me = online::endpoint().local();
    std::memset(ppu::mem() + info.addr, 0, 4);
    switch (code) {
      case 2: std::memset(ppu::mem() + info.addr, 0, 8), ppu::mem()[info.addr] = 2; break;  // a locally administered address
      case 3: *info = 1500; break;  // MTU
      case 4: *info = 1; break;     // link: connected
      case 14: text(""); break;
      case 16: text(online::to_string(online::Addr{me.ip, 0}).substr(0, online::to_string(online::Addr{me.ip, 0}).find(':'))); break;
      case 17: text("255.255.255.0"); break;
      case 26: *info = 2; break;    // NAT type 2
      default: break;               // numbers 0, texts empty
    }
    return CELL_OK;
  }
  switch (code) {
    case 1: *info = 0; return CELL_OK;  // DEVICE: wired
    case 4: *info = 0; return CELL_OK;  // LINK: disconnected
    default: return CELL_NET_CTL_ERROR_NOT_CONNECTED;
  }
}

// type: 0 the network, 1 PlayStation Network; cid is unused (the game passes type 0, cid -1:
// run of 2026-12-25).
struct NetStartDialogParam {
  be32 size, type, cid;
};
std::atomic<u32> g_netstart_type{0};  // of the dialog being shown: 0 network, 1 sign-in
struct NetStartDialogResult {
  be32 size;
  bes32 result;
};
s32 cellNetCtlNetStartDialogLoadAsync(Ptr<NetStartDialogParam> param) {
  {
    std::lock_guard lk(g_mu);
    if (!g_init) return CELL_NET_CTL_ERROR_NOT_INITIALIZED;
  }
  if (!param) return CELL_NET_CTL_ERROR_INVALID_ADDR;
  if (u32(param->type) >= 2) return CELL_NET_CTL_ERROR_INVALID_TYPE;
  if (u32(param->size) != 12) return CELL_NET_CTL_ERROR_INVALID_SIZE;
  LOG_I("netctl", "network start dialog (type %u): finishing immediately", u32(param->type));
  g_netstart_type = u32(param->type);
  sysutil::post_event(kNetStartLoaded, 0);
  sysutil::post_event(kNetStartFinished, 0);
  return CELL_OK;
}
s32 cellNetCtlNetStartDialogUnloadAsync(Ptr<NetStartDialogResult> result) {
  {
    std::lock_guard lk(g_mu);
    if (!g_init) return CELL_NET_CTL_ERROR_NOT_INITIALIZED;
  }
  if (!result) return CELL_NET_CTL_ERROR_INVALID_ADDR;
  if (u32(result->size) != 8) return CELL_NET_CTL_ERROR_INVALID_SIZE;
  // The dialog of type 0 (network) is the one the title screen shows before its update check. If
  // it fails the game skips that check and refuses its online modes for the rest of the run
  // ("update data has not been properly downloaded"), which would defeat switching online play
  // on later in the same run. So it succeeds whether or not a session is active. Type 1 (sign in
  // to the network service, shown on entering an online mode) answers what is true now.
  const bool connected = online::active() || g_netstart_type.load() == 0;
  result->result = connected ? CELL_OK : CELL_NET_CTL_ERROR_NET_NOT_CONNECTED;
  LOG_I("netctl", "network start dialog result: %s", online::active() ? "connected" : connected ? "success (offline; kept open for online play later)" : "not signed in");
  sysutil::post_event(kNetStartUnloaded, 0);
  return CELL_OK;
}

// ---- game update check ----
s32 cellGameUpdateInit() {
  std::lock_guard lk(g_mu);
  if (g_update_init) return CELL_GAMEUPDATE_ERROR_ALREADY_INITIALIZED;
  g_update_init = true;
  return CELL_OK;
}
s32 cellGameUpdateCheckStartAsync(u32 param, u32 cb, u32 userdata) {
  {
    std::lock_guard lk(g_mu);
    if (!g_update_init) return CELL_GAMEUPDATE_ERROR_NOT_INITIALIZED;
  }
  if (!param || !cb) return CELL_GAMEUPDATE_ERROR_INVALID_ADDR;
  // No update is pending, online or not: what online play needs (the regulation of update 01.35)
  // is installed with the game, and players with different regulations are kept apart by the game
  // itself. Answered the same way offline, so that online play switched on later in the run finds
  // the game ready (see the network start dialog above).
  sysutil::post_callback([cb, userdata](ppu::Context& ctx) { hle::call_guest(ctx, cb, {u64(kGameUpdateStatusNoUpdate), u64(CELL_OK), userdata}); });
  return CELL_OK;
}
s32 cellGameUpdateCheckFinishAsync(u32 cb, u32 userdata) {
  {
    std::lock_guard lk(g_mu);
    if (!g_update_init) return CELL_GAMEUPDATE_ERROR_NOT_INITIALIZED;
  }
  if (!cb) return CELL_GAMEUPDATE_ERROR_INVALID_ADDR;
  sysutil::post_callback([cb, userdata](ppu::Context& ctx) {
    hle::call_guest(ctx, cb, {u64(kGameUpdateStatusFinished), u64(CELL_OK), userdata});
  });
  return CELL_OK;
}

}  // namespace

void online::netctl_changed(bool on) {
  std::lock_guard lk(g_mu);
  for (auto& h : g_handlers) notify(h, on);
}

static hle::Module s_module("cellNetCtl", {
    HLE_FN(cellGameUpdateCheckFinishAsync),
    HLE_FN(cellGameUpdateCheckStartAsync),
    HLE_FN(cellGameUpdateInit),
    HLE_FN(cellNetCtlAddHandler),
    HLE_FN(cellNetCtlDelHandler),
    HLE_FN(cellNetCtlGetInfo),
    HLE_FN(cellNetCtlGetState),
    HLE_FN(cellNetCtlInit),
    HLE_FN(cellNetCtlNetStartDialogLoadAsync),
    HLE_FN(cellNetCtlNetStartDialogUnloadAsync),
    HLE_FN(cellNetCtlTerm),
});

}  // namespace rt
