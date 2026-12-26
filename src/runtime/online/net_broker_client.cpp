#include "runtime/online/net_broker_client.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <mutex>
#endif

namespace rt::online {
namespace {
const char* channel() {
#ifdef _WIN32
  return nullptr;
#else
  return std::getenv("ACFA_NET_BROKER");
#endif
}
}  // namespace

bool has_net_broker() {
  const char* value = channel();
  return value && *value;
}

int request_udp_socket(const std::string& bind, u16 port, std::string* local_addresses, std::string* error) {
  if (local_addresses) local_addresses->clear();
  if (error) error->clear();
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return -1;
  };
#ifdef _WIN32
  return fail("no helper");
#else
  static std::mutex mu;
  std::lock_guard lk(mu);
  const char* value = channel();
  if (!value || !*value) return fail("no helper");
  int fd = -1, type = 0;
  const char* end = value + std::strlen(value);
  auto parsed = std::from_chars(value, end, fd);
  sockaddr_storage peer{};
  socklen_t len = sizeof peer, size = sizeof type;
  if (parsed.ec != std::errc{} || parsed.ptr != end || fd < 0 ||
      getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size) || type != SOCK_SEQPACKET ||
      getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &len) || peer.ss_family != AF_UNIX)
    return fail("invalid network helper channel");
  if (bind.empty() || bind.find_first_of(" \r\n\t\0", 0, 5) != std::string::npos)
    return fail("invalid local address");
  std::string request = "udp " + bind + " " + std::to_string(port) + "\n";
  if (send(fd, request.data(), request.size(), MSG_NOSIGNAL | MSG_DONTWAIT) != ssize_t(request.size()))
    return fail("could not reach the network helper");

  using namespace std::chrono;
  auto until = steady_clock::now() + seconds(3);
  pollfd p{fd, POLLIN, 0};
  for (;;) {
    auto left = ceil<milliseconds>(until - steady_clock::now()).count();
    int rc = left > 0 ? poll(&p, 1, int(left)) : 0;
    if (rc > 0) break;
    if (rc < 0 && errno == EINTR) continue;
    // Replies have no request ID. A late socket must never satisfy a different bind request.
    shutdown(fd, SHUT_RDWR);
    return fail(rc ? "network helper unavailable" : "network helper did not answer within 3 seconds");
  }

  char data[1024];
  alignas(cmsghdr) char control[CMSG_SPACE(2 * sizeof(int))]{};
  iovec io{data, sizeof data};
  msghdr msg{};
  msg.msg_iov = &io;
  msg.msg_iovlen = 1;
  msg.msg_control = control;
  msg.msg_controllen = sizeof control;
  int flags = MSG_DONTWAIT;
#ifdef MSG_CMSG_CLOEXEC
  flags |= MSG_CMSG_CLOEXEC;
#endif
  ssize_t n = recvmsg(fd, &msg, flags);
  if (n < 0) return fail("could not read the network helper reply");

  // Even a truncated or empty packet can transfer descriptors.
  int received = -1;
  bool extra = false;
  for (auto* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
    if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
    size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
    for (size_t i = 0; i < count; ++i) {
      int next;
      std::memcpy(&next, CMSG_DATA(c) + i * sizeof(int), sizeof next);
      if (received < 0) received = next;
      else {
        close(next);
        extra = true;
      }
    }
  }
  auto reject = [&](const char* why) {
    if (received >= 0) close(received);
    return fail(why);
  };
  if (extra || (msg.msg_flags & MSG_CTRUNC)) return reject("network helper sent too many sockets");
  if (msg.msg_flags & MSG_TRUNC) return reject("network helper reply too long");
  if (!n) return reject("network helper closed the channel");
  constexpr auto invalid = "invalid network helper reply";
  std::string reply(data, n - 1);
  if (data[n - 1] != '\n' || reply.find_first_of("\r\n\0", 0, 3) != std::string::npos) return reject(invalid);
  if (reply.starts_with("err ") && reply.size() > 4 && received < 0) return fail(reply.substr(4));
  if (!reply.starts_with("ok ")) return reject(invalid);
  if (received < 0) return reject("network helper sent no socket");
#ifndef MSG_CMSG_CLOEXEC
  if (fcntl(received, F_SETFD, FD_CLOEXEC) < 0) return reject("could not secure the network socket");
#endif
  std::string addresses = reply.substr(3);
  if (!addresses.empty()) {
    for (size_t pos = 0;;) {
      size_t comma = addresses.find(',', pos);
      in_addr ip{};
      if (inet_pton(AF_INET, addresses.substr(pos, comma - pos).c_str(), &ip) != 1) return reject(invalid);
      if (comma == std::string::npos) break;
      pos = comma + 1;
    }
  }
  if (local_addresses) *local_addresses = addresses;
  return received;
#endif
}

}  // namespace rt::online
