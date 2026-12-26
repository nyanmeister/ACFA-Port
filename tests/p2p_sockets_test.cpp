// The game's UDP-P2P calls on two endpoints, 127.0.0.6 and .7 on UDP 36581.
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include "runtime/online/p2p_sockets.h"

using namespace rt::online;
using std::chrono::milliseconds;

namespace {

int g_failed = 0, g_checked = 0;
bool expect(const char* what, bool ok) {
  ++g_checked;
  if (!ok) {
    ++g_failed;
    std::printf("FAIL %s\n", what);
  }
  return ok;
}

Settings settings(const char* id, const char* ip, const char* peer) {
  Settings s;
  s.id = s.name = id;
  s.bind = ip;
  s.port = 36581;
  s.peers = {peer};
  s.lan = false;
  return s;
}

bool connect_players(Endpoint& a, Endpoint& b) {
  std::string err;
  if (!expect("host starts", a.start(settings("alpha", "127.0.0.6", "127.0.0.7"), &err))) return false;
  if (!expect("guest starts", b.start(settings("bravo", "127.0.0.7", "127.0.0.6"), &err))) return false;
  Room room = a.create_room({}, 2);
  if (!expect("guest joins", b.join_room(room.id, {0x7f000006, 36581}, nullptr, &err))) return false;
  u32 ab = a.connect("bravo"), ba = b.connect("alpha");
  if (!expect("both connections created", ab && ba)) return false;
  Addr peer_a, peer_b;
  for (int i = 0; i < 300; ++i) {
    if (a.status(ab, &peer_b) == 2 && b.status(ba, &peer_a) == 2) break;
    std::this_thread::sleep_for(milliseconds(10));
  }
  return expect("both active with peer addresses", a.status(ab, &peer_b) == 2 && b.status(ba, &peer_a) == 2 &&
                peer_a == Addr{0x7f000006, 36581} && peer_b == Addr{0x7f000007, 36581});
}

bool readable(P2pSockets& sockets, s32 fd) {
  u16 events = 0;
  for (int i = 0; i < 300; ++i) {
    if (sockets.poll(fd, 1, events) != 0) return events == 1;
    std::this_thread::sleep_for(milliseconds(10));
  }
  return false;
}

// The peer's IP with a different UDP port is a stranger. Observe the wire as well as the result.
void stranger(P2pSockets& sockets, s32 fd) {
  int sink = socket(AF_INET, SOCK_DGRAM, 0);
  if (!expect("observer socket", sink >= 0)) return;
  sockaddr_in local{};
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(0x7f000007);
  local.sin_port = htons(36582);
  if (expect("observer binds", bind(sink, reinterpret_cast<sockaddr*>(&local), sizeof local) == 0)) {
    const u8 to[16] = {16, 2, 0x8e, 0xe6, 127, 0, 0, 7, 0x27, 0x11, 0, 0, 0, 0, 0, 0};
    const u8 msg[] = {2, 4, 6};
    expect("send to stranger reports full count", sockets.sendto(fd, msg, 3, 0, to, 16) == 3);
    pollfd p{sink, POLLIN, 0};
    expect("no datagram reaches stranger", poll(&p, 1, 50) == 0);
  }
  close(sink);
}

void play() {
  Endpoint a, b;
  if (!connect_players(a, b)) return;
  P2pSockets host(a), guest(b);
  // Bind *:3658, channels 10001, 6001, 6003, 6004, 6005.
  const u8 binds[][16] = {
      {16, 2, 0x0e, 0x4a, 0, 0, 0, 0, 0x27, 0x11, 0, 0, 0, 0, 0, 0},
      {16, 2, 0x0e, 0x4a, 0, 0, 0, 0, 0x17, 0x71, 0, 0, 0, 0, 0, 0},
      {16, 2, 0x0e, 0x4a, 0, 0, 0, 0, 0x17, 0x73, 0, 0, 0, 0, 0, 0},
      {16, 2, 0x0e, 0x4a, 0, 0, 0, 0, 0x17, 0x74, 0, 0, 0, 0, 0, 0},
      {16, 2, 0x0e, 0x4a, 0, 0, 0, 0, 0x17, 0x75, 0, 0, 0, 0, 0, 0},
  };
  s32 channels[5];
  for (int i = 0; i < 5; ++i) {
    channels[i] = host.socket();
    if (!expect("host creates and binds channel", channels[i] > 0 && host.bind(channels[i], binds[i], 16) == 0)) return;
  }
  s32 game = channels[1], session = guest.socket();
  if (!expect("guest binds 10001", session > 0 && guest.bind(session, binds[0], 16) == 0)) return;
  expect("broadcast", host.setsockopt(game, 0xffff, 0x20, 1) == 0);
  expect("non-blocking", host.setsockopt(game, 0xffff, 0x1100, 1) == 0);
  u8 buf[9216] = {}, from[16];
  u16 events = 0xffff;
  expect("empty non-blocking receive", host.recvfrom(game, buf, sizeof buf, 0, from, 16) == -35);
  expect("empty poll clears revents", host.poll(game, 1, events) == 0 && events == 0);
  expect("empty socket writable only", host.poll(game, 0x0d, events) == 1 && events == 4);

  // Deliberately cross channels so the destination cannot pass for the sender.
  const u8 host6001[16] = {16, 2, 0x8e, 0xe5, 127, 0, 0, 6, 0x17, 0x71, 0, 0, 0, 0, 0, 0};
  const u8 guest10001[16] = {16, 2, 0x8e, 0xe5, 127, 0, 0, 7, 0x27, 0x11, 0, 0, 0, 0, 0, 0};
  const u8 msg[] = {9, 0, 8, 3, 7};
  expect("guest sends five bytes", guest.sendto(session, msg, 5, 0, host6001, 16) == 5);
  if (!expect("6001 becomes readable", readable(host, game))) return;
  for (s32 fd : channels)
    if (fd != game) expect("other channel empty", host.recvfrom(fd, buf, sizeof buf, 0x80, from, 16) == -35);
  expect("repeat poll readable and writable", host.poll(game, 0x0d, events) == 1 && events == 5);
  expect("short address buffer refused", host.recvfrom(game, buf, sizeof buf, 0x80, from, 15) == -22);
  std::memset(from, 0xff, 16);
  expect("host receives intact payload", host.recvfrom(game, buf, sizeof buf, 0x80, from, 16) == 5 &&
         std::memcmp(buf, msg, 5) == 0);
  expect("sender address is 127.0.0.7:36581 virtual 10001", std::memcmp(from, guest10001, 16) == 0);
  expect("poll clears after receive", host.poll(game, 1, events) == 0 && events == 0);
  expect("drained receive would block", host.recvfrom(game, buf, sizeof buf, 0x80, from, 16) == -35);

  expect("host sends five bytes", host.sendto(game, msg, 5, 0, guest10001, 16) == 5);
  if (!expect("10001 becomes readable", readable(guest, session))) return;
  std::memset(buf, 0xff, 4);
  expect("short buffer returns three bytes", guest.recvfrom(session, buf, 3, 0x80, from, 16) == 3);
  expect("only prefix copied", buf[0] == 9 && buf[1] == 0 && buf[2] == 8 && buf[3] == 0xff);
  expect("sender address is 127.0.0.6:36581 virtual 6001", std::memcmp(from, host6001, 16) == 0);
  expect("tail discarded", guest.recvfrom(session, buf, sizeof buf, 0x80, from, 16) == -35);
  stranger(host, game);

  s32 duplicate = host.socket();
  expect("duplicate bind refused", host.bind(duplicate, binds[1], 16) == -48);
  expect("packet pending at close", guest.sendto(session, msg, 5, 0, host6001, 16) == 5 && readable(host, game));
  expect("shutdown then close", host.shutdown(game, 2) == 0 && host.close(game) == 0);
  expect("closed descriptor invalid", host.close(game) == -9);
  s32 replacement = host.socket();
  expect("6001 available again", host.bind(replacement, binds[1], 16) == 0);
  expect("rebound socket empty", host.poll(replacement, 1, events) == 0 && events == 0);

  expect("send to rebound port", guest.sendto(session, msg + 2, 3, 0, host6001, 16) == 3);
  s32 n = -35;
  for (int i = 0; i < 300 && n == -35; ++i) {
    n = host.recvfrom(replacement, buf, sizeof buf, 0x80, from, 16);
    if (n == -35) std::this_thread::sleep_for(milliseconds(10));
  }
  expect("receive without poll", n == 3 && buf[0] == 8 && buf[1] == 3 && buf[2] == 7);
}

}  // namespace

int main() {
  play();
  std::printf("%d checks, %d failed\n", g_checked, g_failed);
  return g_failed ? 1 : 0;
}
