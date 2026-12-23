/**
 * @file src/platform/linux/virtual_display_driver_status.h
 * @brief Why the virtual display driver (vibeshine_drm) isn't running, for people to read.
 *
 * The driver is a kernel module built for each kernel on the computer. A system update that
 * brings a kernel this Phase Desk Host can't build it for leaves the host without virtual
 * displays after the next restart. Clients and the web console say so instead of only hiding
 * Virtual Display. Passive: reads /sys and the module directories, never loads or builds.
 */
#pragma once

#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/utsname.h>

namespace platf::linux_virtual_display_driver {
  struct status_t {
    /// "" while the driver is loaded; "linux-driver-not-built" when there is no module for the
    /// running kernel; "linux-driver-not-loaded" when there is one and it isn't loaded.
    std::string reason;
    std::string kernel;  ///< The running kernel's release, e.g. "7.4.0-2-cachyos".
  };

  inline status_t probe() {
    status_t result;
    struct utsname names {};
    if (uname(&names) == 0) {
      result.kernel = names.release;
    }
    std::error_code error;
    if (std::filesystem::exists("/sys/module/vibeshine_drm", error)) {
      return result;
    }
    bool built = false;
    if (!result.kernel.empty()) {
      // DKMS installs to updates/dkms, the direct build to updates/vibeshine.
      const auto updates = std::filesystem::path {"/usr/lib/modules"} / result.kernel / "updates";
      for (std::filesystem::recursive_directory_iterator it {updates, std::filesystem::directory_options::skip_permission_denied, error}, end;
           !error && it != end; it.increment(error)) {
        if (it->path().filename().string().starts_with("vibeshine_drm.ko")) {
          built = true;
          break;
        }
      }
    }
    result.reason = built ? "linux-driver-not-loaded" : "linux-driver-not-built";
    return result;
  }

  /// probe(), at most every 30 seconds: /serverinfo asks on every poll of every client.
  inline status_t status() {
    static std::mutex mutex;
    static status_t cached;
    static std::chrono::steady_clock::time_point checked;
    static bool valid = false;
    std::lock_guard lock {mutex};
    const auto now = std::chrono::steady_clock::now();
    if (!valid || now - checked > std::chrono::seconds(30)) {
      cached = probe();
      checked = now;
      valid = true;
    }
    return cached;
  }
}  // namespace platf::linux_virtual_display_driver
