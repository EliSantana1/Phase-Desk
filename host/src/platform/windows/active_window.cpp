/**
 * @file src/platform/windows/active_window.cpp
 * @brief Windows: whether the active window is fullscreen, from the Shell's fullscreen state
 * and the foreground window's geometry (fullscreen_detector).
 */
#include "src/active_window.h"

#include "foreground_app.h"
#include "fullscreen_detector.h"

#include <chrono>
#include <condition_variable>
#include <mutex>

#include <winsock2.h>
#include <windows.h>

using namespace std::literals;

namespace active_window {
  void platform_watch(std::stop_token stop, const std::function<void(std::optional<bool>)> &report) {
    std::mutex wait_mutex;
    std::condition_variable_any wake;
    std::optional<bool> last;
    bool first = true;
    while (!stop.stop_requested()) {
      std::optional<bool> fullscreen;
      if (const HWND foreground = GetForegroundWindow()) {
        MONITORINFO monitor {.cbSize = sizeof(MONITORINFO)};
        if (GetMonitorInfoW(MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST), &monitor)) {
          const auto sample = platf::foreground_app::snapshot(monitor.rcMonitor);
          const auto detection = platf::fullscreen_detector::detect(sample, monitor.rcMonitor);
          if (detection.verdict != platf::fullscreen_detector::verdict_e::unknown) {
            fullscreen = detection.verdict == platf::fullscreen_detector::verdict_e::fullscreen;
          }
        }
      }
      if (first || fullscreen != last) {
        report(fullscreen);
        last = fullscreen;
        first = false;
      }
      std::unique_lock lock {wait_mutex};
      wake.wait_for(lock, stop, 250ms, [] {
        return false;
      });
    }
  }
}  // namespace active_window
