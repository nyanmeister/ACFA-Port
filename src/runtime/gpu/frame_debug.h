// Renderer experiments and single-frame captures. Only frame_dump_key runs outside the FIFO thread.
#pragma once
#include <d3d11.h>

#include <array>
#include <map>
#include <span>
#include <string>

#include "common/bytes.h"

namespace rt::gpu {
struct TexDesc;
}

namespace rt::rsx {
struct Targets;

namespace frame_debug {

struct Experiment {
  bool skip = false, copy = false;
  std::map<u32, std::array<float, 4>> constants;
};

void init();
bool enabled();  // captures configured, even between requests
float fog_scale();
const Experiment* experiment(u64 id);  // once on a pixel shader cache miss
bool inspect_draws();  // capturing, copying textures or overriding constants
bool capturing();
void flip(bool presented);
void clear(const Targets& t, u32 mask);

// Capture the translated VS's clip positions without rasterizing another draw.
ID3D11GeometryShader* position_stream(const void* code, size_t size);
struct Draw {
  u64 fp, vp;
  const std::string& source;
  std::span<const float> constants;
  bool reads_fog;
  u32 primitive, count, start;
  bool indexed, triangles;
  ID3D11GeometryShader* positions;
  const gpu::TexDesc* textures;
  u32 bound = 0, from_target = 0;
};
void draw(const Targets& t, const Draw& d, bool depth_written);

}  // namespace frame_debug
}  // namespace rt::rsx
