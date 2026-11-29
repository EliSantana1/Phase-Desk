/**
 * @file src/session_idle.h
 * @brief When a client last sent input, for the idle timeout (pd_session_idle_timeout).
 */
#pragma once

namespace session_idle {
  /**
   * @brief A client sent input, or a session started: the idle time starts again.
   */
  void touch();

  /**
   * @brief Seconds since the last touch().
   */
  long long seconds_since_activity();
}  // namespace session_idle
