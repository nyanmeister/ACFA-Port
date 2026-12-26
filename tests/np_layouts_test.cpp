// Matching buffers at nonzero, non-palindromic addresses. Expected bytes include all padding.
#include <cstdio>
#include <random>
#include <span>

#include "runtime/online/np_layouts.h"

using namespace rt::online;

namespace {
int g_failed = 0, g_checked = 0;

void expect(const char* what, bool ok) {
  ++g_checked;
  if (!ok) {
    ++g_failed;
    std::printf("FAIL %s\n", what);
  }
}

void image(const char* what, const std::vector<u8>& actual, std::span<const u8> expected) {
  ++g_checked;
  if (actual.size() != expected.size()) {
    ++g_failed;
    std::printf("FAIL %s size %zu expected %zu\n", what, actual.size(), expected.size());
    return;
  }
  for (size_t i = 0; i < expected.size(); ++i) {
    if (actual[i] == expected[i]) continue;
    ++g_failed;
    std::printf("FAIL %s +%zu got %02x expected %02x\n", what, i, actual[i], expected[i]);
    return;
  }
}

constexpr u32 base = 0x12345600;
constexpr RoomId lobby{31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58};
constexpr RoomId id{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28};

np::Read reader(std::span<const u8> bytes) {
  return [bytes](u32 addr, u32 size) -> const u8* {
    if (addr < base || u64(addr - base) + size > bytes.size()) return nullptr;
    return bytes.data() + (addr - base);
  };
}

void attrs() {
  const std::vector<Attr> values{{3,10,true,0,{0,65,0,66,0,0}}, {4,9,false,0x81234567,{}}};
  const u8 expected[] = {
    0x12,0x34,0x56,0x14, 0,0,0,3, 0,0,0,10, 0x12,0x34,0x56,0x28, 0,0,0,6,
    0,0,0,0, 0,0,0,4, 0,0,0,9, 0x81,0x23,0x45,0x67, 0,0,0,0,
    0,65,0,66,0,0, 0,0
  };
  auto bytes = np::attributes(base, values);
  image("attributes", bytes, expected);
  std::vector<Attr> got;
  expect("attribute round trip", np::read_attributes(base, reader(bytes), got) && got == values);
  expect("truncated binary", !np::read_attributes(base, reader(std::span(expected).first(45)), got));
  expect("requested keys need no data", np::read_attributes(base, reader(std::span(expected).first(40)), got, true)
         && got == std::vector<Attr>{{3,10,true,0,{}}, {4,9,false,0,{}}});
  bytes[3] = 0;
  expect("cyclic list", !np::read_attributes(base, reader(bytes), got));
  const u8 scattered[] = {
    0,0,0,0, 0,0,0,4, 0,0,0,9, 0x81,0x23,0x45,0x67, 0,0,0,0,
    0,65,0,66,0,0, 0,0,
    0x12,0x34,0x56,0, 0,0,0,3, 0,0,0,10, 0x12,0x34,0x56,0x14, 0,0,0,6
  };
  expect("links and payload before head", np::read_attributes(0x1234561c, reader(scattered), got) && got == values);
  std::mt19937 rng(std::random_device{}());
  bool ok = true;
  for (int n = 0; n < 100; ++n) {
    std::vector<Attr> input;
    for (int i = 0; i < n % 17; ++i) {
      Attr a{u32(2 + rng() % 3), u32(i + 1), false, 0, {}};
      a.binary = a.type == 3;
      if (a.binary) {
        a.data.resize(rng() % 100);
        for (u8& b : a.data) b = u8(rng());
      } else a.number = rng();
      input.push_back(a);
    }
    bytes = np::attributes(base, input);
    ok &= np::read_attributes(input.empty() ? 0 : base, reader(bytes), got) && got == input;
  }
  expect("100 mixed attribute lists", ok);
}

void conditions() {
  // Compared type and id deliberately differ from the target.
  const u8 input[] = {
    0x12,0x34,0x56,0x28, 0,0,0,4, 0,0,0,9, 0,0,0,5, 0,0,0,0,
    0,0,0,0, 0,0,0,2, 0,0,0,7, 0x12,0x34,0x56,0x78, 0,0,0,0,
    0,0,0,0, 0,0,0,4, 0,0,0,1, 0,0,0,0, 0,0,0,0,
    0,0,0,0, 0,0,0,2, 0,0,0,8, 0,0,0x32,8, 0,0,0,0
  };
  std::vector<np::Condition> c;
  expect("condition layout", np::read_conditions(base, reader(input), c) && c.size() == 2 &&
         c[0].type == 4 && c[0].id == 9 && c[0].op == 5 && c[0].value == 0x12345678 &&
         c[1].type == 4 && c[1].id == 1 && c[1].op == 0 && c[1].value == 0x3208);
  Room r;
  r.attrs = {{2,1,false,2,{}}, {4,1,false,0x3208,{}}, {4,9,false,0x12345679,{}}};
  expect("target and GE", np::matches(r, c));
  r.attrs[1].number = 0x3308;
  expect("different regulation", !np::matches(r, c));
  expect("requested order", np::requested(r, {{4,9,false,0,{}}, {2,1,false,0,{}}}) ==
         std::vector<Attr>{r.attrs[2], r.attrs[0]});
  expect("truncated condition", !np::read_conditions(base, reader(std::span(input).first(79)), c));
  // Bit i selects comparison i (EQ, NE, LT, LE, GT, GE). Compare 2 against 3, 2 and -1.
  auto comparisons = [&](u32 value) {
    u32 bits = 0;
    for (u32 op = 0; op < 6; ++op)
      if (np::matches(r, {{2,1,op,value}})) bits |= 1u << op;
    return bits;
  };
  expect("six signed operators", comparisons(3) == 0x0e && comparisons(2) == 0x29 && comparisons(~0u) == 0x32);
  expect("missing target", !np::matches(r, {{4,2,0,0}}));
}

void members() {
  Room r;
  r.id = id;
  r.members = {{"AB","First",{},true}, {"CD","Last",{},false}};
  // Each member includes a 36-byte NpId, 52-byte name and 128-byte empty avatar URL.
  const u8 status[] = {
    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28, 0,0,0,0,0,0,0,0,
    0x12,0x34,0x56,0x38, 0,0,0,2, 0,0,0,0, 0,0,0,0, 0,0,0,0
  };
  const u8 first[220] = {0x12,0x34,0x57,0x18, 'A','B',0,0,0,0,0,0,0,0,0,0,0,0,0,0,
                         0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 'F','i','r','s','t'};
  const u8 owner[] = {0,0,0,1};
  const u8 last[224] = {0,0,0,0, 'C','D',0,0,0,0,0,0,0,0,0,0,0,0,0,0,
                        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 'L','a','s','t'};
  std::vector<u8> expected(std::begin(status), std::end(status));
  expected.insert(expected.end(), std::begin(first), std::end(first));
  expected.insert(expected.end(), std::begin(owner), std::end(owner));
  expected.insert(expected.end(), std::begin(last), std::end(last));
  image("room status and members", np::room_status(base, r), expected);

  // Shift the base back by the lobby size so the same member pointers remain valid.
  const u8 prefix[] = {
    31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58, 0,0,0,0,0,0,0,0
  };
  expected.insert(expected.begin(), std::begin(prefix), std::end(prefix));
  image("joined room", np::joined_room(0x123455dc, lobby, r), expected);
  r.attrs = {{4,6,false,0x3456789a,{}}};
  // Four more header bytes, attributes immediately after both members.
  expected.insert(expected.begin() + 92, {0x12,0x34,0x57,0xf8});
  expected.insert(expected.end(), {0,0,0,0, 0,0,0,4, 0,0,0,6, 0x34,0x56,0x78,0x9a, 0,0,0,0});
  auto search = np::joined_room(0x123455d8, lobby, r, true);
  image("search join", search, expected);
}

void listings() {
  Room a, b;
  a.id = id;
  b.id = {71,72,73};
  a.attrs = {{4,9,false,0x76543210,{}}};
  b.attrs = {{3,16,true,0,{0,88,0,0}}};
  const u8 expected[] = {
    31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58, 0,0,0,0,0,0,0,0,
    0,0,0,5, 0,0,0,2, 0,0,0,11, 0x12,0x34,0x56,0x34,
    0x12,0x34,0x56,0x60,
    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28, 0,0,0,0,0,0,0,0,
    0x12,0x34,0x56,0x8c,
    0,0,0,0, 71,72,73,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
    0x12,0x34,0x56,0xa0,
    0,0,0,0, 0,0,0,4, 0,0,0,9, 0x76,0x54,0x32,0x10, 0,0,0,0,
    0,0,0,0, 0,0,0,3, 0,0,0,16, 0x12,0x34,0x56,0xb4, 0,0,0,4, 0,88,0,0
  };
  image("room list", np::room_list(base, lobby, 5, 11, {a,b}), expected);
  const u8 empty[52] = {31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,
                        0,0,0,0,0,0,0,0, 0,0,0,1};
  image("empty list", np::room_list(base, lobby, 1, 0, {}), empty);
}
}  // namespace

int main() {
  attrs();
  conditions();
  members();
  listings();
  std::printf("%d checks, %d failed\n", g_checked, g_failed);
  return g_failed ? 1 : 0;
}
