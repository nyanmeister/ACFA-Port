// Wire format, all integers big-endian. Every datagram: "ACFA", version (1), kind, the sender's
// instance number (random per start; a datagram carrying our own is our broadcast coming back).
// Then per kind:
//   Data        from vport u16, to vport u16, payload                     the game's packet
//   Ack         seq u32
//   Query       nonce u32                                                 "your open room?"
//   Rooms       nonce u32, count u8 (0 or 1), room                        the answer
//   Join        seq, room id, player id, name
//   Joined      seq, the Join's seq, room, members                        the host's yes
//   Refused     seq, the Join's seq, reason text                          the host's no
//   MemberNew   seq, room id, member                                      host to the other members
//   MemberLeft  seq, room id, player id                                   host to the other members
//   Leave       seq, room id, player id                                   member to host
//   RoomGone    seq, room id                                              host to members
//   Hello       player id          HelloAck                               opening a connection
//   Ping                                                                  "still here", every 2 s
// Kinds with a seq are repeated every 250 ms until their Ack arrives (12 tries); the receiver
// acknowledges every copy and acts on the first. Everything from the network is read through
// Reader, which refuses to run past the end of a datagram: a malformed one is dropped whole.
#include "runtime/online/online.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <thread>

namespace rt::online {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

enum Kind : u8 { kData = 1, kAck, kQuery, kRooms, kJoin, kJoined, kRefused, kMemberNew, kMemberLeft, kLeave, kRoomGone, kHello, kHelloAck, kPing };
constexpr u8 kVersion = 1;
constexpr size_t kMaxDatagram = 65000, kMaxQueued = 1024, kMaxAttrs = 64, kMaxMembers = 16, kMaxAttrData = 1024;
constexpr milliseconds kResend{250}, kHelloEvery{300}, kPingEvery{2000}, kJoinWait{4000};
constexpr int kTries = 12;

struct Writer {
  std::vector<u8> b;
  void u8_(u8 v) { b.push_back(v); }
  void u16_(u16 v) { b.push_back(u8(v >> 8)), b.push_back(u8(v)); }
  void u32_(u32 v) { u16_(u16(v >> 16)), u16_(u16(v)); }
  void bytes(const u8* p, size_t n) { b.insert(b.end(), p, p + n); }
  void str(const std::string& s) {  // up to 255 bytes
    size_t n = std::min<size_t>(s.size(), 255);
    u8_(u8(n));
    bytes(reinterpret_cast<const u8*>(s.data()), n);
  }
};

struct Reader {
  const u8* p;
  size_t n;
  bool ok = true;
  bool need(size_t k) {
    if (ok && n >= k) return true;
    ok = false;
    return false;
  }
  u8 u8_() {
    if (!need(1)) return 0;
    --n;
    return *p++;
  }
  u16 u16_() {
    u16 hi = u8_();
    return u16(hi << 8 | u8_());
  }
  u32 u32_() {
    u32 hi = u16_();
    return hi << 16 | u16_();
  }
  void bytes(u8* out, size_t k) {
    if (!need(k)) return;
    std::memcpy(out, p, k);
    p += k, n -= k;
  }
  std::string str() {
    size_t k = u8_();
    if (!need(k)) return {};
    std::string s(reinterpret_cast<const char*>(p), k);
    p += k, n -= k;
    return s;
  }
};

void put_attrs(Writer& w, const std::vector<Attr>& attrs) {
  size_t n = std::min(attrs.size(), kMaxAttrs);
  w.u8_(u8(n));
  for (size_t i = 0; i < n; ++i) {
    const Attr& a = attrs[i];
    w.u8_(u8(a.type)), w.u8_(u8(a.id)), w.u8_(a.binary);
    if (a.binary) {
      size_t k = std::min(a.data.size(), kMaxAttrData);
      w.u16_(u16(k));
      w.bytes(a.data.data(), k);
    } else {
      w.u32_(a.number);
    }
  }
}
std::vector<Attr> get_attrs(Reader& r) {
  std::vector<Attr> out;
  size_t n = r.u8_();
  if (n > kMaxAttrs) r.ok = false;
  for (size_t i = 0; i < n && r.ok; ++i) {
    Attr a;
    a.type = r.u8_(), a.id = r.u8_(), a.binary = r.u8_() != 0;
    if (a.binary) {
      size_t k = r.u16_();
      if (k > kMaxAttrData || !r.need(k)) {
        r.ok = false;
        break;
      }
      a.data.resize(k);
      r.bytes(a.data.data(), k);
    } else {
      a.number = r.u32_();
    }
    out.push_back(std::move(a));
  }
  return out;
}
void put_member(Writer& w, const Member& m) {
  w.str(m.id), w.str(m.name), w.u8_(m.owner), w.u32_(m.addr.ip), w.u16_(m.addr.port);
}
Member get_member(Reader& r) {
  Member m;
  m.id = r.str(), m.name = r.str(), m.owner = r.u8_() != 0, m.addr.ip = r.u32_(), m.addr.port = r.u16_();
  return m;
}

u64 key(const Addr& a) { return u64(a.ip) << 16 | a.port; }
bool private_range(u32 ip) {
  return (ip >> 24) == 10 || (ip >> 24) == 127 || (ip >> 20) == (172u << 4 | 1) || (ip >> 16) == (192u << 8 | 168) ||
         (ip >> 16) == (169u << 8 | 254);
}
sockaddr_in to_sockaddr(const Addr& a) {
  sockaddr_in s{};
  s.sin_family = AF_INET;
  s.sin_addr.s_addr = htonl(a.ip);
  s.sin_port = htons(a.port);
  return s;
}
// "address" or "address:port" (IPv4 or a name).
bool resolve(const std::string& text, u16 default_port, Addr* out) {
  std::string host = text;
  u16 port = default_port;
  if (size_t colon = text.rfind(':'); colon != std::string::npos) {
    host = text.substr(0, colon);
    int p = std::atoi(text.c_str() + colon + 1);
    if (p <= 0 || p > 65535) return false;
    port = u16(p);
  }
  addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_DGRAM;
  if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) return false;
  out->ip = ntohl(reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr.s_addr);
  out->port = port;
  freeaddrinfo(res);
  return true;
}

}  // namespace

std::string to_string(const Addr& a) {
  return std::to_string(a.ip >> 24) + "." + std::to_string((a.ip >> 16) & 255) + "." + std::to_string((a.ip >> 8) & 255) + "." +
         std::to_string(a.ip & 255) + ":" + std::to_string(a.port);
}

struct Endpoint::Impl {
  struct Pending {
    Addr to;
    u32 seq;
    std::vector<u8> bytes;
    int tries;
    Clock::time_point next;
  };
  struct Conn {
    std::string member;
    Addr addr;
    int state;  // 1 pending, 2 active
    Clock::time_point next_hello;
  };

  mutable std::mutex mu;
  std::condition_variable cv;
  std::thread thread;
  std::atomic<bool> run{false};
  u64 generation = 0;  // identifies waits that belong to a stopped session
  int fd = -1;
  Settings set;
  u32 instance = 0;
  Addr local_addr;
  std::vector<Addr> peers;
  std::mt19937 rng{std::random_device{}()};
  int sent = 0;  // for Settings::drop_every

  bool have_room = false, hosting = false;
  Room room;
  u32 slots = 0;
  bool hidden = false;

  std::map<u32, Conn> conns;
  u32 next_conn = 1;
  std::map<u64, Clock::time_point> last_rx;
  Clock::time_point next_ping{};

  std::vector<Pending> pending;
  u32 next_seq = 1;
  std::deque<std::pair<u64, u32>> seen;

  bool searching = false;
  u32 search_nonce = 0;
  std::vector<Room> found;

  int join_state = 0;  // 0 idle, 1 waiting, 2 joined, 3 refused
  u32 join_seq = 0;
  Addr join_host;  // who the pending join asked, and for which room: only that answer counts
  RoomId join_id{};
  std::string join_error;

  std::map<u16, std::deque<Packet>> vports;

  std::function<void(RoomEvent, const Room&, const Member&)> room_cb;
  std::function<void(u32, ConnEvent)> conn_cb;
  std::vector<std::function<void()>> events;  // collected under mu, run by the thread without it

  // ---- sending (mu held) ----
  Writer head(Kind k) {
    Writer w;
    w.bytes(reinterpret_cast<const u8*>("ACFA"), 4);
    w.u8_(kVersion), w.u8_(k), w.u32_(instance);
    return w;
  }
  void raw(const Addr& to, const std::vector<u8>& b) {
    if (set.drop_every && ++sent % set.drop_every == 0) return;
    sockaddr_in s = to_sockaddr(to);
    sendto(fd, b.data(), b.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&s), sizeof s);
  }
  // A kind that is repeated until acknowledged: `body` follows the seq.
  u32 reliable(const Addr& to, Kind k, const Writer& body) {
    Writer w = head(k);
    u32 seq = next_seq++;
    w.u32_(seq);
    w.bytes(body.b.data(), body.b.size());
    pending.push_back({to, seq, w.b, 1, Clock::now() + kResend});
    raw(to, w.b);
    return seq;
  }
  void put_room(Writer& w, bool with_members) {
    w.bytes(room.id.data(), room.id.size());
    w.u8_(u8(slots)), w.u8_(u8(room.members.size()));
    put_attrs(w, room.attrs);
    if (!with_members) return;
    for (const Member& m : room.members) put_member(w, m);
  }

  // ---- state helpers (mu held) ----
  // The matching library's "hidden from search" (basic number 7), from the room's attributes as they stand.
  void refresh_hidden() {
    hidden = std::any_of(room.attrs.begin(), room.attrs.end(), [](const Attr& a) {
      return a.type == 2 && a.id == 7 && a.number == 1;
    });
  }
  Member* member(const std::string& id) {
    for (Member& m : room.members)
      if (m.id == id) return &m;
    return nullptr;
  }
  bool known_peer(const Addr& a) const {
    if (have_room)
      for (const Member& m : room.members)
        if (m.addr == a) return true;
    for (const auto& [id, c] : conns)
      if (c.addr == a) return true;
    return false;
  }
  bool allowed(const Addr& a) const {
    for (const Addr& p : peers)
      if (p.ip == a.ip) return true;
    return set.lan && private_range(a.ip);
  }
  void emit_room(RoomEvent e, const Member& who) {
    if (!room_cb) return;
    events.push_back([cb = room_cb, e, r = room, who] { cb(e, r, who); });
  }
  void emit_conn(u32 id, ConnEvent e) {
    if (!conn_cb) return;
    events.push_back([cb = conn_cb, id, e] { cb(id, e); });
  }
  void drop_conns_to(const Addr& a) {
    for (auto it = conns.begin(); it != conns.end();) {
      if (it->second.addr == a) {
        emit_conn(it->first, ConnEvent::Dead);
        it = conns.erase(it);
      } else {
        ++it;
      }
    }
  }
  // Host: a member is gone (it left, or fell silent).
  void remove_member(const std::string& id) {
    Member* m = member(id);
    if (!m || m->id == set.id) return;
    Member gone = *m;
    room.members.erase(room.members.begin() + (m - room.members.data()));
    Writer w;
    w.bytes(room.id.data(), room.id.size());
    w.str(gone.id);
    for (const Member& o : room.members)
      if (o.id != set.id) reliable(o.addr, kMemberLeft, w);
    emit_room(RoomEvent::MemberLeft, gone);
    drop_conns_to(gone.addr);
  }
  void close_room_as_guest() {
    Member host;
    for (const Member& m : room.members)
      if (m.owner) host = m;
    emit_room(RoomEvent::RoomGone, host);
    drop_conns_to(room.host);
    have_room = false;
  }

  // ---- receiving (mu held) ----
  void handle(const Addr& from, const u8* data, size_t size) {
    Reader r{data, size};
    u8 magic[4] = {};
    r.bytes(magic, 4);
    u8 version = r.u8_(), kind = r.u8_();
    u32 inst = r.u32_();
    if (!r.ok || std::memcmp(magic, "ACFA", 4) != 0 || version != kVersion || inst == instance) return;
    const bool peer = known_peer(from);
    if (!peer && !allowed(from)) return;
    if (peer) last_rx[key(from)] = Clock::now();
    const bool is_reliable = kind >= kJoin && kind <= kRoomGone;
    u32 seq = 0;
    if (is_reliable) {
      seq = r.u32_();
      if (!r.ok) return;
      Writer a = head(kAck);
      a.u32_(seq);
      raw(from, a.b);
      std::pair<u64, u32> id{key(from) ^ u64(inst) << 32, seq};
      if (std::find(seen.begin(), seen.end(), id) != seen.end()) return;
      seen.push_back(id);
      if (seen.size() > 256) seen.pop_front();
    }
    switch (kind) {
      case kData: {
        u16 from_vport = r.u16_(), to_vport = r.u16_();
        if (!r.ok || !peer) return;
        auto it = vports.find(to_vport);
        if (it == vports.end()) return;
        if (it->second.size() >= kMaxQueued) it->second.pop_front();
        it->second.push_back({from, from_vport, std::vector<u8>(r.p, r.p + r.n)});
        break;
      }
      case kAck: {
        u32 s = r.u32_();
        if (!r.ok) return;
        std::erase_if(pending, [&](const Pending& p) { return p.seq == s && p.to == from; });
        break;
      }
      case kQuery: {
        u32 nonce = r.u32_();
        if (!r.ok) return;
        Writer w = head(kRooms);
        w.u32_(nonce);
        const bool open = have_room && hosting && !hidden;
        w.u8_(open);
        if (open) put_room(w, false);
        raw(from, w.b);
        break;
      }
      case kRooms: {
        u32 nonce = r.u32_();
        u8 count = r.u8_();
        if (!r.ok || !searching || nonce != search_nonce || !count) return;
        Room found_room;
        r.bytes(found_room.id.data(), found_room.id.size());
        u32 found_slots = r.u8_(), found_members = r.u8_();
        found_room.attrs = get_attrs(r);
        if (!r.ok) return;
        found_room.host = from;
        // The matching library's own numbers: total slots (2,1), members now (2,3 and public 2,4).
        for (u32 id : {1u, 3u, 4u}) {
          std::erase_if(found_room.attrs, [&](const Attr& a) { return a.type == 2 && a.id == id; });
          found_room.attrs.push_back({2, id, false, id == 1 ? found_slots : found_members, {}});
        }
        for (const Room& have : found)
          if (have.id == found_room.id) return;
        found.push_back(std::move(found_room));
        break;
      }
      case kJoin: {
        RoomId id{};
        r.bytes(id.data(), id.size());
        Member who;
        who.id = r.str(), who.name = r.str();
        who.addr = from;
        if (!r.ok || who.id.empty() || who.id.size() > 16) return;
        auto refuse = [&](const char* why) {
          Writer w;
          w.u32_(seq);
          w.str(why);
          reliable(from, kRefused, w);
        };
        if (!have_room || !hosting || id != room.id) return refuse("gone");
        Member* already = member(who.id);
        if (already && !(already->addr == from)) return refuse("name taken");
        if (!already) {
          if (room.members.size() >= slots || room.members.size() >= kMaxMembers) return refuse("full");
          Writer n;
          n.bytes(room.id.data(), room.id.size());
          put_member(n, who);
          for (const Member& o : room.members)
            if (o.id != set.id) reliable(o.addr, kMemberNew, n);
          room.members.push_back(who);
          last_rx[key(from)] = Clock::now();
          emit_room(RoomEvent::MemberJoined, who);
        }
        Writer w;
        w.u32_(seq);
        put_room(w, true);
        reliable(from, kJoined, w);
        break;
      }
      case kJoined: {
        u32 of = r.u32_();
        Room joined;
        r.bytes(joined.id.data(), joined.id.size());
        u32 joined_slots = r.u8_();
        size_t count = r.u8_();
        joined.attrs = get_attrs(r);
        if (count > kMaxMembers) return;
        for (size_t i = 0; i < count && r.ok; ++i) {
          Member m = get_member(r);
          if (m.id == set.id) m.addr = {};         // ourselves
          else if (m.owner) m.addr = from;         // the host, as we reach it
          joined.members.push_back(std::move(m));
        }
        if (!r.ok || join_state != 1 || of != join_seq || !(from == join_host) || joined.id != join_id) return;
        joined.host = from;
        room = std::move(joined);
        slots = joined_slots;
        have_room = true, hosting = false;
        join_state = 2;
        cv.notify_all();
        break;
      }
      case kRefused: {
        u32 of = r.u32_();
        std::string why = r.str();
        if (!r.ok || join_state != 1 || of != join_seq || !(from == join_host)) return;
        join_error = why;
        join_state = 3;
        cv.notify_all();
        break;
      }
      case kMemberNew: {
        RoomId id{};
        r.bytes(id.data(), id.size());
        Member m = get_member(r);
        if (!r.ok || !have_room || hosting || id != room.id || !(from == room.host) || member(m.id)) return;
        if (room.members.size() >= kMaxMembers) return;
        m.owner = false;
        room.members.push_back(m);
        emit_room(RoomEvent::MemberJoined, m);
        break;
      }
      case kMemberLeft: {
        RoomId id{};
        r.bytes(id.data(), id.size());
        std::string who = r.str();
        if (!r.ok || !have_room || hosting || id != room.id || !(from == room.host)) return;
        Member* m = member(who);
        if (!m || m->id == set.id) return;
        Member gone = *m;
        room.members.erase(room.members.begin() + (m - room.members.data()));
        emit_room(RoomEvent::MemberLeft, gone);
        drop_conns_to(gone.addr);
        break;
      }
      case kLeave: {
        RoomId id{};
        r.bytes(id.data(), id.size());
        std::string who = r.str();
        if (!r.ok || !have_room || !hosting || id != room.id) return;
        Member* m = member(who);
        if (m && m->addr == from) remove_member(who);
        break;
      }
      case kRoomGone: {
        RoomId id{};
        r.bytes(id.data(), id.size());
        if (!r.ok || !have_room || hosting || id != room.id || !(from == room.host)) return;
        close_room_as_guest();
        break;
      }
      case kHello:
        if (peer) raw(from, head(kHelloAck).b);
        break;
      case kHelloAck:
        for (auto& [id, c] : conns) {
          if (c.state != 1 || !(c.addr == from)) continue;
          c.state = 2;
          emit_conn(id, ConnEvent::Established);
        }
        break;
      default:  // Ping: being heard from is all it is for
        break;
    }
  }

  void timers() {
    auto now = Clock::now();
    for (auto it = pending.begin(); it != pending.end();) {
      if (now < it->next) {
        ++it;
      } else if (it->tries >= kTries) {
        it = pending.erase(it);
      } else {
        ++it->tries;
        it->next = now + kResend;
        raw(it->to, it->bytes);
        ++it;
      }
    }
    for (auto& [id, c] : conns) {
      if (c.state != 1 || now < c.next_hello) continue;
      c.next_hello = now + kHelloEvery;
      Writer w = head(kHello);
      w.str(set.id);
      raw(c.addr, w.b);
    }
    std::vector<Addr> live;
    if (have_room)
      for (const Member& m : room.members)
        if (m.id != set.id) live.push_back(m.addr);
    for (const auto& [id, c] : conns)
      if (std::find(live.begin(), live.end(), c.addr) == live.end()) live.push_back(c.addr);
    std::erase_if(last_rx, [&](const auto& entry) {
      return std::none_of(live.begin(), live.end(), [&](const Addr& a) { return key(a) == entry.first; });
    });
    if (now >= next_ping) {
      next_ping = now + kPingEvery;
      for (const Addr& a : live) raw(a, head(kPing).b);
    }
    // Silent for too long: gone.
    auto silent = [&](const Addr& a) {
      auto it = last_rx.find(key(a));
      return it != last_rx.end() && now - it->second > set.dead_after;
    };
    if (have_room && hosting) {
      std::vector<std::string> gone;
      for (const Member& m : room.members)
        if (m.id != set.id && silent(m.addr)) gone.push_back(m.id);
      for (const std::string& id : gone) remove_member(id);
    } else if (have_room && silent(room.host)) {
      close_room_as_guest();
    }
    for (const Addr& a : live)
      if (silent(a)) drop_conns_to(a);
  }

  void loop() {
    std::vector<u8> buf(kMaxDatagram);
    for (;;) {
      pollfd p{fd, POLLIN, 0};
      poll(&p, 1, 20);
      std::vector<std::function<void()>> out;
      {
        std::lock_guard lk(mu);
        if (!run) break;
        // Release the lock between batches even if the socket stays readable.
        for (int batch = 0; batch < 64; ++batch) {
          sockaddr_in s{};
          socklen_t len = sizeof s;
          ssize_t n = recvfrom(fd, buf.data(), buf.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&s), &len);
          if (n <= 0) break;
          handle({ntohl(s.sin_addr.s_addr), ntohs(s.sin_port)}, buf.data(), size_t(n));
        }
        timers();
        out.swap(events);
      }
      for (auto& fn : out) fn();
    }
    // stop() queues the final events under mu before releasing the worker.
    for (auto& fn : events) fn();
    events.clear();
  }
};

Endpoint::Endpoint() : impl_(std::make_unique<Impl>()) {}
Endpoint::~Endpoint() {
  on_room_event({});
  on_conn_event({});
  stop();
}

bool Endpoint::start(const Settings& s, std::string* error) {
  Impl& i = *impl_;
  std::lock_guard lk(i.mu);
  if (i.fd >= 0) {
    if (error) *error = "already running";
    return false;
  }
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    if (i.fd >= 0) close(i.fd);
    i.fd = -1;
    return false;
  };
  i.fd = s.adopt_socket;
  if (s.id.empty() || s.id.size() > 16) return fail("the player id needs 1 to 16 characters");
  if (i.fd < 0) {
    Addr bind_to;
    if (!resolve(s.bind, s.port, &bind_to)) return fail("cannot resolve the local address " + s.bind);
    bind_to.port = s.port;
    i.fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (i.fd < 0) return fail(std::string("cannot open a UDP socket: ") + std::strerror(errno));
    sockaddr_in sa = to_sockaddr(bind_to);
    if (bind(i.fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0)
      return fail("cannot open UDP port " + std::to_string(s.port) + ": " + std::strerror(errno));
  }
  sockaddr_in local{};
  socklen_t len = sizeof local;
  int type = 0;
  socklen_t size = sizeof type;
  if (getsockname(i.fd, reinterpret_cast<sockaddr*>(&local), &len) || local.sin_family != AF_INET ||
      !local.sin_port || getsockopt(i.fd, SOL_SOCKET, SO_TYPE, &type, &size) || type != SOCK_DGRAM)
    return fail("expected a bound IPv4 UDP socket");
  int one = 1;
  setsockopt(i.fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
  i.set = s;
  i.set.adopt_socket = -1;
  i.local_addr = {ntohl(local.sin_addr.s_addr), ntohs(local.sin_port)};
  i.peers.clear();
  for (const std::string& p : s.peers) {
    Addr a;
    if (resolve(p, s.port, &a)) i.peers.push_back(a);
  }
  i.instance = u32(i.rng()) | 1;
  try {
    i.thread = std::thread([&i] { i.loop(); });
  } catch (const std::system_error& e) {
    return fail(std::string("cannot start online play: ") + e.what());
  }
  i.run = true;
  return true;
}

void Endpoint::stop() {
  Impl& i = *impl_;
  {
    std::lock_guard lk(i.mu);
    if (!i.run.exchange(false)) return;
    if (i.have_room) i.emit_room(RoomEvent::RoomGone, {});
    for (const auto& [id, conn] : i.conns) i.emit_conn(id, ConnEvent::Dead);
    i.have_room = i.hosting = i.searching = false;
    i.room = {};
    i.conns.clear();
    i.last_rx.clear();
    i.pending.clear();
    i.seen.clear();
    i.found.clear();
    i.join_state = 0;
    ++i.generation;
    i.cv.notify_all();
    // Virtual ports belong to the game's open sockets. Only their packets expire.
    for (auto& [port, queue] : i.vports) queue.clear();
  }
  i.thread.join();
  std::lock_guard lk(i.mu);
  close(i.fd);
  i.fd = -1;
}

bool Endpoint::running() const { return impl_->run; }
Addr Endpoint::local() const {
  std::lock_guard lk(impl_->mu);
  return impl_->local_addr;
}
Member Endpoint::identity() const {
  std::lock_guard lk(impl_->mu);
  return {impl_->set.id, impl_->set.name, {}};
}
size_t Endpoint::last_rx_count() const {
  std::lock_guard lk(impl_->mu);
  return impl_->last_rx.size();
}

void Endpoint::on_room_event(std::function<void(RoomEvent, const Room&, const Member&)> fn) {
  std::lock_guard lk(impl_->mu);
  impl_->room_cb = std::move(fn);
}
void Endpoint::on_conn_event(std::function<void(u32, ConnEvent)> fn) {
  std::lock_guard lk(impl_->mu);
  impl_->conn_cb = std::move(fn);
}

Room Endpoint::create_room(const std::vector<Attr>& attrs, u32 slots) {
  Impl& i = *impl_;
  std::lock_guard lk(i.mu);
  if (!i.run) return {};
  i.room = {};
  for (u8& b : i.room.id) b = u8(i.rng());
  i.room.attrs = attrs;
  i.room.members.push_back({i.set.id, i.set.name, {}, true});
  i.room.host = i.local_addr;
  i.slots = std::clamp<u32>(slots, 1, kMaxMembers);
  i.refresh_hidden();
  i.have_room = i.hosting = true;
  return i.room;
}

std::vector<Room> Endpoint::search() {
  Impl& i = *impl_;
  std::unique_lock lk(i.mu);
  if (!i.run) return {};
  i.found.clear();
  i.search_nonce = u32(i.rng());
  i.searching = true;
  Writer w = i.head(kQuery);
  w.u32_(i.search_nonce);
  for (const Addr& p : i.peers) i.raw(p, w.b);
  if (i.set.lan) i.raw({0xffffffffu, i.set.port}, w.b);
  const auto generation = i.generation;
  if (i.cv.wait_for(lk, i.set.search_for, [&] { return generation != i.generation; })) return {};
  i.searching = false;
  return i.found;
}

bool Endpoint::join_room(const RoomId& id, const Addr& host, Room* joined, std::string* error) {
  Impl& i = *impl_;
  std::unique_lock lk(i.mu);
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    i.join_state = 0;
    return false;
  };
  if (!i.run) return fail("not running");
  if (i.have_room) return fail("already in a room");
  Writer w;
  w.bytes(id.data(), id.size());
  w.str(i.set.id), w.str(i.set.name);
  i.join_state = 1;
  i.join_error.clear();
  i.join_host = host, i.join_id = id;
  i.join_seq = i.reliable(host, kJoin, w);
  const auto generation = i.generation;
  i.cv.wait_for(lk, kJoinWait, [&] { return i.join_state != 1 || generation != i.generation; });
  if (generation != i.generation) {
    if (error) *error = "online play stopped";
    return false;
  }
  if (i.join_state == 1) return fail("no answer");
  if (i.join_state == 3) return fail(i.join_error);
  i.join_state = 0;
  i.last_rx[key(host)] = Clock::now();
  if (joined) *joined = i.room;
  return true;
}

void Endpoint::leave_room() {
  Impl& i = *impl_;
  std::lock_guard lk(i.mu);
  if (!i.have_room) return;
  Writer w;
  w.bytes(i.room.id.data(), i.room.id.size());
  if (i.hosting) {
    for (const Member& m : i.room.members)
      if (m.id != i.set.id) i.reliable(m.addr, kRoomGone, w);
  } else {
    w.str(i.set.id);
    i.reliable(i.room.host, kLeave, w);
  }
  i.conns.clear();
  i.have_room = i.hosting = false;
}

void Endpoint::set_room_attrs(const std::vector<Attr>& attrs) {
  Impl& i = *impl_;
  std::lock_guard lk(i.mu);
  if (!i.have_room || !i.hosting) return;
  for (const Attr& a : attrs) {
    std::erase_if(i.room.attrs, [&](const Attr& o) { return o.type == a.type && o.id == a.id; });
    i.room.attrs.push_back(a);
  }
  i.refresh_hidden();
}

bool Endpoint::in_room(Room* out) const {
  std::lock_guard lk(impl_->mu);
  if (impl_->have_room && out) *out = impl_->room;
  return impl_->have_room;
}

u32 Endpoint::connect(const std::string& member_id) {
  Impl& i = *impl_;
  std::lock_guard lk(i.mu);
  if (!i.have_room || member_id == i.set.id) return 0;
  Member* m = i.member(member_id);
  if (!m) return 0;
  u32 id = i.next_conn++;
  if (!i.next_conn) i.next_conn = 1;
  i.conns[id] = {member_id, m->addr, 1, Clock::now()};
  i.last_rx.emplace(key(m->addr), Clock::now());
  return id;
}

int Endpoint::status(u32 conn, Addr* peer) const {
  std::lock_guard lk(impl_->mu);
  auto it = impl_->conns.find(conn);
  if (it == impl_->conns.end()) return 0;
  if (peer) *peer = it->second.addr;
  return it->second.state;
}

void Endpoint::disconnect(u32 conn) {
  std::lock_guard lk(impl_->mu);
  impl_->conns.erase(conn);
}

bool Endpoint::vport_open(u16 vport) {
  std::lock_guard lk(impl_->mu);
  return impl_->run && impl_->vports.emplace(vport, std::deque<Packet>{}).second;
}
void Endpoint::vport_close(u16 vport) {
  std::lock_guard lk(impl_->mu);
  impl_->vports.erase(vport);
}

bool Endpoint::send(u16 from_vport, const Addr& to, u16 to_vport, const u8* data, size_t size, bool members_only) {
  Impl& i = *impl_;
  if (size > kMaxDatagram - 16) return false;
  std::lock_guard lk(i.mu);
  if (!i.run) return false;
  // Check and send under the same lock so a restart cannot send to a previous room's peer.
  // Lost paths drop packets silently until signaling reports DEAD.
  if (members_only && (!i.have_room || std::none_of(i.room.members.begin(), i.room.members.end(),
                                                   [&](const Member& m) { return m.addr == to; }))) return true;
  Writer w = i.head(kData);
  w.u16_(from_vport), w.u16_(to_vport);
  w.bytes(data, size);
  i.raw(to, w.b);
  return true;
}

bool Endpoint::recv(u16 vport, Packet* out) {
  std::lock_guard lk(impl_->mu);
  auto it = impl_->vports.find(vport);
  if (it == impl_->vports.end() || it->second.empty()) return false;
  if (!out) return true;
  *out = std::move(it->second.front());
  it->second.pop_front();
  return true;
}

}  // namespace rt::online
