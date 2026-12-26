// acfa-net-broker: gives a game that runs without network exactly one kind of thing, a bound UDP
// socket, when the game asks for it.
//
//   acfa-net-broker [--fd N] [--] command [arguments...]
//
// The launcher starts the game through this program and puts the sandbox (which has no network)
// in `command`. The broker stays outside the sandbox. It hands the command one end of a socket
// pair (its descriptor number in the environment variable ACFA_NET_BROKER) and answers requests
// on the other end until the command ends, then exits with the command's status.
// --fd N puts that end on descriptor N: a sandbox that clears the environment (bwrap --clearenv)
// drops the variable, and its command line, written before the broker runs, can then name the
// number itself (--setenv ACFA_NET_BROKER N).
//
// Protocol (runtime/online/net_broker_client.h is the game's side), one packet each way:
//   request  "udp <IPv4 address to bind> <port>\n"         for example "udp 0.0.0.0 3658\n"
//   reply    "ok <local IPv4 addresses, comma separated>\n" with the bound socket attached
//            (SCM_RIGHTS), or "err <reason>\n" with nothing attached
//
// A socket belongs to the network namespace it was created in, so the one made here works inside
// the sandbox. What the game can do with it: send and receive UDP from that port. What it still
// cannot do: open any other socket. That is the whole point of the arrangement, so the broker
// knows nothing else: no TCP, no ports below 1024, no names to resolve, no settings to read.
// The game closes the socket to go offline and asks again to come back.
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "acfa_version.h"

namespace {

volatile sig_atomic_t g_child = 0;

// TERM, INT and HUP sent to the broker are meant for the game.
void forward(int sig) {
  if (g_child > 0) kill(g_child, sig);
}

std::string local_addresses() {
  std::string out;
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return out;
  for (ifaddrs* a = list; a; a = a->ifa_next) {
    if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
    if (!(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
    char text[INET_ADDRSTRLEN];
    if (!inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr, text, sizeof text)) continue;
    if (!out.empty()) out += ',';
    out += text;
  }
  freeifaddrs(list);
  return out;
}

// The bound socket, or -1 with `why` set.
int make_udp(const char* request, std::string* why) {
  char address[32] = {};
  unsigned port = 0;
  char rest = 0;
  // "udp", one address without spaces, one number, then nothing but the newline.
  if (std::sscanf(request, "udp %31s %u%c", address, &port, &rest) != 3 || rest != '\n') return *why = "request not understood", -1;
  if (port < 1024 || port > 65535) return *why = "the port must be between 1024 and 65535", -1;
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons(static_cast<uint16_t>(port));
  if (inet_pton(AF_INET, address, &sa.sin_addr) != 1) return *why = "the address to bind is not an IPv4 address", -1;
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return *why = std::string("socket: ") + std::strerror(errno), -1;
  if (bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) != 0) {
    *why = errno == EADDRINUSE ? "UDP port " + std::to_string(port) + " is in use by another program" : std::string("bind: ") + std::strerror(errno);
    close(fd);
    return -1;
  }
  return fd;
}

void reply(int channel, const std::string& text, int attach) {
  iovec iov{const_cast<char*>(text.data()), text.size()};
  msghdr msg{};
  msg.msg_iov = &iov;
  msg.msg_iovlen = 1;
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
  if (attach >= 0) {
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    cmsghdr* c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int));
    std::memcpy(CMSG_DATA(c), &attach, sizeof(int));
  }
  sendmsg(channel, &msg, MSG_NOSIGNAL);
}

int exit_status(int status) { return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0); }

}  // namespace

int main(int argc, char** argv) {
  int first = 1;
  if (argc > 1 && std::strcmp(argv[1], "--version") == 0) {
    std::printf("acfa-net-broker %s\n", ACFA_VERSION);
    return 0;
  }
  int wanted_fd = -1;
  if (argc > 2 && std::strcmp(argv[1], "--fd") == 0) {
    wanted_fd = std::atoi(argv[2]);
    first = 3;
    if (wanted_fd < 3 || wanted_fd > 1023) {
      std::fprintf(stderr, "acfa-net-broker: --fd takes a descriptor number from 3 to 1023\n");
      return 2;
    }
  }
  if (first < argc && std::strcmp(argv[first], "--") == 0) ++first;
  if (first >= argc) {
    std::fprintf(stderr, "usage: acfa-net-broker [--fd N] [--] command [arguments...]\n");
    return 2;
  }
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) != 0) {
    std::perror("acfa-net-broker: socketpair");
    return 1;
  }
  pid_t child = fork();
  if (child < 0) {
    std::perror("acfa-net-broker: fork");
    return 1;
  }
  if (child == 0) {
    close(pair[0]);
    int end = pair[1];
    if (wanted_fd >= 0 && wanted_fd != end) {
      if (dup2(end, wanted_fd) < 0) {
        std::fprintf(stderr, "acfa-net-broker: descriptor %d cannot be used: %s\n", wanted_fd, std::strerror(errno));
        _exit(127);
      }
      close(end);
      end = wanted_fd;
    }
    fcntl(end, F_SETFD, 0);  // this end is for the command: it must survive the exec
    setenv("ACFA_NET_BROKER", std::to_string(end).c_str(), 1);
    execvp(argv[first], argv + first);
    std::fprintf(stderr, "acfa-net-broker: cannot start %s: %s\n", argv[first], std::strerror(errno));
    _exit(127);
  }
  close(pair[1]);
  g_child = child;
  struct sigaction sa {};
  sa.sa_handler = forward;
  for (int sig : {SIGTERM, SIGINT, SIGHUP}) sigaction(sig, &sa, nullptr);

  // Requests are rare (a player flipping a switch). Five a second is far more than that and
  // keeps a game that asks in a loop from spinning this process.
  auto next_allowed = std::chrono::steady_clock::now();
  int status = 0;
  for (;;) {
    if (waitpid(child, &status, WNOHANG) == child) return exit_status(status);
    pollfd p{pair[0], POLLIN, 0};
    int n = poll(&p, 1, 500);
    if (n < 0 && errno != EINTR) break;
    if (n <= 0) continue;
    char request[64] = {};
    ssize_t got = recv(pair[0], request, sizeof request - 1, 0);
    if (got <= 0) break;  // every holder of the other end is gone
    auto now = std::chrono::steady_clock::now();
    if (now < next_allowed) {
      reply(pair[0], "err too many requests\n", -1);
      continue;
    }
    next_allowed = now + std::chrono::milliseconds(200);
    std::string why;
    int fd = make_udp(request, &why);
    if (fd < 0) {
      reply(pair[0], "err " + why + "\n", -1);
    } else {
      reply(pair[0], "ok " + local_addresses() + "\n", fd);
      close(fd);  // the game holds it now
    }
  }
  while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
  return exit_status(status);
}
