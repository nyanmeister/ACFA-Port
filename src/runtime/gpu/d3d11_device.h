// Direct3D 11 device, swap chain and presentation (owned by the RSX FIFO thread).
#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>

#include <functional>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "runtime/game/key_guide.h"

namespace rt::gpu {

struct Device {
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* ctx = nullptr;
  IDXGISwapChain1* swap = nullptr;
  ID3D11RenderTargetView* backbuffer_rtv = nullptr;
  u32 width = 1280, height = 720;
  bool no_overwrite_srv = false;  // D3D11.1: NO_OVERWRITE maps of dynamic buffers with shader resource views
};
Device& device();

bool device_init(void* hwnd);  // hwnd may be null (headless: no swap chain)
// Compiles HLSL with the OS d3dcompiler; returns nullptr and logs on failure.
// Shader compilation statistics of this run.
void shader_stats(u32* compiled, u32* cached, double* seconds);
ID3DBlob* compile_hlsl(const std::string& src, const char* entry, const char* target);

// The game's input thread publishes context changes. Only the presenting thread handles the picture.
void set_preview_gameplay(bool playing);
void load_mission_preview();
void save_mission_preview();
// Presents `srv` (any size) scaled to the window.
void present_texture(ID3D11ShaderResourceView* srv, u32 src_w, u32 src_h, const game::Guides& guides);
// On the presenting thread, if no flip has shown the notice yet.
void present_closing_notice();
// Exclusive fullscreen (DXGI) in a display mode of the window's output (0: the desktop's
// resolution / refresh rate). Carried out by the presenting thread before its next present;
// re-entered when the window is in front again after DXGI left it (Alt+Tab).
void request_exclusive(bool on, u32 w = 0, u32 h = 0, u32 hz = 0);
bool exclusive_active();
// Copies the last presented frame to CPU memory (RGBA8) for captures (waits for the GPU).
bool read_back_last_frame(std::vector<u8>& rgba, u32& w, u32& h, bool graded = true);
// Captures without stalling the frame: begin_capture copies the last presented frame into a
// staging texture; poll_captures (once per frame) reads back the copies the GPU has finished and
// passes their pixels to `done` (RGBA8, tightly packed).
void begin_capture(u32 index);
void poll_captures(const std::function<void(u32 index, std::vector<u8>&& rgba, u32 w, u32 h)>& done);
float half_to_float(u16 h);
// Copies level 0 to RGBA8. Float render targets are clamped, R32 supplies (r,0,0,1).
bool read_back_texture(ID3D11Texture2D* tex, std::vector<u8>& rgba, u32& w, u32& h);

}  // namespace rt::gpu
