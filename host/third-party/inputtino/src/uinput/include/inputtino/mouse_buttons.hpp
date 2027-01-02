#pragma once

#include <cstdint>

namespace inputtino {

/**
 * Which of the two virtual mice holds which mouse buttons.
 *
 * A mouse is two uinput devices here, a relative and an absolute one, and a press goes to
 * whichever moved last. Its release has to go to the same device, whatever moved in between:
 * a button released on the other device stays held on the first one for good, and a desktop
 * then ignores that button from every device.
 */
struct MouseButtonsHeld {
  std::uint8_t rel = 0; ///< one bit per button held on the relative device
  std::uint8_t abs = 0; ///< one bit per button held on the absolute device

  struct Where {
    bool rel;
    bool abs;
  };

  /// A press of `button` was written to the absolute (true) or to the relative (false) device.
  constexpr void pressed(unsigned button, bool on_abs) {
    (on_abs ? abs : rel) |= bit(button);
  }

  /// The devices that hold `button` and now get its release. The button is forgotten.
  constexpr Where released(unsigned button) {
    const Where where {(rel & bit(button)) != 0, (abs & bit(button)) != 0};
    rel &= static_cast<std::uint8_t>(~bit(button));
    abs &= static_cast<std::uint8_t>(~bit(button));
    return where;
  }

  static constexpr std::uint8_t bit(unsigned button) {
    return static_cast<std::uint8_t>(1u << (button & 7u));
  }
};

} // namespace inputtino
