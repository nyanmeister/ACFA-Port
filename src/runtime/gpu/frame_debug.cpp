#include "runtime/gpu/frame_debug.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <set>
#include <string_view>
#include <utility>

#include "common/file.h"
#include "runtime/gpu/d3d11_device.h"
#include "runtime/gpu/png.h"
#include "runtime/gpu/render_targets.h"
#include "runtime/gpu/rsx_texture.h"
#include "runtime/gpu/submit.h"
#include "runtime/gpu/window.h"
#include "runtime/log.h"
#include "runtime/rsx/methods.h"
#include "runtime/rsx/rsx_internal.h"

namespace rt {
namespace {
std::atomic<bool> g_key_enabled{false};
std::atomic<u32> g_requests{0};
}  // namespace

bool gpu::frame_dump_key(bool pressed) {
  if (!g_key_enabled.load()) return false;
  if (pressed) ++g_requests;
  return true;
}

namespace rsx::frame_debug {
namespace {
namespace fs = std::filesystem;
using acfa::strprintf;
using std::string;
using std::string_view;

fs::path g_root;
float g_fog_scale = 1;
std::map<u64, Experiment> g_experiments;
bool g_override = false;
u32 g_next_frame = 1;

string id_text(u64 id) { return strprintf("%016llx", (unsigned long long)id); }

string_view take(string_view& s, char sep) {
  auto part = s.substr(0, s.find(sep));
  s.remove_prefix(part.size() + (part.size() < s.size()));
  return part;
}

template <class T>
bool number(string_view s, T& value) {
  if (s.empty()) return false;
  auto end = s.data() + s.size();
  auto result = std::from_chars(s.data(), end, value);
  return result.ec == std::errc{} && result.ptr == end && std::isfinite(value);
}

bool parse_id(string_view s, u64& id) {
  if (s.starts_with("0x") || s.starts_with("0X")) s.remove_prefix(2);
  if (s.empty()) return false;
  auto end = s.data() + s.size();
  auto result = std::from_chars(s.data(), end, id, 16);
  return result.ec == std::errc{} && result.ptr == end;
}

bool constant(string_view s) {
  u64 id;
  u32 slot;
  std::array<float, 4> v;
  if (!parse_id(take(s, ':'), id) || !number(take(s, ':'), slot) || slot >= 256) return false;
  for (int i = 0; i < 3; ++i)
    if (!number(take(s, ','), v[i])) return false;
  if (!number(s, v[3])) return false;
  g_experiments[id].constants[slot] = v;
  g_override = true;
  return true;
}

string_view option(const char* name) {
  const char* value = std::getenv(name);
  if (!value || !*value) return {};
  LOG_I("frame", "%s=%s", name, value);
  return value;
}

// Two triangles form a screen rectangle if they share a diagonal and all four
// outside edges enclose the viewport. Also accept an oversized single triangle.
struct Point {
  double x, y;
  constexpr bool operator==(const Point&) const = default;
};
struct Edge {
  Point a, b;
  constexpr double side(Point p) const {
    return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
  }
};

constexpr bool covers(std::span<const Point> p, Point lo, Point hi) {
  if (p.size() != 3 && p.size() != 6) return false;
  Edge cuts[2]{};
  for (size_t i = 0; i < p.size(); i += 3) {
    double area = Edge{p[i], p[i + 1]}.side(p[i + 2]);
    if (!area) return false;
    int outside = 0;
    for (size_t j = 0; j < 3; ++j) {
      Edge e{p[i + j], p[i + (j + 1) % 3]};
      if (area < 0) std::swap(e.a, e.b);
      for (Point q : {lo, Point{hi.x, lo.y}, hi, Point{lo.x, hi.y}}) {
        if (e.side(q) < 0) {
          if (++outside > 1) return false;
          cuts[i / 3] = e;
          break;
        }
      }
    }
    if (!outside) return true;
  }
  return p.size() == 6 && cuts[0].a == cuts[1].b && cuts[0].b == cuts[1].a;
}

constexpr Point quad[] = {{0, 0}, {10, 0}, {10, 8}, {10, 8}, {0, 8}, {0, 0}};
constexpr Point oversized[] = {{0, 0}, {20, 0}, {0, 16}};
constexpr Point gap[] = {{0, 0}, {10, 0}, {10, 8}, {10, 8}, {0, 8}, {0, 2}};
static_assert(covers(quad, {0, 0}, {10, 8}) && !covers(quad, {0, 0}, {11, 8}));
static_assert(covers(oversized, {0, 0}, {10, 8}) && !covers(gap, {0, 0}, {10, 8}));
static_assert(!covers(std::span(quad).first<3>(), {0, 0}, {10, 8}));

struct Rect {
  u32 x, y, w, h;
  string text() const { return strprintf("%u,%u,%u,%u", x, y, w, h); }
};
Rect rect(u32 base) {
  u32 x = reg(base), y = reg(base + 4);
  return {x & 0xffff, y & 0xffff, x >> 16, y >> 16};
}

// Use the real vertex fetch, indices, viewport transform and constants. The renderer
// otherwise leaves GS and SO unbound. No rasterization, including in ZPASS queries.
struct Probe {
  ID3D11Buffer* output = nullptr;
  ID3D11Buffer* staging = nullptr;
  bool failed = false;
  bool missing_stream = false;

  ~Probe() {
    if (output) output->Release();
    if (staging) staging->Release();
  }

  bool read(ID3D11DeviceContext* c, const Draw& d, Point* p, const Targets& t) {
    if (!output) {
      D3D11_BUFFER_DESC desc{6 * 16, D3D11_USAGE_DEFAULT, D3D11_BIND_STREAM_OUTPUT, 0, 0, 0};
      if (FAILED(gpu::device().dev->CreateBuffer(&desc, nullptr, &output))) return false;
      desc.Usage = D3D11_USAGE_STAGING;
      desc.BindFlags = 0;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      if (FAILED(gpu::device().dev->CreateBuffer(&desc, nullptr, &staging))) return false;
    }
    UINT offset = 0;
    c->GSSetShader(d.positions, nullptr, 0);
    c->SOSetTargets(1, &output, &offset);
    if (d.indexed) c->DrawIndexed(d.count, d.start, 0);
    else c->Draw(d.count, d.start);
    c->SOSetTargets(0, nullptr, nullptr);
    c->GSSetShader(nullptr, nullptr, 0);
    c->CopyResource(staging, output);
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (FAILED(c->Map(staging, 0, D3D11_MAP_READ, 0, &ms))) return false;
    auto* v = static_cast<const float*>(ms.pData);
    for (u32 i = 0; i < d.count; ++i, v += 4) {
      double w = v[3];
      if (!(w > 0) || !std::isfinite(w)) break;
      p[i] = {(1 + v[0] / w) * t.width / 2, (1 - v[1] / w) * t.height / 2};
    }
    c->Unmap(staging, 0);
    return true;
  }

  bool fullscreen(const Targets& t, const Draw& d, Rect vp, Rect sc) {
    if (failed || !d.triangles || (d.count != 3 && d.count != 6)) return false;
    u32 right = std::min(vp.x + vp.w, t.width), bottom = std::min(vp.y + vp.h, t.height);
    if (right <= vp.x || bottom <= vp.y || sc.x > vp.x || sc.y > vp.y ||
        sc.x + sc.w < right || sc.y + sc.h < bottom) return false;
    if (!d.positions) {
      if (!missing_stream) LOG_W("frame", "vertex stream output unavailable, some full-screen flags missing");
      missing_stream = true;
      return false;
    }
    Point p[6];
    for (auto& q : p) q = {NAN, NAN};
    gpu::rec().call_sync([&](ID3D11DeviceContext* c) { failed = !read(c, d, p, t); });
    if (failed) LOG_W("frame", "position readback failed, remaining full-screen flags unavailable");
    for (u32 i = 0; i < d.count; ++i)
      if (!std::isfinite(p[i].x) || !std::isfinite(p[i].y)) return false;
    return covers({p, d.count}, {vp.x + 0.5, vp.y + 0.5}, {right - 0.5, bottom - 0.5});
  }
};

string address(u32 location, u32 offset) {
  return strprintf("%s:0x%08x", location ? "main" : "local", offset);
}
string surface(const Surface* s) {
  return s ? address(s->location, s->offset) + strprintf(" %ux%u fmt=%u", s->gw, s->gh, s->format) : "-";
}

struct Capture {
  fs::path dir;
  Probe probe;
  string rows, passes;
  std::map<u64, string> constants;
  std::map<std::pair<u32, u32>, u32> writers;
  u32 index = 0, pass = 0, draws = 0, full = 0;
  std::set<u64> programs;
  string colors;
  string depth_only;
  // A new binding can recreate storage at the same address before the pass ends.
  // Keep the underlying textures alive independently of the Surface objects.
  std::array<ID3D11Texture2D*, 4> targets{};
  bool hdr = false;

  explicit Capture(fs::path path) : dir(std::move(path)) {
    rows = "draw\tpass\tcolor\tmrt\tdepth\tviewport\tscissor\tprimitive\tindexed\tcount\tfullscreen\tfp\tvp"
           "\tblend\tsrc\tdst\tequation\tcolor_mask\tblend_mrt\tmask_mrt\tdepth_test\tdepth_write\talpha_test"
           "\tcull\tfog_mode\tfog_p0\tfog_p1\treads_fog";
    for (u32 i = 0; i < 16; ++i) rows += "\ttex" + std::to_string(i);
    rows += '\n';
  }

  void image(const string& name, ID3D11Texture2D* tex) {
    std::vector<u8> pixels;
    u32 w = 0, h = 0;
    bool ok = false;
    gpu::rec().call_sync([&](ID3D11DeviceContext*) {
      ok = tex ? gpu::read_back_texture(tex, pixels, w, h) : gpu::read_back_last_frame(pixels, w, h, false);
    });
    if (!ok || !gpu::write_png((dir / name).string(), w, h, pixels))
      LOG_W("frame", "could not save %s", name.c_str());
  }

  void close_pass() {
    if (!pass) return;
    passes += strprintf("%02u\t%s\tdraws=%u\tfullscreen=%u\tfp=", pass, colors.c_str(), draws, full);
    for (u64 id : programs) {
      if (id != *programs.begin()) passes += ',';
      passes += id_text(id);
    }
    if (hdr) passes += "\tfloat clamped to [0,1]";
    if (!depth_only.empty()) passes += "\tdepth only (no color PNG) " + depth_only;
    passes += '\n';
    for (u32 i = 0; i < targets.size(); ++i) {
      if (!targets[i]) continue;
      image(i ? strprintf("pass-%02u-%c.png", pass, 'A' + i) : strprintf("pass-%02u.png", pass), targets[i]);
      targets[i]->Release();
      targets[i] = nullptr;
    }
  }

  void bind(const Targets& t) {
    string label;
    std::array<ID3D11Texture2D*, 4> next{};
    for (u32 i = 0; i < t.count; ++i) {
      if (i) label += ';';
      label += char('A' + (reg(m::SET_SURFACE_COLOR_TARGET) == 2 ? 1 : i));
      label += '=' + surface(t.color[i]);
      next[i] = t.color[i]->tex;
    }
    if (!t.count) label = "-";
    if (pass && colors == label && next == targets) return;
    close_pass();
    ++pass;
    draws = full = 0;
    programs.clear();
    colors = std::move(label);
    depth_only = t.count ? "" : surface(t.depth);
    targets = next;
    for (auto* tex : targets) if (tex) tex->AddRef();
    hdr = t.count && t.color_format >= 11 && t.color_format <= 13;
  }

  void wrote(const Surface* s) {
    if (s) writers[{s->location, s->offset}] = pass;
  }

  void save(const string& name, const string& text) {
    try {
      acfa::write_text(dir / name, text);
    } catch (const std::exception& e) {
      LOG_W("frame", "%s", e.what());
    }
  }

  void finish(bool presented) {
    close_pass();
    if (presented) image("final.png", nullptr);
    else LOG_W("frame", "no presentation at closing flip");
    save("draws.tsv", rows);
    for (auto& [id, text] : constants) save("fp-" + id_text(id) + ".txt", text);
    save("passes.txt", passes);
    LOG_I("frame", "%s: %u draws, %u passes", dir.string().c_str(), index, pass);
  }
};
std::unique_ptr<Capture> g_capture;
}  // namespace

void init() {
  for (auto name : {"ACFA_FP_SKIP", "ACFA_FP_COPY"}) {
    auto list = option(name);
    while (!list.empty()) {
      u64 id;
      if (!parse_id(take(list, ','), id)) LOG_W("frame", "%s: ignoring invalid hexadecimal id", name);
      else if (string_view(name) == "ACFA_FP_SKIP") g_experiments[id].skip = true;
      else {
        g_experiments[id].copy = true;
        g_override = true;
      }
    }
  }
  auto list = option("ACFA_FP_CONST");
  while (!list.empty())
    if (!constant(take(list, ';'))) LOG_W("frame", "ACFA_FP_CONST: ignoring invalid override");
  auto scale = option("ACFA_FOG_SCALE");
  if (!scale.empty() && (!number(scale, g_fog_scale) || g_fog_scale < 0)) {
    LOG_W("frame", "invalid fog scale, using 1");
    g_fog_scale = 1;
  }
  auto dir = option("ACFA_FRAME_DUMP");
  if (dir.empty()) return;
  try {
    fs::path root = fs::absolute(dir);
    acfa::guard_write(root);
    fs::create_directories(root);
    g_root = root;
    g_key_enabled = true;
  } catch (const std::exception& e) {
    LOG_W("frame", "frame dumps disabled: %s", e.what());
  }
}

bool enabled() { return !g_root.empty(); }
float fog_scale() { return g_fog_scale; }
bool capturing() { return bool(g_capture); }
bool inspect_draws() { return capturing() || g_override; }

const Experiment* experiment(u64 id) {
  auto it = g_experiments.find(id);
  if (it == g_experiments.end()) return nullptr;
  const auto& e = it->second;
  LOG_I("frame", "first fp %s: skip=%d copy=%d constants=%zu", id_text(id).c_str(), e.skip, e.copy, e.constants.size());
  return &e;
}

void flip(bool presented) {
  if (!enabled()) return;
  if (g_capture) {
    g_capture->finish(presented);
    g_capture.reset();
  }
  try {
    bool key = g_requests.load() != 0;
    fs::path trigger = g_root / "dump";
    std::error_code ec;
    if (!key && !fs::is_regular_file(fs::symlink_status(trigger, ec))) return;
    fs::path dir;
    do {
      dir = g_root / strprintf("frame-%03u", g_next_frame++);
      acfa::guard_write(dir);
    } while (!fs::create_directory(dir));
    if (key) --g_requests;
    else if (!fs::remove(trigger)) return;
    g_capture = std::make_unique<Capture>(dir);
    LOG_I("frame", "capturing %s", dir.string().c_str());
  } catch (const std::exception& e) {
    LOG_W("frame", "could not start dump, disabling captures: %s", e.what());
    g_key_enabled = false;
    g_root.clear();
  }
}

ID3D11GeometryShader* position_stream(const void* code, size_t size) {
  D3D11_SO_DECLARATION_ENTRY position{0, "SV_Position", 0, 0, 4, 0};
  UINT stride = 16;
  ID3D11GeometryShader* shader = nullptr;
  gpu::device().dev->CreateGeometryShaderWithStreamOutput(code, size, &position, 1, &stride, 1,
                                                          D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &shader);
  return shader;
}

void clear(const Targets& t, u32 mask) {
  if (!g_capture) return;
  g_capture->bind(t);
  if (mask & 0xf0)
    for (u32 i = 0; i < t.count; ++i) g_capture->wrote(t.color[i]);
  if ((mask & 1) || ((mask & 2) && t.depth_format == 2)) g_capture->wrote(t.depth);
}

void draw(const Targets& t, const Draw& d, bool depth_written) {
  Capture& f = *g_capture;
  f.bind(t);
  Rect vp = rect(m::SET_VIEWPORT_HORIZONTAL), sc = rect(m::SET_SCISSOR_HORIZONTAL);
  bool full = f.probe.fullscreen(t, d, vp, sc);
  ++f.index;
  ++f.draws;
  f.programs.insert(d.fp);
  if (full) ++f.full;
  // The full-screen test misses this game's post-processing rectangles (drawn as quads); a draw
  // of one rectangle is cheap to record either way, so its program and constants are kept too.
  if (full || d.count <= 6) {
    auto [it, first] = f.constants.try_emplace(d.fp);
    if (first) {
      f.save("fp-" + id_text(d.fp) + ".hlsl", d.source);
      it->second = "draw\tconst\tx\ty\tz\tw\n";
    }
    for (size_t i = 0; i < d.constants.size(); i += 4)
      it->second += strprintf("%u\t%zu\t%.9g\t%.9g\t%.9g\t%.9g\n", f.index, i / 4, d.constants[i],
                              d.constants[i + 1], d.constants[i + 2], d.constants[i + 3]);
  }
  f.rows += strprintf("%u\t%u\t%s\t0x%x\t%s\t%s\t%s\t%u\t%d\t%u\t%d\t%s\t%s",
                      f.index, f.pass, f.colors.c_str(), reg(m::SET_SURFACE_COLOR_TARGET), surface(t.depth).c_str(),
                      vp.text().c_str(), sc.text().c_str(), d.primitive, d.indexed, d.count, full,
                      id_text(d.fp).c_str(), id_text(d.vp).c_str());
  f.rows += strprintf("\t%u\t0x%08x\t0x%08x\t0x%08x\t0x%08x\t0x%x\t0x%x",
                      reg(m::SET_BLEND_ENABLE), reg(m::SET_BLEND_FUNC_SFACTOR), reg(m::SET_BLEND_FUNC_DFACTOR),
                      reg(m::SET_BLEND_EQUATION), reg(m::SET_COLOR_MASK), reg(m::SET_BLEND_ENABLE_MRT), reg(m::SET_COLOR_MASK_MRT));
  bool z = t.depth && reg(m::SET_DEPTH_TEST_ENABLE);
  bool alpha = reg(m::SET_ALPHA_TEST_ENABLE) && !(t.color_format >= 11 && t.color_format <= 13);
  f.rows += strprintf("\t%d\t%d\t%d\t0x%x\t0x%x\t%.9g\t%.9g\t%d",
                      z, z && reg(m::SET_DEPTH_MASK), alpha, reg(m::SET_CULL_FACE_ENABLE) ? reg(m::SET_CULL_FACE) : 0,
                      reg(m::SET_FOG_MODE), std::bit_cast<float>(reg(m::SET_FOG_PARAMS)),
                      std::bit_cast<float>(reg(m::SET_FOG_PARAMS + 4)), d.reads_fog);
  for (u32 u = 0; u < 16; ++u) {
    f.rows += '\t';
    if (!(d.bound & (1u << u))) continue;
    const auto& tex = d.textures[u];
    f.rows += address(tex.location, tex.offset) + strprintf(" %ux%ux%u fmt=0x%02x", tex.width, tex.height, tex.depth, tex.format);
    if (d.from_target & (1u << u)) {
      auto it = f.writers.find({tex.location, tex.offset});
      f.rows += it == f.writers.end() ? " rt:earlier" : " rt:" + std::to_string(it->second);
    }
  }
  f.rows += '\n';
  // Feedback samples the copy made before this draw. Publish writes only after its inputs.
  for (u32 i = 0; i < t.count; ++i) {
    if (i ? reg(m::SET_COLOR_MASK_MRT) & (0xf << (4 * i)) : reg(m::SET_COLOR_MASK) & 0x01010101)
      f.wrote(t.color[i]);
  }
  if (depth_written) f.wrote(t.depth);
}

}  // namespace rsx::frame_debug
}  // namespace rt
