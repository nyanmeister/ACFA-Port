// Render target storage shared by the RSX draw path and frame diagnostics.
#pragma once
#include <d3d11.h>

#include "common/bytes.h"

namespace rt::rsx {

struct Surface {
  u32 location = 0, offset = 0, format = 0;
  u32 width = 0, height = 0;  // storage: the game's size times the render scale
  bool depth = false;
  u32 gw = 0, gh = 0;  // the game's size (antialiased surfaces: their super-sized storage)
  DXGI_FORMAT dxgi = DXGI_FORMAT_UNKNOWN;
  ID3D11Texture2D* tex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11DepthStencilView* dsv = nullptr;
  ID3D11ShaderResourceView* srv = nullptr;
  u64 last_frame = 0;
  u64 written = 0;  // serial of the last draw/clear that targeted it
  // Copy for draws that sample the surface they render to (feedback), refreshed when written.
  ID3D11Texture2D* copy = nullptr;
  ID3D11ShaderResourceView* copy_srv = nullptr;
  u64 copy_serial = ~0ull;
  // Depth surfaces sampled with a color format: the D24S8 bits as A8R8G8B8 texels.
  ID3D11ShaderResourceView* stencil_srv = nullptr;
  ID3D11Texture2D* as_color = nullptr;
  ID3D11RenderTargetView* as_color_rtv = nullptr;
  ID3D11ShaderResourceView* as_color_srv = nullptr;
  u64 as_color_serial = ~0ull;
};

struct Targets {
  Surface* color[4] = {};
  u32 count = 0;
  Surface* depth = nullptr;
  u32 width = 0, height = 0, color_format = 0, depth_format = 0;
  u32 sx = 1, sy = 1;    // antialiasing: samples per pixel in x and y (the game's storage is clip size * s)
  u32 sw = 0, sh = 0;    // the bound targets' storage size
  float fx = 1, fy = 1;  // storage pixels per clip pixel (antialiasing times the render scale)
  bool valid = false;
};

}  // namespace rt::rsx
