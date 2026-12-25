#include "runtime/linux/x11_guard.h"

#include <dlfcn.h>

#include <atomic>

#include "runtime/log.h"

// Xlib's headers last: they define None, Bool, Status and Success as macros.
#if __has_include(<X11/Xlib.h>)
#include <X11/Xlib.h>

namespace rt::x11 {
namespace {

std::atomic<unsigned long> g_window{0};
std::atomic<bool> g_gone{false};
std::atomic<unsigned> g_logged{0};

int on_error(Display*, XErrorEvent* e) {
  const bool ours = e->resourceid == g_window.load() && (e->error_code == BadWindow || e->error_code == BadDrawable);
  if (ours && !g_gone.exchange(true)) {
    LOG_W("window", "X11: the game's window no longer exists (error %d on request %d.%d)", int(e->error_code), int(e->request_code),
          int(e->minor_code));
  } else if (!ours && g_logged.fetch_add(1) < 20) {  // a repeating error must not fill the log
    LOG_W("window", "X11 error %d on request %d.%d (resource 0x%lx) ignored", int(e->error_code), int(e->request_code),
          int(e->minor_code), e->resourceid);
  }
  return 0;
}

}  // namespace

void guard(unsigned long window) {
  // SDL loads libX11 itself, privately: the handle of that copy, not a second one.
  void* lib = dlopen("libX11.so.6", RTLD_NOW | RTLD_NOLOAD);
  if (!lib) return;
  using Handler = int (*)(Display*, XErrorEvent*);
  auto set = reinterpret_cast<Handler (*)(Handler)>(dlsym(lib, "XSetErrorHandler"));
  if (!set) return;
  g_window = window;
  set(on_error);
  LOG_I("window", "X11 errors are logged instead of ending the process (window 0x%lx)", window);
}

bool window_gone() { return g_gone.load(std::memory_order_relaxed); }

}  // namespace rt::x11

#else  // built without Xlib's headers: no guard

namespace rt::x11 {
void guard(unsigned long) {}
bool window_gone() { return false; }
}  // namespace rt::x11

#endif
