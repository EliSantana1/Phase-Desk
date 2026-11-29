/**
 * @file src/active_window.h
 * @brief Whether the active window on the host's desktop is fullscreen.
 *
 * Read, without changing anything, from what the desktop already publishes: on Windows the
 * Shell's fullscreen state; on KDE Plasma and wlroots desktops (Sway, Hyprland and others)
 * the window list they publish for taskbars and docks. Desktops that publish neither leave
 * it unknown. Reported into pointer_state, which uses it to tell an app taking the pointer
 * over from a pointer the desktop merely hid.
 */
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <stop_token>

namespace active_window {
  /**
   * @brief Watch the active window while the result is held.
   *
   * One watch is shared by all holders; it stops, and the report returns to unknown, when
   * the last holder lets go.
   */
  std::shared_ptr<void> watch_fullscreen();

  /**
   * @brief Platform part: report every change until stop is requested, or return early
   * when this desktop doesn't say. Runs on the watch's own thread.
   */
  void platform_watch(std::stop_token stop, const std::function<void(std::optional<bool>)> &report);
}  // namespace active_window
