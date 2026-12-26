#include "runtime/online/session.h"

#include <cctype>
#include <mutex>

#include "runtime/log.h"
#include "runtime/online/net_broker_client.h"
#include "runtime/settings.h"

namespace rt::online {
namespace {
Endpoint g_endpoint;
std::mutex g_change;  // serializes changes, never taken by the endpoint or NP workers
std::string g_status = "OFF";

bool start(const acfa::settings::Online& s, std::string* error) {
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
  std::string addresses, why;
  const bool broker = has_net_broker();
  if (broker) e.adopt_socket = request_udp_socket(e.bind, e.port, &addresses, &why);
  if ((broker && e.adopt_socket < 0) || !g_endpoint.start(e, &why)) {
    g_status = why;
    if (error) *error = why;
    LOG_W("online", "online play stays off: %s", why.c_str());
    return false;
  }
  g_status = addresses.empty() ? "ON" : "ON   " + addresses;
  netctl_changed(true);
  np_changed(true);
  std::string peers;
  for (const std::string& p : e.peers) peers += (peers.empty() ? "" : ", ") + p;
  LOG_I("online", "online play as '%s' (id %s) on UDP %s; peers: %s; local network search %s", e.name.c_str(), e.id.c_str(),
        to_string(g_endpoint.local()).c_str(), peers.empty() ? "none" : peers.c_str(), e.lan ? "on" : "off");
  return true;
}
}  // namespace

void start_session(const acfa::settings::Online& s) {
  std::lock_guard lk(g_change);
  if (s.enabled && !active()) start(s, nullptr);
}

bool set_online(bool on, std::string* error) {
  std::lock_guard lk(g_change);
  if (error) error->clear();
  if (on) return active() || start(settings::online(), error);
  g_status = "OFF";
  if (active()) {
    g_endpoint.stop();
    netctl_changed(false);
    np_changed(false);
    LOG_I("online", "online play is off");
  }
  return true;
}

bool active() { return g_endpoint.running(); }
bool in_room() { return g_endpoint.running() && g_endpoint.in_room(); }
Endpoint& endpoint() { return g_endpoint; }
std::string session_status() {
  std::lock_guard lk(g_change);
  return g_status;
}

}  // namespace rt::online
