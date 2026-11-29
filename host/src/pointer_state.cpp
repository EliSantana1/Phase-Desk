/**
 * @file src/pointer_state.cpp
 * @brief Whether the captured display currently shows a pointer, and where it is.
 */
#include "pointer_state.h"

#include <atomic>
#include <mutex>

namespace pointer_state {
  namespace {
    // -1: nothing reported yet, 0: no pointer shown, 1: pointer shown.
    std::atomic<int> state {-1};
    // -1: the desktop doesn't say, 0: not fullscreen, 1: fullscreen.
    std::atomic<int> fullscreen_state {-1};

    std::mutex position_mutex;
    std::optional<position_t> last_position;
  }  // namespace

  void report_visible(bool visible) {
    state.store(visible ? 1 : 0, std::memory_order_relaxed);
  }

  void report_position(const position_t &position) {
    std::lock_guard lock {position_mutex};
    last_position = position;
  }

  std::optional<bool> visible() {
    const int value = state.load(std::memory_order_relaxed);
    if (value < 0) {
      return std::nullopt;
    }
    return value == 1;
  }

  std::optional<position_t> position() {
    std::lock_guard lock {position_mutex};
    return last_position;
  }

  void report_fullscreen_window(std::optional<bool> fullscreen) {
    fullscreen_state.store(fullscreen ? (*fullscreen ? 1 : 0) : -1, std::memory_order_relaxed);
  }

  std::optional<bool> fullscreen_window() {
    const int value = fullscreen_state.load(std::memory_order_relaxed);
    if (value < 0) {
      return std::nullopt;
    }
    return value == 1;
  }

  std::optional<bool> app_has_pointer() {
    const auto shown = visible();
    if (!shown) {
      return std::nullopt;
    }
    return !*shown && fullscreen_window().value_or(true);
  }
}  // namespace pointer_state
