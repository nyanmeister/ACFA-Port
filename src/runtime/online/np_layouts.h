// Matching result buffers. All links are absolute 32-bit addresses within the returned image.
#pragma once
#include "runtime/online/online.h"

namespace rt::online::np {

std::vector<u8> attributes(u32 base, const std::vector<Attr>& attrs);
std::vector<u8> room_status(u32 base, const Room& room);
std::vector<u8> joined_room(u32 base, const RoomId& lobby, const Room& room, bool search_join = false);
std::vector<u8> room_list(u32 base, const RoomId& lobby, u32 start, u32 total, const std::vector<Room>& rooms);

// Inputs may span separate allocations. The reader returns null for an inaccessible range.
using Read = std::function<const u8*(u32 address, u32 length)>;
bool read_attributes(u32 head, const Read& read, std::vector<Attr>& out, bool keys_only = false);

struct Condition {
  u32 type, id, op, value;
};
bool read_conditions(u32 head, const Read& read, std::vector<Condition>& out);
bool matches(const Room& room, const std::vector<Condition>& conditions);
std::vector<Attr> requested(const Room& room, const std::vector<Attr>& keys);

}  // namespace rt::online::np
