/**
 * @file src/active_window_unsupported.cpp
 * @brief Platforms whose desktop doesn't say which window is active: the pointer alone decides.
 */
#include "active_window.h"

namespace active_window {
  void platform_watch(std::stop_token, const std::function<void(std::optional<bool>)> &) {}
}  // namespace active_window
