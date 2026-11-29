/**
 * @file src/platform/linux/vaapi_speed.h
 * @brief Choice of a VA-API encoder's speed level.
 */
#pragma once

// standard includes
#include <cstdint>
#include <cstring>
#include <optional>

namespace va {
  /**
   * Speed level to encode with, given what a driver reports.
   *
   * VA-API numbers an encoder's levels from 1, the best quality, up to the
   * last one, the fastest, and a driver reports how many it has. Intel's
   * drivers follow that numbering. The time a frame may take is set by the
   * frame rate and every millisecond of it is latency, so the fastest level is
   * used: on a Meteor Lake laptop it encoded a 2304x1536 HEVC frame in 4.2 ms
   * instead of 5.9 ms, for 0.04 dB of PSNR at 54 Mbit/s and 0.18 dB at
   * 20 Mbit/s.
   *
   * Other drivers give these numbers meanings of their own (Mesa packs several
   * switches into them) and keep their default.
   *
   * @param vendor The driver's vendor string, or null.
   * @param quality_levels The driver's VAConfigAttribEncQualityRange value.
   * @return The level to request, or empty to keep the driver's default.
   */
  inline std::optional<int> fastest_speed_level(const char *vendor, std::uint32_t quality_levels) {
    constexpr std::uint32_t not_supported = 0x80000000;  // VA_ATTRIB_NOT_SUPPORTED
    constexpr std::uint32_t most_levels_a_driver_has = 64;

    if (!vendor || !std::strstr(vendor, "Intel")) {
      return std::nullopt;
    }
    // One level, or none reported, leaves nothing to choose.
    if (quality_levels == not_supported || quality_levels < 2 || quality_levels > most_levels_a_driver_has) {
      return std::nullopt;
    }
    return static_cast<int>(quality_levels);
  }
}  // namespace va
