// The game's type 6 sockets. Addresses are 16 big-endian bytes, results are counts or
// descriptors (zero for other successes), or a negative PS3 errno. All I/O is non-blocking.
#pragma once
#include <mutex>

#include "runtime/online/online.h"

namespace rt::online {

class P2pSockets {
 public:
  explicit P2pSockets(Endpoint& ep) : ep_(ep) {}
  ~P2pSockets();

  s32 socket();
  s32 bind(s32 fd, const u8* addr, size_t len);
  s32 setsockopt(s32 fd, s32 level, s32 opt, u32 value);
  s32 sendto(s32 fd, const u8* buf, size_t len, s32 flags, const u8* addr, size_t alen);
  s32 recvfrom(s32 fd, u8* buf, size_t len, s32 flags, u8* addr, size_t alen);
  s32 poll(s32 fd, u16 events, u16& revents);
  s32 shutdown(s32 fd, s32 how);
  s32 close(s32 fd);

 private:
  struct Socket {
    bool open = false;
    u16 vport = 0;  // zero until bound
    bool ready = false;
    Packet next;  // poll must leave the first datagram available to recvfrom
  };
  Socket* lookup(s32 fd);  // mu_ held

  Endpoint& ep_;
  std::mutex mu_;
  std::array<Socket, 32> sockets_;
};

}  // namespace rt::online
