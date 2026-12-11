/** Passive observations of live managed KMS capture, never encoder probes. */
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace platf::linux_capture_status {
  inline std::atomic<unsigned> managed_event_captures {0};

  class managed_capture_scope {
  public:
    managed_capture_scope() noexcept {
      managed_event_captures.fetch_add(1, std::memory_order_relaxed);
    }
    ~managed_capture_scope() {
      managed_event_captures.fetch_sub(1, std::memory_order_relaxed);
    }
    managed_capture_scope(const managed_capture_scope &) = delete;
    managed_capture_scope &operator=(const managed_capture_scope &) = delete;
  };

  inline bool managed_event_capture_active() noexcept {
    return managed_event_captures.load(std::memory_order_relaxed) != 0;
  }

  // A managed virtual display's frame could not go to the encoder's GPU directly and was copied
  // by the CPU (several ms a frame at high resolutions). On NVIDIA with KDE this means KDE's
  // compositor isn't using Phase Desk's GPU bridge, usually right after a KDE update.
  inline std::atomic<std::int64_t> virtual_display_cpu_copy_ns {0};

  inline void note_virtual_display_cpu_copy() noexcept {
    virtual_display_cpu_copy_ns.store(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
      std::memory_order_relaxed);
  }

  // Seen during the last two minutes (a stream on the slow path right now, or one just ended).
  inline bool virtual_display_cpu_copy_recent() noexcept {
    const auto last = virtual_display_cpu_copy_ns.load(std::memory_order_relaxed);
    if (last == 0) return false;
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return now - last < std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::minutes(2)).count();
  }
}
