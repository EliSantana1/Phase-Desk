#ifdef NDEBUG
  #undef NDEBUG
#endif

// Linux virtual mice: a button is released on the device that pressed it, whichever device
// moved since. This is the record inputtino's Mouse::press() and Mouse::release() keep
// (third-party/inputtino/src/uinput/mouse.cpp). No device is created here.
//
// The fault this guards against: the app switches between captured (relative) and remote
// desktop (absolute) mouse mode while a button is down. The press went to one device and the
// release to the other, the first device kept the button held, and the desktop ignored that
// button from then on.
#include "../../third-party/inputtino/src/uinput/include/inputtino/mouse_buttons.hpp"

#include <cassert>
#include <iostream>

int main() {
  using inputtino::MouseButtonsHeld;
  enum { LEFT, MIDDLE, RIGHT, SIDE, EXTRA };
  const bool on_rel = false;
  const bool on_abs = true;

  {
    // Pressed while a game has the pointer, released after the game gave it back.
    MouseButtonsHeld held;
    held.pressed(LEFT, on_rel);
    const auto where = held.released(LEFT);
    assert(where.rel && !where.abs);
    assert(held.rel == 0 && held.abs == 0);
  }
  {
    // Pressed on the desktop, released after a game took the pointer.
    MouseButtonsHeld held;
    held.pressed(LEFT, on_abs);
    const auto where = held.released(LEFT);
    assert(!where.rel && where.abs);
    assert(held.rel == 0 && held.abs == 0);
  }
  {
    // A release of a button nobody holds names no device, and stays that way.
    MouseButtonsHeld held;
    auto where = held.released(RIGHT);
    assert(!where.rel && !where.abs);
    held.pressed(RIGHT, on_abs);
    held.released(RIGHT);
    where = held.released(RIGHT);
    assert(!where.rel && !where.abs);
  }
  {
    // Buttons are kept apart: each one goes back to its own device.
    MouseButtonsHeld held;
    held.pressed(LEFT, on_rel);
    held.pressed(RIGHT, on_abs);
    held.pressed(EXTRA, on_rel);
    auto where = held.released(RIGHT);
    assert(!where.rel && where.abs);
    where = held.released(LEFT);
    assert(where.rel && !where.abs);
    where = held.released(EXTRA);
    assert(where.rel && !where.abs);
    assert(held.rel == 0 && held.abs == 0);
  }
  {
    // Held on both devices (cannot happen through the host, which ignores a second press):
    // the release still frees both.
    MouseButtonsHeld held;
    held.pressed(MIDDLE, on_rel);
    held.pressed(MIDDLE, on_abs);
    const auto where = held.released(MIDDLE);
    assert(where.rel && where.abs);
    assert(held.rel == 0 && held.abs == 0);
  }

  std::cout << "mouse button release: ok\n";
  return 0;
}
