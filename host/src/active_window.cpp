/**
 * @file src/active_window.cpp
 * @brief The shared watch of whether the active window is fullscreen.
 */
#include "active_window.h"

#include "logging.h"
#include "pointer_state.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>

using namespace std::literals;

namespace active_window {
  namespace {
    // Only the newest watch reports, so one that is still stopping can't overwrite it.
    std::atomic<std::uint64_t> current_generation {0};
    std::mutex report_mutex;

    void run(std::stop_token stop, std::uint64_t generation) {
      std::optional<bool> logged;
      const auto report = [&](std::optional<bool> fullscreen) {
        std::lock_guard lock {report_mutex};
        if (current_generation.load() != generation) {
          return;
        }
        pointer_state::report_fullscreen_window(fullscreen);
        if (fullscreen && fullscreen != logged) {
          BOOST_LOG(info) << "Active window fullscreen: "sv << (*fullscreen ? "yes"sv : "no"sv);
        }
        logged = fullscreen;
      };
      platform_watch(stop, report);
      report(std::nullopt);
    }

    struct watch_t {
      std::uint64_t generation {++current_generation};
      std::jthread worker {run, generation};
    };

    std::mutex watch_mutex;
    std::weak_ptr<watch_t> shared_watch;
  }  // namespace

  std::shared_ptr<void> watch_fullscreen() {
    std::lock_guard lock {watch_mutex};
    auto watch = shared_watch.lock();
    if (!watch) {
      watch = std::make_shared<watch_t>();
      shared_watch = watch;
    }
    return watch;
  }
}  // namespace active_window
