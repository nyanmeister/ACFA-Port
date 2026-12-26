#include "runtime/online/p2p_sockets.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace rt::online {
namespace {

constexpr s32 kBadFd = 9, kInvalid = 22, kTooManyFiles = 24, kWouldBlock = 35;
constexpr s32 kMsgSize = 40, kAddrInUse = 48, kNetDown = 50;
constexpr u16 kIn = 1, kOut = 4;

bool valid_address(const u8* addr, size_t len) {
  return addr && len == 16 && addr[0] == 16 && addr[1] == 2 && acfa::rd_be16(addr + 8) != 0;
}

}  // namespace

P2pSockets::~P2pSockets() {
  for (const Socket& s : sockets_)
    if (s.vport) ep_.vport_close(s.vport);
}

P2pSockets::Socket* P2pSockets::lookup(s32 fd) {
  if (fd <= 0 || size_t(fd) > sockets_.size()) return nullptr;
  Socket& s = sockets_[fd - 1];
  return s.open ? &s : nullptr;
}

s32 P2pSockets::socket() {
  std::lock_guard lk(mu_);
  for (size_t i = 0; i < sockets_.size(); ++i) {
    if (sockets_[i].open) continue;
    sockets_[i].open = true;
    return s32(i + 1);
  }
  return -kTooManyFiles;
}

s32 P2pSockets::bind(s32 fd, const u8* addr, size_t len) {
  std::lock_guard lk(mu_);
  Socket* s = lookup(fd);
  if (!s) return -kBadFd;
  // The game binds *:3658 even when the endpoint uses a different UDP port.
  if (s->vport || !valid_address(addr, len) || acfa::rd_be16(addr + 2) != 3658 || acfa::rd_be32(addr + 4))
    return -kInvalid;
  u16 port = acfa::rd_be16(addr + 8);
  if (!ep_.vport_open(port)) return -kAddrInUse;
  s->vport = port;
  return 0;
}

s32 P2pSockets::setsockopt(s32 fd, s32 level, s32 opt, u32 value) {
  std::lock_guard lk(mu_);
  if (!lookup(fd)) return -kBadFd;
  // SO_BROADCAST is unused for peer traffic. The endpoint already receives without waiting.
  return level == 0xffff && (opt == 0x20 || opt == 0x1100) && value == 1 ? 0 : -kInvalid;
}

s32 P2pSockets::sendto(s32 fd, const u8* buf, size_t len, s32 flags, const u8* addr, size_t alen) {
  std::lock_guard lk(mu_);
  Socket* s = lookup(fd);
  if (!s) return -kBadFd;
  if (!s->vport || !buf || flags || !valid_address(addr, alen)) return -kInvalid;
  if (len > 65000 - 16) return -kMsgSize;  // Endpoint::send's payload limit
  Addr to{acfa::rd_be32(addr + 4), acfa::rd_be16(addr + 2)};
  if (!to.port) to.port = 3658;
  // Connections are made to room members. Drop a lost path silently until signaling reports DEAD.
  Room room;
  if (ep_.in_room(&room)) {
    for (const Member& m : room.members) {
      if (!(m.addr == to)) continue;
      if (!ep_.send(s->vport, to, acfa::rd_be16(addr + 8), buf, len)) return -kNetDown;
      break;
    }
  }
  return s32(len);
}

s32 P2pSockets::recvfrom(s32 fd, u8* buf, size_t len, s32 flags, u8* addr, size_t alen) {
  std::lock_guard lk(mu_);
  Socket* s = lookup(fd);
  if (!s) return -kBadFd;
  if (!s->vport || !buf || (flags & ~0x80) || !addr || alen < 16) return -kInvalid;
  if (!s->ready && !ep_.recv(s->vport, &s->next)) return -kWouldBlock;
  s->ready = false;
  Packet p = std::move(s->next);
  addr[0] = 16;
  addr[1] = 2;
  acfa::wr_be16(addr + 2, p.from.port);
  acfa::wr_be32(addr + 4, p.from.ip);
  acfa::wr_be16(addr + 8, p.from_vport);
  std::memset(addr + 10, 0, 6);
  size_t n = std::min(len, p.data.size());
  if (n) std::memcpy(buf, p.data.data(), n);
  return s32(n);
}

s32 P2pSockets::poll(s32 fd, u16 events, u16& revents) {
  std::lock_guard lk(mu_);
  Socket* s = lookup(fd);
  if (!s || !s->vport) return -kInvalid;
  if ((events & kIn) && !s->ready) s->ready = ep_.recv(s->vport, &s->next);
  revents = events & (kOut | (s->ready ? kIn : 0));
  return revents ? 1 : 0;
}

s32 P2pSockets::shutdown(s32 fd, s32 how) {
  std::lock_guard lk(mu_);
  if (!lookup(fd)) return -kBadFd;
  return how == 2 ? 0 : -kInvalid;  // The game follows this immediately with close.
}

s32 P2pSockets::close(s32 fd) {
  std::lock_guard lk(mu_);
  Socket* s = lookup(fd);
  if (!s) return -kBadFd;
  if (s->vport) ep_.vport_close(s->vport);
  *s = {};
  return 0;
}

}  // namespace rt::online
