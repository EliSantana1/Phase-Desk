/**
 * @file src/platform/linux/active_window.cpp
 * @brief Linux: whether the active window is fullscreen, from the desktop's window list.
 */
#include "src/active_window.h"

#include "display_power.h"
#include "src/logging.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>

using namespace std::literals;

namespace active_window {
  void platform_watch(std::stop_token stop, const std::function<void(std::optional<bool>)> &report) {
    std::mutex wait_mutex;
    std::condition_variable_any wake;
    auto retry_delay = 1s;
    while (!stop.stop_requested()) {
      const auto started = std::chrono::steady_clock::now();
      const auto result = platf::display_power::observe_active_fullscreen(
        [&](bool fullscreen) {
          report(fullscreen);
        },
        [&] {
          return !stop.stop_requested();
        }
      );
      report(std::nullopt);
      if (stop.stop_requested()) {
        return;
      }
      if (result == platf::display_power::window_watch_e::unsupported) {
        BOOST_LOG(info) << "This desktop doesn't publish its active window; the pointer alone decides the mouse mode"sv;
        return;
      }
      if (std::chrono::steady_clock::now() - started > 60s) {
        retry_delay = 1s;
      }
      BOOST_LOG(debug) << "Active window watch ended; retrying"sv;
      std::unique_lock lock {wait_mutex};
      wake.wait_for(lock, stop, retry_delay, [] {
        return false;
      });
      retry_delay = std::min<std::chrono::seconds>(retry_delay * 2, 30s);
    }
  }
}  // namespace active_window
