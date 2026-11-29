/**
 * @file src/pointer_state.h
 * @brief Whether the captured display currently shows a pointer, and where it is.
 *
 * Capture backends report it from what the compositor hands the display (Linux: the
 * cursor plane has a framebuffer; Windows: DXGI's pointer-visible flag). An app that
 * takes over the pointer hides it; its menus and the desktop show it. Phase Desk clients
 * that ask for it are told about changes (stream.cpp).
 *
 * A hidden pointer alone doesn't mean an app has taken it over: desktops also hide or
 * redraw it while typing, over panels and in tooltips. The platform also reports whether
 * the active window is fullscreen (active_window.h); an app has taken the pointer over
 * only when it is hidden and the active window is fullscreen, or when the desktop doesn't
 * say which window is active.
 */
#pragma once

#include <optional>

namespace pointer_state {
  /**
   * @brief Where the pointer is on the captured display, in its pixels.
   */
  struct position_t {
    int x;
    int y;
    int width;   ///< The captured display's size the position refers to.
    int height;
  };

  /**
   * @brief Record what the captured display shows now.
   */
  void report_visible(bool visible);

  /**
   * @brief Record where the pointer is now.
   */
  void report_position(const position_t &position);

  /**
   * @brief Latest visibility report; empty before any capture reported one.
   */
  std::optional<bool> visible();

  /**
   * @brief Latest position report; empty before any capture reported one.
   */
  std::optional<position_t> position();

  /**
   * @brief Record whether the active window is fullscreen; empty when the desktop doesn't say.
   */
  void report_fullscreen_window(std::optional<bool> fullscreen);

  /**
   * @brief Latest fullscreen report; empty when the desktop doesn't say.
   */
  std::optional<bool> fullscreen_window();

  /**
   * @brief Whether an app has taken the pointer over; empty before any capture reported
   * the pointer. True when the pointer is hidden and the active window is fullscreen or
   * not known.
   */
  std::optional<bool> app_has_pointer();
}  // namespace pointer_state
