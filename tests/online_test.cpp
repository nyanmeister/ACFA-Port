// Online play's core (runtime/online/online.h): endpoints on loopback addresses in one process,
// playing a host, a guest and a latecomer. Expectations are written from the design (who learns
// what, in which order), not read off the code. Run: acfa-online-test (exit status 0: all passed).
// Uses 127.0.0.2 to 127.0.0.5 on UDP ports 36580 to 36583; one run at a time.
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "runtime/online/online.h"

using namespace rt::online;
using std::chrono::milliseconds;

namespace {

int g_failed = 0, g_checked = 0;
void expect(const std::string& what, bool ok) {
  ++g_checked;
  if (ok) return;
  ++g_failed;
  std::printf("FAIL %s\n", what.c_str());
}
template <class F>
bool eventually(F&& f, int ms = 3000) {
  for (int waited = 0; waited < ms; waited += 10) {
    if (f()) return true;
    std::this_thread::sleep_for(milliseconds(10));
  }
  return f();
}

constexpr u16 kPort = 36580;
constexpr u32 kIpA = 0x7f000002, kIpB = 0x7f000003, kIpC = 0x7f000004, kIpD = 0x7f000005;

struct Player {
  std::mutex mu;
  std::vector<std::string> log;  // "joined:<id>@<addr>", "left:<id>", "gone", "conn:<n>:up", "conn:<n>:dead"
  Endpoint ep;  // stop callbacks before destroying their log and lock
  Player() {
    ep.on_room_event([this](RoomEvent e, const Room&, const Member& who) {
      std::lock_guard lk(mu);
      if (e == RoomEvent::MemberJoined) log.push_back("joined:" + who.id + "@" + to_string(who.addr));
      else if (e == RoomEvent::MemberLeft) log.push_back("left:" + who.id);
      else log.push_back("gone");
    });
    ep.on_conn_event([this](u32 conn, ConnEvent e) {
      std::lock_guard lk(mu);
      log.push_back("conn:" + std::to_string(conn) + (e == ConnEvent::Established ? ":up" : ":dead"));
    });
  }
  bool saw(const std::string& entry) {
    std::lock_guard lk(mu);
    for (const auto& l : log)
      if (l == entry) return true;
    return false;
  }
  size_t count(const std::string& entry) {
    std::lock_guard lk(mu);
    size_t n = 0;
    for (const auto& l : log) n += l == entry;
    return n;
  }
};

Settings settings(const char* id, const char* ip, std::vector<std::string> peers, int drop_every = 0) {
  Settings s;
  s.id = id;
  s.name = std::string("Pilot ") + id;
  s.bind = ip;
  s.port = kPort;
  s.peers = std::move(peers);
  s.lan = false;
  s.dead_after = milliseconds(1500);
  s.search_for = milliseconds(300);
  s.drop_every = drop_every;
  return s;
}

const Attr* find(const std::vector<Attr>& attrs, u32 type, u32 id) {
  for (const Attr& a : attrs)
    if (a.type == type && a.id == id) return &a;
  return nullptr;
}

// A co-op room as the game builds it: two slots, kind 8 with regulation 50, the host's name.
std::vector<Attr> coop_attrs() {
  return {{2, 1, false, 2, {}}, {2, 2, false, 0, {}}, {4, 1, false, 50u << 8 | 8, {}}, {4, 3, false, 1234, {}},
          {3, 16, true, 0, {0, 'A', 0, 0}}};
}

void play(int drop_every) {
  const std::string tag = drop_every ? " (every 3rd datagram lost)" : "";
  Player a, b, c;
  std::string err;
  expect("A starts" + tag, a.ep.start(settings("alpha", "127.0.0.2", {"127.0.0.3", "127.0.0.4"}, drop_every), &err));
  expect("B starts" + tag, b.ep.start(settings("bravo", "127.0.0.3", {"127.0.0.2"}, drop_every), &err));
  expect("C starts" + tag, c.ep.start(settings("charlie", "127.0.0.4", {"127.0.0.2"}, drop_every), &err));

  // Nobody hosts: a search finds nothing.
  if (!drop_every) expect("empty search", b.ep.search().empty());

  Room made = a.ep.create_room(coop_attrs(), 2);
  expect("host is the only member and the owner" + tag, made.members.size() == 1 && made.members[0].id == "alpha" && made.members[0].owner);

  // The guest finds exactly that room, with the host's attributes and the library's own numbers.
  std::vector<Room> rooms;
  expect("search finds the room" + tag, eventually([&] { return (rooms = b.ep.search()).size() == 1; }));
  if (rooms.size() != 1) return;
  expect("room id" + tag, rooms[0].id == made.id);
  expect("host address" + tag, rooms[0].host == Addr{kIpA, kPort});
  const Attr* kind = find(rooms[0].attrs, 4, 1);
  expect("game attribute (4,1)" + tag, kind && kind->number == (50u << 8 | 8));
  const Attr* name = find(rooms[0].attrs, 3, 16);
  expect("binary attribute (3,16)" + tag, name && name->binary && name->data == std::vector<u8>({0, 'A', 0, 0}));
  const Attr* total = find(rooms[0].attrs, 2, 1);
  const Attr* now = find(rooms[0].attrs, 2, 4);
  expect("slots (2,1) = 2" + tag, total && total->number == 2);
  expect("members now (2,4) = 1" + tag, now && now->number == 1);

  // Joining: the guest gets both members with the host's address; the host hears of the guest.
  Room joined;
  bool ok = false;
  for (int attempt = 0; attempt < 3 && !ok; ++attempt) ok = b.ep.join_room(rooms[0].id, rooms[0].host, &joined, &err);
  expect("B joins" + tag + ": " + err, ok);
  if (!ok) return;
  expect("B sees two members" + tag, joined.members.size() == 2);
  for (const Member& m : joined.members) {
    if (m.id == "alpha") expect("B: the host is the owner at its address" + tag, m.owner && m.addr == Addr{kIpA, kPort} && m.name == "Pilot alpha");
    else expect("B: itself, not owner, no address" + tag, m.id == "bravo" && !m.owner && m.addr == Addr{});
  }
  expect("A hears of B once" + tag, eventually([&] { return a.saw("joined:bravo@127.0.0.3:36580"); }) && a.count("joined:bravo@127.0.0.3:36580") == 1);
  rooms = b.ep.search();  // B is no peer of itself; ask from C
  std::vector<Room> seen_by_c;
  expect("C sees the room as full" + tag, eventually([&] {
    seen_by_c = c.ep.search();
    const Attr* n = seen_by_c.size() == 1 ? find(seen_by_c[0].attrs, 2, 4) : nullptr;
    return n && n->number == 2;
  }));

  // The room has two slots: the latecomer is refused with the reason.
  Room none;
  err.clear();
  bool c_in = true;
  for (int attempt = 0; attempt < 3; ++attempt) {
    c_in = c.ep.join_room(made.id, {kIpA, kPort}, &none, &err);
    if (err != "no answer") break;
  }
  expect("C is refused: full" + tag + " (got '" + err + "')", !c_in && err == "full");
  expect("C is in no room" + tag, !c.ep.in_room());

  // Connections: each side asks, each gets Established with a nonzero id and the peer's address.
  u32 ab = a.ep.connect("bravo"), ba = b.ep.connect("alpha");
  expect("connection ids are not 0" + tag, ab != 0 && ba != 0);
  expect("no connection to oneself or a stranger" + tag, a.ep.connect("alpha") == 0 && a.ep.connect("nobody") == 0);
  expect("A: established" + tag, eventually([&] { return a.saw("conn:" + std::to_string(ab) + ":up"); }));
  expect("B: established" + tag, eventually([&] { return b.saw("conn:" + std::to_string(ba) + ":up"); }));
  Addr peer;
  expect("A: active, B's address" + tag, a.ep.status(ab, &peer) == 2 && peer == Addr{kIpB, kPort});
  expect("B: active, A's address" + tag, b.ep.status(ba, &peer) == 2 && peer == Addr{kIpA, kPort});
  expect("unknown connection" + tag, a.ep.status(9999, &peer) == 0);

  // The game's packets: delivered to the virtual port they name, with the sender's.
  a.ep.vport_open(10001), a.ep.vport_open(6001), b.ep.vport_open(10001);
  const u8 hello[] = {'h', 'e', 'l', 'l', 'o'};
  Packet got;
  expect("packet arrives on 10001" + tag, eventually([&] {
    b.ep.send(10001, {kIpA, kPort}, 10001, hello, sizeof hello);
    return a.ep.recv(10001, &got);
  }));
  expect("payload, sender address and sender port" + tag,
         got.data == std::vector<u8>(hello, hello + 5) && got.from == Addr{kIpB, kPort} && got.from_vport == 10001);
  Packet other;
  expect("nothing on 6001" + tag, !a.ep.recv(6001, &other));
  b.ep.send(6001, {kIpA, kPort}, 7777, hello, sizeof hello);  // no such port open: dropped
  std::this_thread::sleep_for(milliseconds(100));
  expect("a closed port takes nothing" + tag, !a.ep.recv(7777, &other));
  // A stranger's packet is not delivered (C is a configured peer of A, but in no room with it).
  c.ep.vport_open(10001);
  for (int n = 0; n < 5; ++n) c.ep.send(10001, {kIpA, kPort}, 6001, hello, sizeof hello);
  std::this_thread::sleep_for(milliseconds(150));
  expect("a non-member's packet is dropped" + tag, !a.ep.recv(6001, &other));

  // The guest leaves: the host hears it once, and the connection ends there.
  b.ep.leave_room();
  expect("A hears B leave" + tag, eventually([&] { return a.saw("left:bravo"); }));
  expect("A: connection to B is dead" + tag, eventually([&] { return a.saw("conn:" + std::to_string(ab) + ":dead"); }));
  expect("B is in no room" + tag, !b.ep.in_room());

  // B joins again and then vanishes without a word: the host notices by silence.
  ok = false;
  for (int attempt = 0; attempt < 3 && !ok; ++attempt) ok = b.ep.join_room(made.id, {kIpA, kPort}, &joined, &err);
  expect("B joins again" + tag, ok);
  expect("A hears of B again" + tag, eventually([&] { return a.count("joined:bravo@127.0.0.3:36580") == 2; }));
  b.ep.stop();
  expect("A notices the silent guest" + tag, eventually([&] { return a.count("left:bravo") == 2; }, 5000));

  // C joins; the host closes the room: C is told.
  ok = false;
  for (int attempt = 0; attempt < 3 && !ok; ++attempt) ok = c.ep.join_room(made.id, {kIpA, kPort}, &joined, &err);
  expect("C joins the freed slot" + tag + ": " + err, ok);
  a.ep.leave_room();
  expect("C hears the room is gone" + tag, eventually([&] { return c.saw("gone"); }));
  expect("C is in no room afterwards" + tag, eventually([&] { return !c.ep.in_room(); }));
  expect("the closed room is not found" + tag, c.ep.search().empty());
}

void room_visibility() {
  Player a, b;
  std::string err;
  expect("visibility host starts", a.ep.start(settings("alpha", "127.0.0.2", {"127.0.0.3"}), &err));
  expect("visibility guest starts", b.ep.start(settings("bravo", "127.0.0.3", {"127.0.0.2"}), &err));
  Room made = a.ep.create_room(coop_attrs(), 2);
  auto visible = [&] {
    auto rooms = b.ep.search();
    return rooms.size() == 1 && rooms[0].id == made.id;
  };
  expect("new room is visible", visible());
  a.ep.set_room_attrs({{2, 7, false, 1, {}}});
  expect("setting basic number 7 hides the room", b.ep.search().empty());
  a.ep.set_room_attrs({{4, 7, false, 0, {}}});
  expect("changing game number 7 keeps the room hidden", b.ep.search().empty());
  a.ep.set_room_attrs({{2, 7, false, 0, {}}});
  expect("clearing basic number 7 reveals the same room", visible());
}

void peer_timestamps() {
  Player a, b;
  std::string err;
  expect("timestamp host starts", a.ep.start(settings("alpha", "127.0.0.2", {"127.0.0.3"}), &err));
  Room made = a.ep.create_room(coop_attrs(), 2);
  Settings s = settings("bravo", "127.0.0.3", {"127.0.0.2:36580"});
  for (u16 port = kPort + 1; port <= kPort + 3; ++port) {
    Player visitor;
    s.port = port;
    expect("visitor starts", visitor.ep.start(s, &err));
    auto rooms = visitor.ep.search();
    expect("host answers visitor on " + std::to_string(port), rooms.size() == 1 && rooms[0].id == made.id);
  }
  expect("searches leave no receive timestamps", a.ep.last_rx_count() == 0);
  s.port = kPort;
  expect("timestamp guest starts", b.ep.start(s, &err));
  expect("timestamp guest joins", b.ep.join_room(made.id, {kIpA, kPort}, nullptr, &err));
  expect("host tracks only the guest", a.ep.last_rx_count() == 1);
  expect("guest tracks the host", b.ep.last_rx_count() == 1);
  b.ep.leave_room();
  expect("host stops tracking the departed guest", eventually([&] { return a.ep.last_rx_count() == 0; }));
}

void second_start() {
  Player a, b;
  std::string err;
  Settings s = settings("alpha", "127.0.0.2", {"127.0.0.3"});
  expect("first start succeeds", a.ep.start(s, &err));
  expect("observer starts", b.ep.start(settings("bravo", "127.0.0.3", {"127.0.0.2"}), &err));
  Room made = a.ep.create_room(coop_attrs(), 2);
  expect("second start is refused", !a.ep.start(s, &err) && err == "already running");
  auto rooms = b.ep.search();
  expect("original endpoint still answers after a second start",
         rooms.size() == 1 && rooms[0].id == made.id && rooms[0].host == Addr{kIpA, kPort});
}

void adopted_socket() {
  Player a, b;
  std::string err;
  Settings s = settings("alpha", "127.0.0.2", {"127.0.0.3"});
  int pair[2];
  if (pipe(pair) != 0) return expect("create pipe", false);
  s.adopt_socket = pair[0];
  expect("reject a pipe with a reason", !a.ep.start(s, &err) && !err.empty() && !a.ep.running());
  expect("only the adopted descriptor was closed", fcntl(pair[0], F_GETFD) == -1 && fcntl(pair[1], F_GETFD) >= 0);
  close(pair[1]);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(kIpA);
  addr.sin_port = htons(kPort + 1);
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0 || bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr)) {
    if (fd >= 0) close(fd);
    return expect("bind host by hand", false);
  }
  s.bind = "invalid bind address";  // adoption must skip resolution and bind
  s.adopt_socket = fd;
  expect("start on the supplied socket", a.ep.start(s, &err));
  if (!a.ep.running()) return;
  expect("actual bound address and port", a.ep.local() == Addr{kIpA, kPort + 1});
  expect("normal guest starts", b.ep.start(settings("bravo", "127.0.0.3", {"127.0.0.2:36581"}), &err));
  Room made = a.ep.create_room(coop_attrs(), 2);
  auto rooms = b.ep.search();
  expect("guest finds and joins adopted host", rooms.size() == 1 && rooms[0].id == made.id &&
         b.ep.join_room(rooms[0].id, rooms[0].host, nullptr, &err));
  u32 conn = a.ep.connect("bravo");
  expect("host connects", conn && eventually([&] { return a.ep.status(conn, nullptr) == 2; }));
  const u8 byte = 42;
  expect("unread packet before stop", a.ep.vport_open(6004) &&
         b.ep.send(6001, a.ep.local(), 6004, &byte, 1) && eventually([&] { return a.ep.recv(6004, nullptr); }));
  a.ep.stop();
  expect("stop closes adopted socket", fcntl(fd, F_GETFD) == -1);
  expect("stop reports room and connection loss once", a.count("gone") == 1 &&
         a.count("conn:" + std::to_string(conn) + ":dead") == 1);
  a.ep.create_room({}, 2);
  expect("stopped endpoint stays empty", !a.ep.in_room() && !a.ep.status(conn, nullptr) && !a.ep.vport_open(6001));
  expect("restart with a fresh room list", a.ep.start(settings("alpha", "127.0.0.2", {}), &err) &&
         !a.ep.in_room() && !a.ep.last_rx_count());
  expect("open virtual port survives without stale packets", !a.ep.vport_open(6004) && !a.ep.recv(6004, nullptr));
}

// Garbage and strangers: nothing here may crash or be answered.
void hostile() {
  Player a, stranger;
  std::string err;
  a.ep.start(settings("alpha", "127.0.0.2", {"127.0.0.3"}), &err);
  // 127.0.0.5 is no peer of A, and A has `lan` off.
  stranger.ep.start(settings("mallory", "127.0.0.5", {"127.0.0.2"}), &err);
  Room made = a.ep.create_room(coop_attrs(), 2);
  expect("a stranger's search finds nothing", stranger.ep.search().empty());
  Room none;
  expect("a stranger's join gets no answer", !stranger.ep.join_room(made.id, {kIpA, kPort}, &none, &err) && err == "no answer");
  expect("the host heard of nobody", !a.saw("joined:mallory@127.0.0.5:36580"));
}

// A yes to a join counts only from the host that was asked, and only for the room that was asked
// for. The replies here are written by hand from the wire format, from sockets that are not
// endpoints: 127.0.0.4 is a peer B allows but did not ask; 127.0.0.5 is the host B asked, saying
// yes for a different room. B's Join is the first reliable message of a fresh endpoint, seq 1;
// the replies try 1 to 8 anyway, as someone who cannot see it would.
void join_reply_origin() {
  auto reply_from = [](const char* ip, u8 room_byte, std::atomic<bool>& stop) {
    return std::thread([=, &stop] {
      int fd = socket(AF_INET, SOCK_DGRAM, 0);
      sockaddr_in me{}, to{};
      me.sin_family = to.sin_family = AF_INET;
      me.sin_port = to.sin_port = htons(kPort);
      inet_pton(AF_INET, ip, &me.sin_addr);
      inet_pton(AF_INET, "127.0.0.3", &to.sin_addr);
      if (bind(fd, reinterpret_cast<sockaddr*>(&me), sizeof me) != 0) std::printf("FAIL cannot bind %s\n", ip), ++g_failed;
      for (int round = 0; round < 15 && !stop; ++round) {
        for (u8 of = 1; of <= 8; ++of) {
          std::vector<u8> d = {'A', 'C', 'F', 'A', 1, 6 /* Joined */, 0xDE, 0xAD, 0xBE, 0xEF /* instance */};
          d.insert(d.end(), {0, 0, 0, u8(0x60 + of)});  // the reply's own seq
          d.insert(d.end(), {0, 0, 0, of});             // the Join's seq it claims to answer
          d.insert(d.end(), 28, room_byte);             // room id
          d.insert(d.end(), {2, 2, 0});                 // slots, members, no attributes
          d.insert(d.end(), {7, 'm', 'a', 'l', 'l', 'o', 'r', 'y', 1, 'M', 1, 0, 0, 0, 0, 0, 0});  // the owner
          d.insert(d.end(), {5, 'b', 'r', 'a', 'v', 'o', 1, 'B', 0, 0, 0, 0, 0, 0, 0});            // the joiner
          sendto(fd, d.data(), d.size(), 0, reinterpret_cast<sockaddr*>(&to), sizeof to);
        }
        std::this_thread::sleep_for(milliseconds(100));
      }
      close(fd);
    });
  };
  RoomId asked;
  asked.fill(0x11);
  struct Case { const char* what; const char* from; u8 room_byte; };
  for (const Case& c : {Case{"another peer's yes", "127.0.0.4", 0x11}, Case{"the asked host's yes for another room", "127.0.0.5", 0x5A}}) {
    Player b;
    std::string err;
    b.ep.start(settings("bravo", "127.0.0.3", {"127.0.0.4", "127.0.0.5"}), &err);
    std::atomic<bool> stop{false};
    std::thread t = reply_from(c.from, c.room_byte, stop);
    Room got;
    bool joined = b.ep.join_room(asked, {kIpD, kPort}, &got, &err);
    stop = true;
    t.join();
    expect(std::string(c.what) + " does not join us", !joined && err == "no answer");
    expect(std::string(c.what) + " leaves us in no room", !b.ep.in_room(nullptr));
  }
}

}  // namespace

int main() {
  adopted_socket();
  room_visibility();
  peer_timestamps();
  second_start();
  play(0);
  play(3);
  hostile();
  join_reply_origin();
  std::printf("%d checks, %d failed\n", g_checked, g_failed);
  return g_failed ? 1 : 0;
}
