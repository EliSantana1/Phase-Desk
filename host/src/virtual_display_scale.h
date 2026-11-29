/**
 * @file src/virtual_display_scale.h
 * @brief Cross-platform virtual-display scaling policy.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace virtual_display_scale {
  inline constexpr std::array<std::uint32_t, 12> supported_percentages {
    100,
    125,
    150,
    175,
    200,
    225,
    250,
    300,
    350,
    400,
    450,
    500
  };

  /** Resolve -1 to a resolution-based recommendation and preserve other values. */
  inline std::uint32_t effective_percent(
    const int configured_percent,
    const std::uint32_t width,
    const std::uint32_t height
  ) {
    if (configured_percent >= 0) {
      return static_cast<std::uint32_t>(configured_percent);
    }

    // Keep roughly 864 logical pixels on the short edge, then choose a scale
    // exposed by both Windows and the web UI.
    const auto short_edge = (std::min) (width, height);
    const auto ideal_percent = static_cast<double>(short_edge) * 100.0 / 864.0;
    auto closest = supported_percentages.front();
    auto closest_distance = std::abs(static_cast<double>(closest) - ideal_percent);
    for (const auto candidate : supported_percentages) {
      const auto distance = std::abs(static_cast<double>(candidate) - ideal_percent);
      if (distance < closest_distance) {
        closest = candidate;
        closest_distance = distance;
      }
    }
    return closest;
  }

  /**
   * The scale setting that applies to one session's virtual display: the client's request for
   * that session when it made one, otherwise the host-wide setting.
   */
  inline int for_session(const std::optional<int> &requested_percent, const int host_configured_percent) {
    return requested_percent.value_or(host_configured_percent);
  }

  /**
   * What a host that keeps one display identity per client remembers about that display's scale.
   * The operating system keeps the scale with the display, so a session's request would otherwise
   * stay in force for every later session on it.
   */
  struct display_memory_t {
    /// Scale the client asked for this display; unset when the host-wide setting applies.
    std::optional<int> requested_percent;
    /// The display's scale before a client's request first changed it.
    std::optional<std::uint32_t> percent_before_request;

    bool empty() const {
      return !requested_percent && !percent_before_request;
    }
  };

  /**
   * The scale setting for creating a display: the client's request when it made one. Otherwise
   * the host-wide setting, where "keep the existing choice" (0) means the choice from before an
   * earlier session's request, so that request ends with its session.
   */
  inline int setting_for_display(const display_memory_t &memory, const int host_configured_percent) {
    if (memory.requested_percent) {
      return *memory.requested_percent;
    }
    if (host_configured_percent == 0 && memory.percent_before_request) {
      return static_cast<int>(*memory.percent_before_request);
    }
    return host_configured_percent;
  }

  /** Update the memory after a scale was applied; `previous_percent` is what the display had. */
  inline void note_applied(display_memory_t &memory, const std::uint32_t previous_percent) {
    if (memory.requested_percent) {
      if (!memory.percent_before_request && previous_percent > 0) {
        memory.percent_before_request = previous_percent;
      }
      return;
    }
    // Applied without a request: the earlier scale is back, or the host-wide one is in force.
    memory.percent_before_request.reset();
  }

  /** A client request (displayScale) the host can apply: one of the supported percentages. */
  inline bool supported_request(const std::int64_t requested_percent) {
    return std::ranges::find(supported_percentages, requested_percent) != supported_percentages.end();
  }

  inline bool supported_config_value(const int configured_percent) {
    return configured_percent == -1 || configured_percent == 0 ||
           std::ranges::find(supported_percentages, configured_percent) != supported_percentages.end();
  }

  /**
   * Resolve a compositor scale factor. A retained value is used only for the
   * preserve setting; callers decide whether the active compositor value or a
   * retained value is the better representation of the user's current choice.
   */
  inline double effective_factor(
    const int configured_percent,
    const std::uint32_t width,
    const std::uint32_t height,
    const double current_factor,
    const std::optional<double> retained_factor = std::nullopt
  ) {
    if (configured_percent == 0) {
      return retained_factor.value_or(current_factor);
    }
    return static_cast<double>(effective_percent(configured_percent, width, height)) / 100.0;
  }
}  // namespace virtual_display_scale
