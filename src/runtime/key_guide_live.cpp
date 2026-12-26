#include "runtime/key_guide.h"

#include "runtime/gamepads.h"
#include "runtime/input.h"

namespace rt::keyguide {

Source current_source() {
  Source source;
  source.device = last_device();
  if (source.device) {
    if (!pads::guide_layout(source)) return source;
  } else {
    source.mouse = input_isolated() ? Mouse::Off : input_mouse_captured() ? Mouse::Captured : Mouse::Free;
  }
  source.layout = bindings::menu_layout(source.device != 0);
  return source;
}

}  // namespace rt::keyguide
