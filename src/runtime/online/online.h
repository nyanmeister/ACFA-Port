// Online play between copies of this port, without the PlayStation Network: rooms, connections
// between players and the transport for the game's own packets, over one UDP port.
//
// There is no server. A player who creates a room is its host and answers the other players
// directly: a search asks every address listed in the settings (and, with `lan`, the local
// network by broadcast) for its open room; joining, leaving and the member list go through the
// host. That fits a group of friends on a LAN or a VPN, where every player can reach every other;
// nothing here opens a path through a router. The game's peer-to-peer sockets (Sony's UDP-P2P:
// many virtual ports on one real port) ride on the same UDP port, each datagram carrying the
// sender's and the receiver's virtual port.
//
// This module knows nothing of the game or of guest memory: hle/sceNp.cpp and hle/sys_net.cpp
// translate between the game's calls and it, and tests/online_test.cpp runs several endpoints in
// one process against each other.
#pragma once
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "common/bytes.h"

namespace rt::online {

// An IPv4 address and UDP port, host byte order.
struct Addr {
  u32 ip = 0;
  u16 port = 0;
  bool operator==(const Addr& o) const { return ip == o.ip && port == o.port; }
};
std::string to_string(const Addr& a);

struct Settings {
  std::string id;    // the player's unique id among the players, 1-16 characters (the NpId's text)
  std::string name;  // the name other players see, up to 48 bytes
  std::string bind = "0.0.0.0";  // local address
  u16 port = 3658;               // local UDP port, and the default port of peers (the PS3's P2P port)
  std::vector<std::string> peers;  // other players: "address" or "address:port"; only they are searched and answered
  bool lan = true;  // also search the local network by broadcast, and answer private-range addresses
  // How long a silent peer counts as connected. A lost path shows up after this long.
  std::chrono::milliseconds dead_after{12000};
  std::chrono::milliseconds search_for{700};  // how long a search collects answers
  int drop_every = 0;  // tests: every n-th outgoing datagram is lost (0: none)
  int adopt_socket = -1;  // transfers a bound IPv4 UDP socket to start(), including on setup failure
};

// A room attribute as the matching library has them: `type` and `id` are the game's (type 2 basic
// number, 3 game binary, 4 game number); a number or a byte string.
struct Attr {
  u32 type = 0, id = 0;
  bool binary = false;
  u32 number = 0;
  std::vector<u8> data;
  bool operator==(const Attr& o) const {
    return type == o.type && id == o.id && binary == o.binary && number == o.number && data == o.data;
  }
};

using RoomId = std::array<u8, 28>;

struct Member {
  std::string id, name;
  Addr addr;  // as this endpoint reaches the member; zero for itself
  bool owner = false;
};

struct Room {
  RoomId id{};
  std::vector<Attr> attrs;
  std::vector<Member> members;  // empty in search results
  Addr host;
};

enum class RoomEvent { MemberJoined, MemberLeft, RoomGone };
enum class ConnEvent { Established, Dead };

struct Packet {
  Addr from;
  u16 from_vport = 0;
  std::vector<u8> data;
};

class Endpoint {
 public:
  Endpoint();
  ~Endpoint();
  Endpoint(const Endpoint&) = delete;
  Endpoint& operator=(const Endpoint&) = delete;

  // Opens the UDP port and starts the endpoint's thread. False with `error` set when the port
  // cannot be opened.
  bool start(const Settings& s, std::string* error);
  void stop();
  bool running() const;
  Addr local() const;
  Member identity() const;
  // How many peers' last-heard times are kept: room members and connection peers only (read by the test).
  size_t last_rx_count() const;

  // Called on the endpoint's thread, never under its lock.
  void on_room_event(std::function<void(RoomEvent, const Room& room, const Member& who)> fn);
  void on_conn_event(std::function<void(u32 conn, ConnEvent)> fn);

  // ---- rooms (one at a time: hosted or joined) ----
  // Becomes the host of a new room with these attributes; `slots` players at most.
  Room create_room(const std::vector<Attr>& attrs, u32 slots);
  // The open rooms of the configured peers (and the local network). Blocks for Settings::search_for.
  std::vector<Room> search();
  // Joins; false with `error` ("full", "gone", "no answer") otherwise. Blocks up to a few seconds.
  bool join_room(const RoomId& id, const Addr& host, Room* joined, std::string* error);
  void leave_room();                            // a host closes its room
  void set_room_attrs(const std::vector<Attr>& attrs);  // host only: the listed attributes replace their old values
  bool in_room(Room* out = nullptr) const;

  // ---- connections to other members ----
  // Starts connecting to the member with this id; the result arrives as a ConnEvent. 0 when the
  // member is unknown. Connection ids are never 0.
  u32 connect(const std::string& member_id);
  // 0 unknown, 1 pending, 2 active; the peer's address when active.
  int status(u32 conn, Addr* peer) const;
  void disconnect(u32 conn);

  // ---- the game's packets ----
  // One virtual port per socket of the game. Datagrams for a closed port are dropped.
  bool vport_open(u16 vport);
  void vport_close(u16 vport);
  bool send(u16 from_vport, const Addr& to, u16 to_vport, const u8* data, size_t size, bool members_only = false);
  bool recv(u16 vport, Packet* out);  // null out checks readiness without consuming a packet

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace rt::online
