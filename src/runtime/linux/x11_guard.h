// X11 protocol errors (Linux, SDL's x11 video driver). Xlib answers one with exit(), and exit()
// runs the static destructors under the game's running threads, which then crash: a window
// destroyed from outside (XDestroyWindow by another program) ended the game that way, as a
// BadWindow from the next request that named it. With the guard an error is logged and the game
// goes on; one that says the game's own window is gone is reported by window_gone(), so the main
// loop can end the run in order.
#pragma once

namespace rt::x11 {

// After the window exists: errors are logged from here on. `window` is its X11 id. Does nothing
// when the process has no libX11 loaded (Wayland).
void guard(unsigned long window);
// An error named the guarded window as no longer existing.
bool window_gone();

}  // namespace rt::x11
