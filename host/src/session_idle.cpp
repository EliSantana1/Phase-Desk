/**
 * @file src/session_idle.cpp
 * @brief When a client last sent input, for the idle timeout (pd_session_idle_timeout).
 */
#include "session_idle.h"

#include <atomic>
#include <chrono>

namespace session_idle {
  namespace {
    using clock = std::chrono::steady_clock;

    std::atomic<clock::rep> last_activity {clock::now().time_since_epoch().count()};
  }  // namespace

  void touch() {
    last_activity.store(clock::now().time_since_epoch().count(), std::memory_order_relaxed);
  }

  long long seconds_since_activity() {
    const clock::time_point last {clock::duration {last_activity.load(std::memory_order_relaxed)}};
    return std::chrono::duration_cast<std::chrono::seconds>(clock::now() - last).count();
  }
}  // namespace session_idle
