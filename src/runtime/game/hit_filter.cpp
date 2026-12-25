// Collision leaf functions with the pre-filter of hit_filter.h in front of the guest code. Some maps
// keep their whole floor in one node (map 050: 648 triangles, no tree), and the guest tests every
// triangle of it for every query. ACFA_HIT_FILTER=off runs the guest alone, =check runs both on each
// call, compares what they wrote and keeps the guest's result.
#include "runtime/game/hit_filter.h"

#include <atomic>
#include <cstdlib>
#include <string>
#include <vector>

#include "runtime/log.h"

namespace ppu {
namespace {

enum class Mode { On, Off, Check };
Mode mode() {
  static const Mode m = [] {
    const char* e = std::getenv("ACFA_HIT_FILTER");
    const std::string v = e ? e : "";
    const Mode r = v == "off" ? Mode::Off : v == "check" ? Mode::Check : Mode::On;
    LOG_I("hit", "collision pre-filter: %s", r == Mode::Off ? "off (the game's own code alone)" : r == Mode::Check ? "check (both run, differences are logged)" : "on");
    return r;
  }();
  return m;
}

struct Span {
  u32 at, size;
};
using Leaf = void (*)(Ctx&, void (*)(Ctx&));

// Everything either function writes outside its frame lies in `spans`; `ignored` is the w of the
// segment's direction, which the guest copies from an uninitialised stack word.
void check(const char* what, Ctx& ctx, void (*orig)(Ctx&), Leaf leaf, const std::vector<Span>& spans, u32 ignored) {
  static std::atomic<u64> calls{0}, wrong{0};
  thread_local std::vector<u8> before, after;
  size_t total = 0;
  for (const Span& s : spans) total += s.size;
  before.resize(total);
  after.resize(total);
  auto save = [&](std::vector<u8>& to) {
    size_t o = 0;
    for (const Span& s : spans) std::memcpy(to.data() + o, mem() + s.at, s.size), o += s.size;
  };
  save(before);
  const Ctx entry = ctx;
  leaf(ctx, orig);
  save(after);
  const u32 r3 = u32(ctx.r[3]);
  size_t o = 0;
  for (const Span& s : spans) std::memcpy(mem() + s.at, before.data() + o, s.size), o += s.size;
  ctx = entry;
  orig(ctx);
  u32 bad = 0;
  o = 0;
  for (const Span& s : spans)
    for (u32 i = 0; i < s.size; i += 4, o += 4)
      if (!bad && s.at + i != ignored && std::memcmp(after.data() + o, mem() + s.at + i, 4)) bad = s.at + i;
  if (ignored && r3 != u32(ctx.r[3])) bad = 3;  // only the segment function returns something
  if (bad && ++wrong <= 20) LOG_E("hit", "%s: filter and guest differ at 0x%x (query 0x%x)", what, bad, u32(entry.r[3]));
  if (u64 n = ++calls; n % 100000 == 0) LOG_I("hit", "%llu leaf calls compared, %llu differ", (unsigned long long)n, (unsigned long long)wrong.load());
}

}  // namespace

void hook_hit_segment_leaf(Ctx& ctx, void (*orig)(Ctx&)) {
  if (mode() == Mode::Off) return orig(ctx);
  if (mode() == Mode::On) return hitfilter::segment_leaf(ctx, orig);
  const u32 q = u32(ctx.r[3]), object = u32(ctx.r[4]), result = r32(q + 4);
  check("segment", ctx, orig, hitfilter::segment_leaf, {{q, 224}, {object, 96}, {result, 2052}, {result + 0x10900, 0x58}}, q + 108);
}

void hook_hit_sphere_leaf(Ctx& ctx, void (*orig)(Ctx&)) {
  if (mode() == Mode::Off) return orig(ctx);
  if (mode() == Mode::On) return hitfilter::sphere_leaf(ctx, orig);
  const u32 q = u32(ctx.r[3]), result = r32(q + 4);
  check("sphere", ctx, orig, hitfilter::sphere_leaf, {{q, 17636}, {result, 2052}, {result + 0x10900, 0x58}}, 0);
}

}  // namespace ppu
