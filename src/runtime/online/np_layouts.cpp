#include "runtime/online/np_layouts.h"

#include <algorithm>
#include <cstring>

namespace rt::online::np {
namespace {
using acfa::rd_be32;
using acfa::wr_be32;

// Reserve the whole chain before appending payloads. Keep offsets, since appends can move it.
void append_attrs(std::vector<u8>& bytes, u32 base, size_t link, const std::vector<Attr>& attrs) {
  if (attrs.empty()) return;
  size_t pos = bytes.size();
  if (pos) wr_be32(bytes.data() + link, base + pos);
  bytes.resize(pos + 20 * attrs.size());
  for (size_t i = 0; i < attrs.size(); ++i, pos += 20) {
    const Attr& a = attrs[i];
    u8* p = bytes.data() + pos;
    if (i + 1 < attrs.size()) wr_be32(p, base + pos + 20);
    wr_be32(p + 4, a.type);
    wr_be32(p + 8, a.id);
    if (!a.binary) {
      wr_be32(p + 12, a.number);
    } else if (!a.data.empty()) {
      wr_be32(p + 12, base + bytes.size());
      wr_be32(p + 16, a.data.size());
      bytes.insert(bytes.end(), a.data.begin(), a.data.end());
      bytes.resize((bytes.size() + 3) & ~size_t(3));
    }
  }
}

void put_status(std::vector<u8>& bytes, u32 base, size_t pos, const Room& room) {
  size_t first = bytes.size();
  bytes.resize(first + 224 * room.members.size());
  u8* p = bytes.data() + pos;
  std::memcpy(p, room.id.data(), room.id.size());
  if (!room.members.empty()) wr_be32(p + 36, base + first);
  wr_be32(p + 40, room.members.size());
  for (size_t i = 0; i < room.members.size(); ++i) {
    const Member& m = room.members[i];
    size_t at = first + 224 * i;
    u8* member = bytes.data() + at;
    if (i + 1 < room.members.size()) wr_be32(member, base + at + 224);
    // UserInfo starts after next. The avatar URL and the unused parts of NpId stay zero.
    std::memcpy(member + 4, m.id.data(), std::min<size_t>(m.id.size(), 16));
    std::memcpy(member + 40, m.name.data(), std::min<size_t>(m.name.size(), 48));
    wr_be32(member + 220, m.owner);
  }
}

const Attr* find_attr(const Room& room, u32 type, u32 id) {
  for (const Attr& a : room.attrs)
    if (a.type == type && a.id == id) return &a;
  return nullptr;
}
}  // namespace

std::vector<u8> attributes(u32 base, const std::vector<Attr>& attrs) {
  std::vector<u8> bytes;
  append_attrs(bytes, base, 0, attrs);
  return bytes;
}

std::vector<u8> room_status(u32 base, const Room& room) {
  std::vector<u8> bytes(56);
  put_status(bytes, base, 0, room);
  return bytes;
}

std::vector<u8> joined_room(u32 base, const RoomId& lobby, const Room& room, bool search_join) {
  std::vector<u8> bytes(search_join ? 96 : 92);
  std::memcpy(bytes.data(), lobby.data(), lobby.size());
  put_status(bytes, base, 36, room);
  if (search_join) append_attrs(bytes, base, 92, room.attrs);
  return bytes;
}

std::vector<u8> room_list(u32 base, const RoomId& lobby, u32 start, u32 total, const std::vector<Room>& rooms) {
  std::vector<u8> bytes(52 + 44 * rooms.size());
  std::memcpy(bytes.data(), lobby.data(), lobby.size());
  wr_be32(bytes.data() + 36, start);
  wr_be32(bytes.data() + 40, rooms.size());
  wr_be32(bytes.data() + 44, total);
  if (!rooms.empty()) wr_be32(bytes.data() + 48, base + 52);
  for (size_t i = 0; i < rooms.size(); ++i) {
    size_t at = 52 + 44 * i;
    if (i + 1 < rooms.size()) wr_be32(bytes.data() + at, base + at + 44);
    std::memcpy(bytes.data() + at + 4, rooms[i].id.data(), rooms[i].id.size());
    append_attrs(bytes, base, at + 40, rooms[i].attrs);
  }
  return bytes;
}

// The transport carries at most 64 attributes and 1024 bytes per value. The node limit also
// bounds traversal of malformed lists. List requests supply keys only, with no usable value.
bool read_attributes(u32 head, const Read& read, std::vector<Attr>& out, bool keys_only) {
  out.clear();
  while (head) {
    const u8* p = read(head, 20);
    if (!p || out.size() == 64) return false;
    u32 type = rd_be32(p + 4), id = rd_be32(p + 8);
    if (type < 2 || type > 4 || !id || id > 255) return false;
    Attr a{type, id, type == 3, 0, {}};
    head = rd_be32(p);
    if (!keys_only) {
      u32 value = rd_be32(p + 12);
      if (!a.binary) {
        a.number = value;
      } else if (u32 n = rd_be32(p + 16)) {
        if (!value || n > 1024) return false;
        const u8* data = read(value, n);
        if (!data) return false;
        a.data.assign(data, data + n);
      }
    }
    out.push_back(std::move(a));
  }
  return true;
}

bool read_conditions(u32 head, const Read& read, std::vector<Condition>& out) {
  out.clear();
  while (head) {
    const u8* p = read(head, 40);
    if (!p || out.size() == 64 || rd_be32(p + 16) || rd_be32(p + 12) > 5) return false;
    // The embedded comparison is a basic number even for a game-number target.
    out.push_back({rd_be32(p + 4), rd_be32(p + 8), rd_be32(p + 12), rd_be32(p + 32)});
    head = rd_be32(p);
  }
  return true;
}

bool matches(const Room& room, const std::vector<Condition>& conditions) {
  for (const Condition& c : conditions) {
    const Attr* a = find_attr(room, c.type, c.id);
    if (!a || a->binary) return false;
    s32 x = s32(a->number), y = s32(c.value);
    switch (c.op) {
      case 0: if (x != y) return false; break;
      case 1: if (x == y) return false; break;
      case 2: if (x >= y) return false; break;
      case 3: if (x > y) return false; break;
      case 4: if (x <= y) return false; break;
      case 5: if (x < y) return false; break;
      default: return false;
    }
  }
  return true;
}

std::vector<Attr> requested(const Room& room, const std::vector<Attr>& keys) {
  std::vector<Attr> out;
  for (const Attr& key : keys) {
    const Attr* a = find_attr(room, key.type, key.id);
    out.push_back(a && a->binary == key.binary ? *a : key);
  }
  return out;
}

}  // namespace rt::online::np
