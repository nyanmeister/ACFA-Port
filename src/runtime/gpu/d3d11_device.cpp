#include "runtime/gpu/d3d11_device.h"

#include <d3dcompiler.h>
#include <dxgi1_5.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <future>
#include <iterator>
#include <mutex>
#include <set>
#include <utility>

#include "common/crypto.h"
#include "common/file.h"
#include "runtime/config.h"
#include "runtime/gpu/display.h"
#include "runtime/gpu/window.h"
#include "runtime/log.h"
#include "runtime/settings.h"
#include "runtime/game/menu_mouse.h"
#include "runtime/ui/overlay.h"
#ifndef _WIN32
#include "runtime/linux/vkd3d_compile.h"
#endif

namespace rt::gpu {
namespace {

Device g_dev;
HWND g_hwnd = nullptr;
bool g_tearing = false;  // the swap chain was created with DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING
ID3D11VertexShader* g_blit_vs = nullptr;
ID3D11PixelShader* g_plain_ps = nullptr;
ID3D11PixelShader* g_grade_ps = nullptr;
ID3D11SamplerState* g_linear = nullptr;
ID3D11Texture2D* g_last = nullptr;  // ungraded, for captures and the fallback preview
u32 g_last_w = 0, g_last_h = 0;
std::atomic<bool> g_gameplay{false};
ID3D11Texture2D* g_mission = nullptr;
ID3D11RenderTargetView* g_mission_rtv = nullptr;
bool g_mission_dirty = false;
ID3D11ShaderResourceView* g_preview = nullptr;
ID3D11RasterizerState* g_scissor = nullptr;
ID3D11Texture2D* g_ui_copy = nullptr;  // the composed back buffer with the overlay (captures)
bool g_have_ui_copy = false;
u32 g_ui_w = 0, g_ui_h = 0;
// Exclusive fullscreen: requested by any thread, carried out on the presenting thread.
std::atomic<int> g_excl_request{-1};  // -1 none, 0 leave, 1 enter
std::atomic<u32> g_excl_w{0}, g_excl_h{0}, g_excl_hz{0};
std::atomic<bool> g_exclusive{false};
bool g_excl_wanted = false;  // presenting thread: the mode is fullscreen (re-entered after Alt+Tab)
bool g_excl_need_back = false;  // presenting thread: lost while in front; entered again only after the window was in the back
std::chrono::steady_clock::time_point g_excl_retry;

const char* kBlitHlsl = R"(
Texture2D t0 : register(t0);
SamplerState s0 : register(s0);
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut vs_main(uint id : SV_VertexID) {
  VSOut o;
  float2 uv = float2((id << 1) & 2, id & 2);
  o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
  o.uv = uv;
  return o;
}
float4 ps_main(VSOut i) : SV_Target { return float4(t0.Sample(s0, i.uv).rgb, 1); }
)";

// The colour grade (settings: [display] grade): the blit's pixel shader with a shift added to the
// finished picture. The shift is masked so that it leaves alone what must keep its colour: the
// cyan interface (cyan-dominant and bright), already saturated pixels, near-black and near-white.
// One shader per grade, its numbers written into the source: no constant buffer to keep in step.
// The curves were tuned by eye on this game's fog and armour (the grade.glsl prototype they come
// from was compared on captured frames); change them as a set, not one number at a time.
std::string grade_hlsl(const std::string& grade, int strength_percent) {
  const char* shift = grade == "horizon" ? "lerp(float3(-0.037, -0.004, 0.045), float3(0.014, 0.022, 0.034), light) + 0.29 * (y - 0.475) + 0.36 * tint"
                      : grade == "ember" ? "lerp(float3(-0.032, 0.007, 0.029), float3(0.089, 0.024, -0.040), light) + 0.21 * (y - 0.46) + 0.45 * tint"
                                         : "0.41 * (y - 0.495) + 0.73 * tint";  // clarity
  return std::string(kBlitHlsl) + acfa::strprintf(R"(
float4 ps_grade(VSOut i) : SV_Target {
  float3 color = t0.Sample(s0, i.uv).rgb;
  float y = dot(color, float3(0.2126, 0.7152, 0.0722));
  float3 tint = color - y;
  float hi = max(color.r, max(color.g, color.b));
  float lo = min(color.r, min(color.g, color.b));
  float cyan = min(color.g, color.b) - color.r;
  float hud = smoothstep(0.075, 0.22, cyan) * smoothstep(0.33, 0.63, hi);
  float mask = (1.0 - hud) * (1.0 - smoothstep(0.22, 0.55, hi - lo));
  mask *= smoothstep(0.035, 0.29, y) * (1.0 - smoothstep(0.73, 0.985, y));
  float light = smoothstep(0.27, 0.83, y);
  float3 shift = %s;
  return float4(saturate(color + mask * %.4f * shift), 1);
}
)", shift, double(std::clamp(strength_percent, 0, 100)) / 100.0);
}

// Only bytecode compilation runs in the background. The presenting thread owns the shader
// and keeps drawing with it until the replacement is ready. Coalesce slider moves to the latest.
void update_grade(bool startup = false) {
  static std::pair<std::string, int> wanted, building, applied;
  static std::future<ID3DBlob*> pending;
  if (!settings::take_grade_change(wanted.first, wanted.second) && !pending.valid()) return;

  ID3DBlob* code = nullptr;
  bool ready = false;
  if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    try {
      code = pending.get();
    } catch (const std::exception& e) {
      LOG_W("gpu", "colour grade compilation failed: %s", e.what());
    }
    ready = building == wanted;
    if (!ready && code) {
      code->Release();
      code = nullptr;
    }
  }
  if (wanted == applied) return;
  ID3D11PixelShader* next = nullptr;
  if (wanted.first != "off" && wanted.second > 0) {
    if (pending.valid()) return;
    if (!ready) {
      building = wanted;
      auto compile = [src = grade_hlsl(wanted.first, wanted.second)] { return compile_hlsl(src, "ps_grade", "ps_5_0"); };
      if (startup) {
        code = compile();
      } else {
        try {
          pending = std::async(std::launch::async, std::move(compile));
          return;
        } catch (const std::exception& e) {
          LOG_W("gpu", "cannot start colour grade compilation: %s", e.what());
        }
      }
    }
    if (code) {
      g_dev.dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &next);
      code->Release();
    }
    if (next) LOG_I("gpu", "colour grade: %s at %d %%", wanted.first.c_str(), wanted.second);
    else LOG_W("gpu", "colour grade '%s' unavailable; showing the game's own colours", wanted.first.c_str());
  }
  if (g_grade_ps) g_grade_ps->Release();
  g_grade_ps = next;
  applied = wanted;  // a failed shader is retried only after a change
}

}  // namespace

Device& device() { return g_dev; }

// Compiled shaders are kept in the machine-local shader cache, keyed by the SHA-256 of the
// source, entry point, profile and compiler settings: a shader compiles once per installation.
namespace {
std::atomic<u64> g_compile_us{0};
std::atomic<u32> g_compiles{0}, g_cache_hits{0};

#ifndef _WIN32
// Linux: compiled shaders in blobs of DXVK native's ABI (vkd3d's own blobs have the Windows one).
class VectorBlob final : public ID3DBlob {
 public:
  explicit VectorBlob(std::vector<u8> bytes) : bytes_(std::move(bytes)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override {
    *out = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
  ULONG STDMETHODCALLTYPE Release() override {
    ULONG n = --refs_;
    if (!n) delete this;
    return n;
  }
  LPVOID STDMETHODCALLTYPE GetBufferPointer() override { return bytes_.data(); }
  SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return bytes_.size(); }

 private:
  std::vector<u8> bytes_;
  std::atomic<ULONG> refs_{1};
};
#endif
}  // namespace
ID3DBlob* compile_hlsl(const std::string& src, const char* entry, const char* target) {
  const UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3;
  std::string key_src = std::string(target) + "|" + entry + "|" + std::to_string(flags) + "|" + src;
  auto h = acfa::crypto::sha256(key_src.data(), key_src.size());
  std::string name;
  for (int i = 0; i < 16; ++i) name += acfa::strprintf("%02x", h[i]);
  std::filesystem::path file;
  if (!cfg().shader_cache.empty()) {
    file = std::filesystem::path(cfg().shader_cache) / (name + ".dxbc");
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
      try {
        std::vector<u8> bin = acfa::read_file(file);
#ifndef _WIN32
        if (!bin.empty()) {
          g_cache_hits.fetch_add(1);
          return new VectorBlob(std::move(bin));
        }
#else
        ID3DBlob* blob = nullptr;
        if (!bin.empty() && SUCCEEDED(D3DCreateBlob(bin.size(), &blob))) {
          std::memcpy(blob->GetBufferPointer(), bin.data(), bin.size());
          g_cache_hits.fetch_add(1);
          return blob;
        }
#endif
      } catch (...) {
      }
    }
  }
  ID3DBlob* code = nullptr;
  ID3DBlob* err = nullptr;
  auto t0 = std::chrono::steady_clock::now();
#ifdef _WIN32
  HRESULT hr = D3DCompile(src.data(), src.size(), nullptr, nullptr, nullptr, entry, target, flags, 0, &code, &err);
#else
  std::vector<u8> bytes, errors;
  HRESULT hr = vkd3d_compile(src, entry, target, flags, &bytes, &errors) ? S_OK : E_FAIL;
  if (!bytes.empty()) code = new VectorBlob(std::move(bytes));
  if (!errors.empty()) err = new VectorBlob(std::move(errors));
#endif
  u64 us = u64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
  u64 total = g_compile_us.fetch_add(us) + us;
  u32 n = g_compiles.fetch_add(1) + 1;
  if (us > 100000)
    LOG_I("gpu", "slow shader compile: %.0f ms (%s); %u compiled this run, %.1f s in total", us / 1000.0, target, n, total / 1e6);
  if (FAILED(hr)) {
    LOG_E("gpu", "HLSL compile failed (%s/%s): %s", entry, target, err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
    if (err) err->Release();
    return nullptr;
  }
  if (err) err->Release();
  if (!file.empty()) {
    try {
      acfa::write_file(file, code->GetBufferPointer(), code->GetBufferSize());
    } catch (const std::exception& e) {
      LOG_W("gpu", "shader cache: %s", e.what());
    }
  }
  return code;
}

void shader_stats(u32* compiled, u32* cached, double* seconds) {
  *compiled = g_compiles.load();
  *cached = g_cache_hits.load();
  *seconds = g_compile_us.load() / 1e6;
}

bool device_init(void* hwnd) {
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0, got;
  HRESULT hr = D3D11CreateDevice(nullptr, cfg().warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 D3D11_CREATE_DEVICE_BGRA_SUPPORT, &fl, 1, D3D11_SDK_VERSION, &g_dev.dev, &got, &g_dev.ctx);
  if (FAILED(hr)) {
    LOG_E("gpu", "D3D11CreateDevice failed 0x%08lx", hr);
    return false;
  }
  IDXGIDevice* dxdev = nullptr;
  IDXGIAdapter* adapter = nullptr;
  g_dev.dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxdev));
  dxdev->GetAdapter(&adapter);
  DXGI_ADAPTER_DESC ad{};
  adapter->GetDesc(&ad);
  char name[128];
#ifdef _WIN32
  WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, name, sizeof name, nullptr, nullptr);
#else
  std::snprintf(name, sizeof name, "%ls", ad.Description);
#endif
  D3D11_FEATURE_DATA_D3D11_OPTIONS opt{};
  if (SUCCEEDED(g_dev.dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof opt)))
    g_dev.no_overwrite_srv = opt.MapNoOverwriteOnDynamicBufferSRV;
  LOG_I("gpu", "D3D11 device on '%s' (%llu MB VRAM); no-overwrite maps of shader-resource buffers %s", name,
        (unsigned long long)(ad.DedicatedVideoMemory >> 20), g_dev.no_overwrite_srv ? "supported" : "not supported");
  if (hwnd) {
    g_hwnd = static_cast<HWND>(hwnd);
    int cw = 0, ch = 0;
    window_client_size(&cw, &ch);
    if (cw > 0 && ch > 0) g_dev.width = u32(cw), g_dev.height = u32(ch);
    IDXGIFactory2* fac = nullptr;
    adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&fac));
    // Tearing support (DXGI 1.5): needed to present at the game's own rate on variable-refresh
    // displays (gpu/display.h).
    IDXGIFactory5* fac5 = nullptr;
    BOOL tearing = FALSE;
    if (SUCCEEDED(fac->QueryInterface(__uuidof(IDXGIFactory5), reinterpret_cast<void**>(&fac5)))) {
      if (FAILED(fac5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof tearing))) tearing = FALSE;
      fac5->Release();
    }
    g_tearing = tearing;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = g_dev.width;
    sd.Height = g_dev.height;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Flags = g_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    hr = fac->CreateSwapChainForHwnd(g_dev.dev, g_hwnd, &sd, nullptr, nullptr, &g_dev.swap);
    fac->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER);  // the window handles Alt+Enter (borderless fullscreen)
    fac->Release();
    if (FAILED(hr)) {
      LOG_E("gpu", "CreateSwapChainForHwnd failed 0x%08lx", hr);
      return false;
    }
    ID3D11Texture2D* bb = nullptr;
    g_dev.swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
    g_dev.dev->CreateRenderTargetView(bb, nullptr, &g_dev.backbuffer_rtv);
    bb->Release();
    LOG_I("gpu", "swap chain %ux%u, flip model, tearing %s", g_dev.width, g_dev.height, g_tearing ? "supported" : "not supported");
    display::swapchain_created(g_dev.swap, g_tearing);
  }
  adapter->Release();
  dxdev->Release();
  ID3DBlob* vs = compile_hlsl(kBlitHlsl, "vs_main", "vs_5_0");
  if (!vs) return false;
  g_dev.dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_blit_vs);
  vs->Release();
  ID3DBlob* ps = compile_hlsl(kBlitHlsl, "ps_main", "ps_5_0");
  if (!ps) return false;
  g_dev.dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_plain_ps);
  ps->Release();
  if (!g_blit_vs || !g_plain_ps) return false;
  update_grade(true);
  D3D11_SAMPLER_DESC smp{};
  smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
  smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
  smp.MaxLOD = D3D11_FLOAT32_MAX;
  g_dev.dev->CreateSamplerState(&smp, &g_linear);
  return true;
}

// Logs why a creation call failed (once per kind); a removed device is reported with its reason.
void report_failure(const char* what, HRESULT hr) {
  static std::mutex mu;
  static std::set<std::string> seen;
  std::lock_guard lk(mu);
  if (!seen.insert(what).second) return;
  HRESULT removed = g_dev.dev->GetDeviceRemovedReason();
  LOG_E("gpu", "%s failed (0x%08lx)%s", what, (unsigned long)hr,
        removed != S_OK ? acfa::strprintf("; the D3D11 device was removed (reason 0x%08lx)", (unsigned long)removed).c_str() : "");
}

// The swap chain follows the window's client size (resizing, borderless fullscreen), checked
// before each present on the presenting thread.
void resize_to_window() {
  int cw = 0, ch = 0;
  if (g_hwnd) window_client_size(&cw, &ch);
  if (cw <= 0 || ch <= 0) return;  // minimized: keep the buffers
  u32 w = u32(cw), h = u32(ch);
  if (w == g_dev.width && h == g_dev.height) return;
  g_dev.ctx->OMSetRenderTargets(0, nullptr, nullptr);
  if (g_dev.backbuffer_rtv) g_dev.backbuffer_rtv->Release();
  g_dev.backbuffer_rtv = nullptr;
  HRESULT hr = g_dev.swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, g_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0);
  if (FAILED(hr)) report_failure("swap chain resize", hr);
  else g_dev.width = w, g_dev.height = h;
  ID3D11Texture2D* bb = nullptr;
  g_dev.swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
  if (bb) {
    g_dev.dev->CreateRenderTargetView(bb, nullptr, &g_dev.backbuffer_rtv);
    bb->Release();
  }
  LOG_I("gpu", "swap chain resized to %ux%u", g_dev.width, g_dev.height);
}

namespace {
// Presenting thread. DXGI sends the window messages while switching; the window thread keeps
// pumping them (it never waits for this thread).
void enter_exclusive() {
  IDXGIOutput* out = nullptr;
  if (FAILED(g_dev.swap->GetContainingOutput(&out)) || !out) return;
  DXGI_OUTPUT_DESC od{};
  out->GetDesc(&od);
  DXGI_MODE_DESC want{};
  want.Width = g_excl_w ? g_excl_w.load() : u32(od.DesktopCoordinates.right - od.DesktopCoordinates.left);
  want.Height = g_excl_h ? g_excl_h.load() : u32(od.DesktopCoordinates.bottom - od.DesktopCoordinates.top);
  u32 hz = g_excl_hz.load();
  if (!hz) hz = display::output_refresh_hz(od);
  want.RefreshRate = DXGI_RATIONAL{hz, hz ? 1u : 0u};
  want.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  DXGI_MODE_DESC mode{};
  if (FAILED(out->FindClosestMatchingMode(&want, &mode, g_dev.dev))) mode = want;
  g_dev.swap->ResizeTarget(&mode);
  HRESULT hr = g_dev.swap->SetFullscreenState(TRUE, out);
  out->Release();
  if (FAILED(hr)) {  // DXGI_ERROR_NOT_CURRENTLY_AVAILABLE while another window is in front: tried again
    g_excl_retry = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    LOG_I("gpu", "exclusive fullscreen not available now (0x%08lx); trying again when the window is in front", (unsigned long)hr);
    return;
  }
  mode.RefreshRate = DXGI_RATIONAL{0, 0};  // as DXGI recommends after the switch
  g_dev.swap->ResizeTarget(&mode);
  g_exclusive = true;
  display::set_exclusive(true);
  LOG_I("gpu", "exclusive fullscreen %ux%u at %.2f Hz", mode.Width, mode.Height,
        want.RefreshRate.Denominator ? double(want.RefreshRate.Numerator) / want.RefreshRate.Denominator : 0.0);
}

void leave_exclusive() {
  g_dev.swap->SetFullscreenState(FALSE, nullptr);
  g_exclusive = false;
  display::set_exclusive(false);
  LOG_I("gpu", "exclusive fullscreen left");
}

void update_exclusive() {
  int req = g_excl_request.exchange(-1);
  if (req == 0) {
    g_excl_wanted = false;
    if (g_exclusive) leave_exclusive();
    window_exclusive_left();  // the window applies its own mode
  } else if (req == 1) {
    g_excl_wanted = true;
    g_excl_need_back = false;
    if (g_exclusive) leave_exclusive();  // another display mode
    enter_exclusive();
  } else if (g_excl_wanted) {
    BOOL fs = FALSE;
    bool front = window_in_front();
    if (g_exclusive && SUCCEEDED(g_dev.swap->GetFullscreenState(&fs, nullptr)) && !fs) {  // DXGI left it
      g_exclusive = false;
      display::set_exclusive(false);
      // Alt+Tab: the window is in the back now and enters again when it returns to the front.
      // Lost while still in front, the display itself went away (run 20261016-040327: the
      // monitor dropped off 0.3 s after the switch and the output fell back to 1024x768; entering
      // again every half second switched that output's mode 138 times): entered again only after
      // the window has been in the back and returns, or when the player chooses the mode again.
      g_excl_need_back = front;
      LOG_I("gpu", "exclusive fullscreen lost%s", front ? " while the window was in front (the display changed): entered again after the window "
                                                         "was in the back and returns, or when the mode is chosen again"
                                                       : "; entered again when the window is in front");
    }
    if (!front) g_excl_need_back = false;
    if (!g_exclusive && front && !g_excl_need_back && std::chrono::steady_clock::now() >= g_excl_retry) enter_exclusive();
  }
}

}  // namespace

void request_exclusive(bool on, u32 w, u32 h, u32 hz) {
  g_excl_w = w;
  g_excl_h = h;
  g_excl_hz = hz;
  g_excl_request = on ? 1 : 0;
}
bool exclusive_active() { return g_exclusive.load(); }

namespace {

void blit(ID3D11ShaderResourceView* srv, ID3D11RenderTargetView* rtv, const D3D11_VIEWPORT& vp,
          ID3D11PixelShader* ps, const D3D11_RECT* clip = nullptr) {
  auto* c = g_dev.ctx;
  c->OMSetRenderTargets(1, &rtv, nullptr);
  c->OMSetBlendState(nullptr, nullptr, 0xffffffff);
  c->OMSetDepthStencilState(nullptr, 0);
  c->RSSetState(clip ? g_scissor : nullptr);
  if (clip) c->RSSetScissorRects(1, clip);
  c->RSSetViewports(1, &vp);
  c->IASetInputLayout(nullptr);
  c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  c->VSSetShader(g_blit_vs, nullptr, 0);
  c->PSSetShader(ps, nullptr, 0);
  c->PSSetShaderResources(0, 1, &srv);
  c->PSSetSamplers(0, 1, &g_linear);
  c->Draw(3, 0);
  ID3D11ShaderResourceView* none = nullptr;
  c->PSSetShaderResources(0, 1, &none);
}

// A scaled original for PC SETTINGS, or a full-size graded copy on demand for a capture.
ID3D11Texture2D* copy_last(u32 w, u32 h, ID3D11PixelShader* ps) {
  D3D11_TEXTURE2D_DESC td{};
  g_last->GetDesc(&td);
  td.Width = w;
  td.Height = h;
  ID3D11Texture2D* tex = nullptr;
  ID3D11RenderTargetView* rtv = nullptr;
  ID3D11ShaderResourceView* src = nullptr;
  HRESULT hr = g_dev.dev->CreateTexture2D(&td, nullptr, &tex);
  if (SUCCEEDED(hr)) hr = g_dev.dev->CreateRenderTargetView(tex, nullptr, &rtv);
  if (SUCCEEDED(hr)) hr = g_dev.dev->CreateShaderResourceView(g_last, nullptr, &src);
  if (SUCCEEDED(hr)) {
    blit(src, rtv, {0, 0, float(w), float(h), 0, 1}, ps);
    g_dev.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    src->Release();
  } else {
    report_failure("frame copy", hr);
    if (tex) tex->Release();
    tex = nullptr;
  }
  if (rtv) rtv->Release();
  return tex;
}

constexpr u32 kPreviewW = 640, kPreviewH = 360;
// AGP1, little-endian 16-bit dimensions, then tightly packed RGBA8.
constexpr u8 kPreviewHeader[] = {'A', 'G', 'P', '1', u8(kPreviewW), u8(kPreviewW >> 8), u8(kPreviewH), u8(kPreviewH >> 8)};
constexpr size_t kPreviewBytes = sizeof(kPreviewHeader) + kPreviewW * kPreviewH * 4;

std::filesystem::path preview_path() {
  return std::filesystem::path(cfg().settings_file).parent_path() / "mission-preview.rgba";
}

std::vector<u8> read_mission_preview(const std::filesystem::path& path) {
  std::error_code ec;
  if (std::filesystem::file_size(path, ec) != kPreviewBytes || ec) return {};
  try {
    auto bytes = acfa::read_file_range(path, 0, kPreviewBytes);
    if (std::memcmp(bytes.data(), kPreviewHeader, sizeof(kPreviewHeader)) == 0) return bytes;
  } catch (const std::exception&) {
    // The file can disappear or become shorter between the size check and the read.
  }
  return {};
}

bool create_mission_texture(const u8* pixels = nullptr) {
  D3D11_TEXTURE2D_DESC td{kPreviewW, kPreviewH, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
                         D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
  D3D11_SUBRESOURCE_DATA data{pixels, kPreviewW * 4, 0};
  HRESULT hr = g_dev.dev->CreateTexture2D(&td, pixels ? &data : nullptr, &g_mission);
  if (SUCCEEDED(hr)) hr = g_dev.dev->CreateRenderTargetView(g_mission, nullptr, &g_mission_rtv);
  if (SUCCEEDED(hr)) return true;
  report_failure("mission preview", hr);
  if (g_mission) g_mission->Release();
  g_mission = nullptr;
  return false;
}

void update_mission_preview(ID3D11ShaderResourceView* srv, bool screen) {
  using Clock = std::chrono::steady_clock;
  static Clock::time_point next;
  static bool was_playing = false;
  bool playing = g_gameplay.load(std::memory_order_relaxed);
  if (was_playing && !playing) save_mission_preview();
  was_playing = playing;
  if (!playing || screen) return;
  auto now = Clock::now();
  if (now < next) return;
  next = now + std::chrono::seconds(3);
  if (!g_mission && !create_mission_texture()) return;
  blit(srv, g_mission_rtv, {0, 0, float(kPreviewW), float(kPreviewH), 0, 1}, g_plain_ps);
  g_mission_dirty = true;
}

void open_preview() {
  if (!g_scissor) {
    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.DepthClipEnable = TRUE;
    rs.ScissorEnable = TRUE;
    if (HRESULT hr = g_dev.dev->CreateRasterizerState(&rs, &g_scissor); FAILED(hr)) {
      report_failure("preview scissor", hr);
      return;
    }
  }
  if (auto* tex = g_mission ? g_mission : copy_last(kPreviewW, kPreviewH, g_plain_ps)) {
    if (HRESULT hr = g_dev.dev->CreateShaderResourceView(tex, nullptr, &g_preview); FAILED(hr))
      report_failure("preview view", hr);
    if (!g_mission) tex->Release();
  }
}

}  // namespace

void set_preview_gameplay(bool playing) { g_gameplay.store(playing, std::memory_order_relaxed); }

void load_mission_preview() {
  auto bytes = read_mission_preview(preview_path());
  if (!bytes.empty()) create_mission_texture(bytes.data() + sizeof(kPreviewHeader));
}

void save_mission_preview() {
  if (!g_mission_dirty) return;
  try {
    std::vector<u8> bytes;
    bytes.reserve(kPreviewBytes);
    u32 w, h;
    if (!read_back_texture(g_mission, bytes, w, h)) return;
    bytes.insert(bytes.begin(), std::begin(kPreviewHeader), std::end(kPreviewHeader));
    acfa::write_file(preview_path(), bytes);
    g_mission_dirty = false;
  } catch (const std::exception& e) {
    LOG_I("gpu", "cannot save mission preview: %s", e.what());
  }
}

namespace {

bool g_closing_shown = false;  // presenting thread

void present(bool notice) {
  HRESULT hr = g_dev.swap->Present(0, display::present_flags());
  if (notice && !g_closing_shown && hr == S_OK) {
    g_closing_shown = true;
    LOG_I("ui", "closing notice shown");
  }
  display::after_present(g_dev.swap);
}

// Aspect-correct fit: the frame is scaled to the largest centred rectangle with its own
// aspect ratio; the rest of the window stays black.
void draw_picture(ID3D11ShaderResourceView* srv, u32 w, u32 h, ID3D11PixelShader* ps) {
  const float black[4] = {0, 0, 0, 1};
  g_dev.ctx->ClearRenderTargetView(g_dev.backbuffer_rtv, black);
  if (!srv) return;  // quit before the first picture
  float s = std::min(float(g_dev.width) / float(w), float(g_dev.height) / float(h));
  float vw = std::floor(float(w) * s + 0.5f), vh = std::floor(float(h) * s + 0.5f);
  D3D11_VIEWPORT fit{std::floor((float(g_dev.width) - vw) / 2), std::floor((float(g_dev.height) - vh) / 2), vw, vh, 0, 1};
  blit(srv, g_dev.backbuffer_rtv, fit, ps);
}

}  // namespace

void present_closing_notice() {
  if (!g_dev.swap || g_closing_shown) return;
  ID3D11Texture2D* bb = nullptr;
  g_dev.swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
  if (!bb) return;
  auto* c = g_dev.ctx;
  // FLIP_DISCARD has no persistent front picture. Restore either the composed copy (including
  // settings, preview and guides) or the last game frame with the same grade and letterboxing.
  if (g_have_ui_copy) {
    c->CopyResource(bb, g_ui_copy);
  } else {
    ID3D11ShaderResourceView* srv = nullptr;
    if (g_last) g_dev.dev->CreateShaderResourceView(g_last, nullptr, &srv);
    draw_picture(srv, g_last_w, g_last_h, g_grade_ps ? g_grade_ps : g_plain_ps);
    if (srv) srv->Release();
  }
  c->OMSetRenderTargets(0, nullptr, nullptr);
  bool drawn = ui::render(g_dev.dev, c, bb, g_dev.width, g_dev.height, nullptr, {}, ui::Layers::NoticeOnly);
  bb->Release();
  if (drawn) present(true);
}

void present_texture(ID3D11ShaderResourceView* srv, u32 src_w, u32 src_h, const game::Guides& guides) {
  g_have_ui_copy = false;
  auto* c = g_dev.ctx;
  update_grade();
  auto* ps = g_grade_ps ? g_grade_ps : g_plain_ps;
  bool settings_open = false;
  bool screen = g_dev.swap && ui::screen_up(&settings_open);
  update_mission_preview(srv, screen);
  // Without a mission picture, freeze the previous frame before it can be overwritten or resized.
  static bool preview_attempted = false;
  if (settings_open && (g_mission || g_last) && !preview_attempted) {
    preview_attempted = true;
    open_preview();
  } else if (!settings_open && preview_attempted) {
    preview_attempted = false;
    if (g_preview) g_preview->Release();
    g_preview = nullptr;
  }
  // Keep a copy for captures (same size as the source).
  if (!g_last || g_last_w != src_w || g_last_h != src_h) {
    if (g_last) g_last->Release();
    g_last = nullptr;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = src_w;
    td.Height = src_h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (HRESULT hr = g_dev.dev->CreateTexture2D(&td, nullptr, &g_last); FAILED(hr)) {
      report_failure("presentation copy texture", hr);
      g_last = nullptr;
      return;
    }
    g_last_w = src_w;
    g_last_h = src_h;
  }
  ID3D11RenderTargetView* last_rtv = nullptr;
  if (HRESULT hr = g_dev.dev->CreateRenderTargetView(g_last, nullptr, &last_rtv); FAILED(hr) || !last_rtv) {
    report_failure("presentation render target view", hr);
    g_last->Release();
    g_last = nullptr;
    return;
  }
  blit(srv, last_rtv, {0, 0, float(src_w), float(src_h), 0, 1}, g_plain_ps);
  last_rtv->Release();
  if (g_dev.swap) {
    update_exclusive();
    resize_to_window();
    draw_picture(srv, src_w, src_h, ps);
    bool closing = window_close_requested(), drawn = false;
    if (screen || guides.visible() || closing || game::ac_test_cover() > 0) {
      ID3D11Texture2D* bb = nullptr;
      g_dev.swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb));
      if (bb) {
        c->OMSetRenderTargets(0, nullptr, nullptr);
        ui::GradePreview p;
        drawn = ui::render(g_dev.dev, c, bb, g_dev.width, g_dev.height, g_preview ? &p : nullptr, guides,
                           closing ? ui::Layers::WithNotice : ui::Layers::Normal);
        if (p.w > 2 && p.h > 0) {
          // Both draws map the whole picture to the same viewport. Leave a thin divider.
          D3D11_VIEWPORT vp{float(p.x), float(p.y), float(p.w), float(p.h), 0, 1};
          int mid = p.x + p.w / 2;
          D3D11_RECT left{p.x, p.y, mid, p.y + p.h};
          D3D11_RECT right{mid + 1, p.y, p.x + p.w, p.y + p.h};
          blit(g_preview, g_dev.backbuffer_rtv, vp, g_plain_ps, &left);
          blit(g_preview, g_dev.backbuffer_rtv, vp, ps, &right);
          c->RSSetState(nullptr);
          c->OMSetRenderTargets(0, nullptr, nullptr);
        }
        if (!g_ui_copy || g_ui_w != g_dev.width || g_ui_h != g_dev.height) {
          if (g_ui_copy) g_ui_copy->Release();
          g_ui_copy = nullptr;
          D3D11_TEXTURE2D_DESC td{};
          bb->GetDesc(&td);
          td.BindFlags = 0;
          td.MiscFlags = 0;
          td.Usage = D3D11_USAGE_DEFAULT;
          if (SUCCEEDED(g_dev.dev->CreateTexture2D(&td, nullptr, &g_ui_copy))) g_ui_w = g_dev.width, g_ui_h = g_dev.height;
        }
        if (g_ui_copy) {
          c->CopyResource(g_ui_copy, bb);
          g_have_ui_copy = true;
        }
        bb->Release();
      }
    }
    present(closing && drawn);
  }
}

bool read_back_last_frame(std::vector<u8>& rgba, u32& w, u32& h, bool apply_grade) {
  if (!apply_grade || !g_last || !g_grade_ps) return read_back_texture(g_last, rgba, w, h);
  auto* graded = copy_last(g_last_w, g_last_h, g_grade_ps);
  bool ok = read_back_texture(graded, rgba, w, h);
  if (graded) graded->Release();
  return ok;
}

struct PendingCapture {
  ID3D11Texture2D* staging = nullptr;
  u32 index = 0, w = 0, h = 0;
  bool bgra = false;
};
std::vector<PendingCapture> g_captures;

void begin_capture(u32 index) {
  ID3D11Texture2D* src = g_have_ui_copy ? g_ui_copy : g_last;
  if (!src || g_captures.size() >= 8) return;
  D3D11_TEXTURE2D_DESC td{};
  src->GetDesc(&td);
  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  td.MiscFlags = 0;
  PendingCapture c;
  if (HRESULT hr = g_dev.dev->CreateTexture2D(&td, nullptr, &c.staging); FAILED(hr)) {
    report_failure("capture staging texture", hr);
    return;
  }
  if (src == g_last && g_grade_ps) {
    auto* graded = copy_last(td.Width, td.Height, g_grade_ps);
    if (!graded) {
      c.staging->Release();
      return;
    }
    g_dev.ctx->CopyResource(c.staging, graded);
    graded->Release();
  } else {
    g_dev.ctx->CopyResource(c.staging, src);
  }
  c.index = index;
  c.w = td.Width;
  c.h = td.Height;
  c.bgra = td.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
  g_captures.push_back(c);
}

void poll_captures(const std::function<void(u32 index, std::vector<u8>&& rgba, u32 w, u32 h)>& done) {
  for (auto it = g_captures.begin(); it != g_captures.end();) {
    D3D11_MAPPED_SUBRESOURCE ms{};
    HRESULT hr = g_dev.ctx->Map(it->staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {  // not finished yet: try again next frame
      ++it;
      continue;
    }
    if (SUCCEEDED(hr)) {
      std::vector<u8> rgba(size_t(it->w) * it->h * 4);
      for (u32 y = 0; y < it->h; ++y)
        std::memcpy(&rgba[size_t(y) * it->w * 4], static_cast<u8*>(ms.pData) + size_t(y) * ms.RowPitch, size_t(it->w) * 4);
      g_dev.ctx->Unmap(it->staging, 0);
      if (it->bgra)
        for (size_t i = 0; i < rgba.size(); i += 4) {
          std::swap(rgba[i], rgba[i + 2]);
          rgba[i + 3] = 0xff;
        }
      done(it->index, std::move(rgba), it->w, it->h);
    } else {
      report_failure("capture readback", hr);
    }
    it->staging->Release();
    it = g_captures.erase(it);
  }
}

float half_to_float(u16 h) {
  u32 s = u32(h >> 15) << 31, e = (h >> 10) & 31, mnt = h & 1023, f;
  if (!e) {
    if (!mnt) f = s;
    else {
      e = 113;
      while (!(mnt & 1024)) {
        mnt <<= 1;
        --e;
      }
      f = s | (e << 23) | ((mnt & 1023) << 13);
    }
  } else if (e == 31) {
    f = s | 0x7f800000u | (mnt << 13);
  } else {
    f = s | ((e + 112) << 23) | (mnt << 13);
  }
  return std::bit_cast<float>(f);
}

bool read_back_texture(ID3D11Texture2D* tex, std::vector<u8>& rgba, u32& w, u32& h) {
  if (!tex) return false;
  D3D11_TEXTURE2D_DESC td{};
  tex->GetDesc(&td);
  if (td.SampleDesc.Count != 1 || td.ArraySize != 1) return false;
  td.MipLevels = 1;
  td.MiscFlags = 0;
  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  ID3D11Texture2D* st = nullptr;
  if (FAILED(g_dev.dev->CreateTexture2D(&td, nullptr, &st))) return false;
  g_dev.ctx->CopySubresourceRegion(st, 0, 0, 0, 0, tex, 0, nullptr);
  D3D11_MAPPED_SUBRESOURCE ms{};
  if (FAILED(g_dev.ctx->Map(st, 0, D3D11_MAP_READ, 0, &ms))) {
    st->Release();
    return false;
  }
  w = td.Width;
  h = td.Height;
  rgba.resize(size_t(w) * h * 4);
  auto unorm = [](float f) -> u8 { return f > 0 ? u8(std::min(f, 1.0f) * 255.0f + 0.5f) : 0; };
  for (u32 y = 0; y < h; ++y) {
    const u8* row = static_cast<const u8*>(ms.pData) + size_t(y) * ms.RowPitch;
    u8* out = &rgba[size_t(y) * w * 4];
    if (td.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
      for (u32 i = 0; i < w * 4; ++i) out[i] = unorm(half_to_float(acfa::rd_le16(row + i * 2)));
    } else if (td.Format == DXGI_FORMAT_R32G32B32A32_FLOAT) {
      for (u32 i = 0; i < w * 4; ++i) out[i] = unorm(std::bit_cast<float>(acfa::rd_le32(row + i * 4)));
    } else if (td.Format == DXGI_FORMAT_R32_FLOAT) {
      for (u32 x = 0; x < w; ++x) {
        out[4 * x] = unorm(std::bit_cast<float>(acfa::rd_le32(row + x * 4)));
        out[4 * x + 1] = out[4 * x + 2] = 0;
        out[4 * x + 3] = 255;
      }
    } else {
      std::memcpy(out, row, w * 4);
    }
  }
  g_dev.ctx->Unmap(st, 0);
  st->Release();
  return true;
}

}  // namespace rt::gpu
