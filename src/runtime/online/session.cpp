#include "runtime/online/session.h"

#include <atomic>
#include <cctype>

#include "runtime/log.h"

namespace rt::online {
namespace {
Endpoint g_endpoint;
Settings g_settings;
std::atomic<bool> g_active{false};
}  // namespace

void start_session(const acfa::settings::Online& s) {
  if (!s.enabled) {
    LOG_I("online", "online play is off ([online] enabled = false): no network, not signed in");
    return;
  }
  Settings e;
  e.name = s.name.substr(0, 48);
  // The id other players' games compare: the name's letters, digits, '-' and '_', 16 at most.
  for (char ch : s.name)
    if ((std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' || ch == '_') && e.id.size() < 16) e.id += ch;
  if (e.id.empty()) e.id = "Lynx";
  if (e.name.empty()) e.name = e.id;
  if (!s.bind.empty()) e.bind = s.bind;
  e.port = u16(s.port);
  e.peers = s.peers;
  e.lan = s.lan;
  std::string error;
  if (!g_endpoint.start(e, &error)) {
    LOG_W("online", "online play stays off: %s", error.c_str());
    return;
  }
  g_settings = e;
  g_active = true;
  std::string peers;
  for (const std::string& p : e.peers) peers += (peers.empty() ? "" : ", ") + p;
  LOG_I("online", "online play as '%s' (id %s) on UDP %s; peers: %s; local network search %s", e.name.c_str(), e.id.c_str(),
        to_string(g_endpoint.local()).c_str(), peers.empty() ? "none" : peers.c_str(), e.lan ? "on" : "off");
}

bool active() { return g_active.load(std::memory_order_relaxed); }
Endpoint& endpoint() { return g_endpoint; }
const Settings& identity() { return g_settings; }

}  // namespace rt::online
