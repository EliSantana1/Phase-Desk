/**
 * @file src/update.h
 * @brief Declarations for update checking and notification.
 */
#pragma once

// standard includes
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace update {
  /// How soon a failed check is tried again, and how often periodic() runs.
  inline constexpr std::chrono::seconds retry_interval {300};

  struct asset_info_t {
    std::string name;  ///< Asset filename
    std::string download_url;  ///< Direct download URL
    std::string sha256;  ///< SHA256 hash of the asset
    std::int64_t size;  ///< Size in bytes
    std::string content_type;  ///< MIME type
  };

  struct release_info_t {
    std::string version;  ///< Version tag (e.g., "v1.2.3")
    std::string url;  ///< Release page URL
    std::string name;  ///< Release name/title
    std::string body;  ///< Release body/changelog
    std::string published_at;  ///< Publish date
    bool is_prerelease {false};  ///< Whether this is a prerelease
    std::vector<asset_info_t> assets;  ///< Available binary assets
  };

  struct state_t {
    std::mutex notification_mutex;
    std::vector<std::string> notified_versions;  ///< Persisted notification identities
    std::string last_notified_version;  ///< Version string last notified to user
    std::string last_notified_url;  ///< Release page URL last notified to user
    bool last_notified_is_prerelease {false};  ///< Whether last notification was for a prerelease
    release_info_t latest_release;  ///< Latest stable release info
    release_info_t latest_prerelease;  ///< Latest prerelease info (if enabled)
    std::chrono::steady_clock::time_point last_check_time;  ///< Last time we checked
    std::atomic<bool> check_in_progress {false};  ///< True while a check is running
    std::atomic<bool> last_check_ok {false};  ///< False until a check succeeds; failed checks retry sooner
  };

  extern state_t state;

  /**
   * @brief Trigger an asynchronous update check.
   * Initiates a check for updates if not already running. If force is true, bypasses interval throttling.
   * @param force If true, forces the check regardless of throttling.
   */
  void trigger_check(bool force);

  /**
   * @brief Handle stream start event for update notification.
   * Called when a stream transitions from 0 to 1 clients to schedule a delayed update notification.
   */
  void on_stream_started();

  /**
   * @brief Periodic tick to evaluate update check timing.
   * Called from a task pool or timer to determine if the next update check is due.
   */
  void periodic();

  // Fetch validated metadata for a strictly shaped immutable nightly tag.
  bool download_nightly_metadata(const std::string &tag, std::string &out_json);

  /**
   * @brief Download GitHub release data for a repository.
   * Fetches release data in JSON format for the specified repository.
   * @param owner The GitHub repository owner.
   * @param repo The GitHub repository name.
   * @param out_json Output parameter for the fetched JSON data.
   * @return true on success, false otherwise.
   */
  bool download_github_release_data(const std::string &owner, const std::string &repo, std::string &out_json);

  /**
   * @brief Open the last-notified release page.
   * Callback used by tray notifications to open the release page last notified to the user.
   */
  void open_last_notified_release_page();

  // ---- Phase Desk Host updates itself ---------------------------------------------------
  // From the web console, the tray, or a paired Phase Desk client allowed to change host
  // settings. Windows: downloads Phase-Desk-Setup-<version>.exe from the release, checks its
  // SHA-256 against GitHub's digest and runs it ("/S /UPDATE=host"). Linux (Arch package):
  // starts phase-desk-host-update.service, which does the same with the package, as root.

  /// The newest stable release that is newer than this host, without "v"; "" when there is
  /// none (or no check has finished yet).
  std::string available_version();

  /// Whether this host was installed in a way that lets it update itself.
  bool can_self_update();

  /// "" (nothing running), "downloading", "installing", or "failed: <reason for the user>".
  std::string install_state();

  /// Starts installing `version`, which must be available_version(). False, with a reason
  /// for the user, when it can't start.
  bool start_install(const std::string &version, std::string &reason);

  /// Removes installers an earlier update downloaded (Windows; called periodically).
  void cleanup_downloads();
}  // namespace update
