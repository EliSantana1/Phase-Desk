/**
 * @file src/update.cpp
 * @brief Definitions for update checking, notification, and command execution.
 */

#include "update.h"

// standard includes
#include <algorithm>
#include <cstdio>
#include <future>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <variant>

#include <openssl/evp.h>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "config.h"
#include "httpcommon.h"
#include "logging.h"
#include "nvhttp.h"  // for save_state persistence hooks
#include "platform/common.h"
#include "process.h"
#include "rtsp.h"  // for session_count
#include "system_tray.h"
#include "utility.h"
#include "version_compare.h"
#include "update_release.h"
#include <mutex>

#ifdef _WIN32
  #include <winsock2.h>
  #include <windows.h>
#endif

using namespace std::literals;

namespace update {
  state_t state;

  static size_t write_to_string(void *contents, size_t size, size_t nmemb, void *userp) {
    size_t total = size * nmemb;
    auto *out = static_cast<std::string *>(userp);
    out->append(static_cast<char *>(contents), total);
    return total;
  }

  static bool download_json(const std::string &url, std::string &out_json) {
    out_json.clear();
    CURL *curl = curl_easy_init();
    if (!curl) {
      BOOST_LOG(error) << "CURL init failed for GitHub API"sv;
      return false;
    }
    struct curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, "Accept: application/vnd.github+json");
    headers = curl_slist_append(headers, "X-GitHub-Api-Version: 2022-11-28");
    headers = curl_slist_append(headers, "User-Agent: Sunshine-Updater/1.0");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    bool tls_configured = http::configure_curl_tls(curl);
    if (!tls_configured) {
      BOOST_LOG(warning) << "GitHub release check is using libcurl defaults for TLS";
    }
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_to_string);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out_json);
    char errbuf[CURL_ERROR_SIZE] = {0};
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
    CURLcode res = curl_easy_perform(curl);
    // Phase Desk: no answer from GitHub is no fault of this host: a warning, and the next check tries again.
    if (res != CURLE_OK) {
      BOOST_LOG(warning) << "Update check: GitHub could not be reached: "sv << curl_easy_strerror(res);
      if (errbuf[0] != '\0') {
        BOOST_LOG(warning) << "Update check: "sv << errbuf;
      }
      long verify_result = 0;
      if (curl_easy_getinfo(curl, CURLINFO_SSL_VERIFYRESULT, &verify_result) == CURLE_OK && verify_result != 0) {
        BOOST_LOG(warning) << "TLS verification result code: "sv << verify_result;
      }
      long os_err = 0;
      if (curl_easy_getinfo(curl, CURLINFO_OS_ERRNO, &os_err) == CURLE_OK && os_err != 0) {
        BOOST_LOG(warning) << "OS-level error code: "sv << os_err;
      }
      curl_slist_free_all(headers);
      curl_easy_cleanup(curl);
      return false;
    }
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    if (code < 200 || code >= 300) {
      BOOST_LOG(warning) << "Update check: GitHub answered with HTTP "sv << code << (code == 403 || code == 429 ? " (too many requests from this network for now); the next check tries again."sv : "."sv);
      return false;
    }
    return true;
  }

  bool download_github_release_data(const std::string &owner, const std::string &repo, std::string &out_json) {
    // Commit the list only after every page succeeds. A rate-limited partial list
    // must never be used to announce an update or reuse an earlier candidate.
    nlohmann::json releases = nlohmann::json::array();
    for (int page = 1; page <= 10; ++page) {
      std::string data;
      if (!download_json("https://api.github.com/repos/" + owner + "/" + repo + "/releases?per_page=100&page=" + std::to_string(page), data)) return false;
      auto batch = nlohmann::json::parse(data, nullptr, false);
      if (!batch.is_array()) return false;
      for (const auto &release : batch) releases.push_back(release);
      if (batch.size() < 100) {
        out_json = releases.dump();
        return true;
      }
    }
    return false; // Bounded pagination exhausted: retry rather than infer a winner.
  }

  bool download_nightly_metadata(const std::string &tag, std::string &out_json) {
    if (!release_selection::daily_tag(tag) && !release_selection::numeric_tag(tag)) return false;
    // Kept for API compatibility; availability checks never fetch assets.
    std::string data;
    if (!download_json("https://api.github.com/repos/" SUNSHINE_REPO_OWNER "/" SUNSHINE_REPO_NAME "/releases/tags/" + tag, data)) return false;
    const auto release = nlohmann::json::parse(data, nullptr, false);
    if (!release_selection::verified_nightly_release(release, tag)) return false;
    const auto metadata = release_selection::api_metadata(release);
    if (metadata.is_null()) return false;
    out_json = metadata.dump();
    return true;
  }

  static void notify_new_version(const std::string &version, bool prerelease) {
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
    if (version.empty() || (prerelease && !config::sunshine.notify_pre_releases)) {
      return;
    }
    // Persist delivered identities: dismissing an OS toast consumes it, including
    // across process restarts and stable/prerelease channel changes.
    std::string url;
    {
      std::lock_guard<std::mutex> lock(state.notification_mutex);
      if (version == state.last_notified_version || std::find(state.notified_versions.begin(), state.notified_versions.end(), version) != state.notified_versions.end()) {
        BOOST_LOG(debug) << "Update notification suppressed: already notified for "sv << version;
        return;
      }
      state.last_notified_version = version;
      state.last_notified_is_prerelease = prerelease;
      state.last_notified_url = prerelease ? state.latest_prerelease.url : state.latest_release.url;
      state.notified_versions.push_back(version);
      url = state.last_notified_url;
    }
    const std::string plain = version.size() > 1 && version[0] == 'v' ? version.substr(1) : version;
    const std::string title = "Phase Desk Host " + plain + " is available";
    // The C tray backend has no per-notification context: the update itself is in this
    // icon's menu and on the web console's Overview page.
    const std::string body = prerelease ? "A test version. Details: " + url : "Choose Update Now in this icon's menu to install it.";
    system_tray::tray_notify(title.c_str(), body.c_str());
    // Do not hold the notification lock while acquiring nvhttp's client lock.
    nvhttp::save_state();
#endif
  }

  static void perform_check() {
    auto fg = util::fail_guard([]() {
      state.check_in_progress = false;
    });
    try {
      state.last_check_time = std::chrono::steady_clock::now();
      state.last_check_ok = false;
      // Fetch releases list once and compute latest stable/prerelease
      BOOST_LOG(info) << "Update check: querying GitHub releases from repo "sv
                      << SUNSHINE_REPO_OWNER << '/' << SUNSHINE_REPO_NAME;
      std::string releases_json;
      if (!download_github_release_data(SUNSHINE_REPO_OWNER, SUNSHINE_REPO_NAME, releases_json)) return;
      auto j = nlohmann::json::parse(releases_json);
      if (!j.is_array()) return;
      const auto stable = release_selection::select(j, PROJECT_VERSION, false);
      const auto any = release_selection::select(j, PROJECT_VERSION, config::sunshine.notify_pre_releases);
      auto info = [](const nlohmann::json &rel) {
        release_info_t result {};
        if (rel.is_null()) return result;
        result.version = rel.value("tag_name", "");
        result.url = "https://github.com/" SUNSHINE_REPO_OWNER "/" SUNSHINE_REPO_NAME "/releases/tag/" + result.version;
        auto text = [](const nlohmann::json &object, const char *key) {
          return object.contains(key) && object[key].is_string() ? object[key].get<std::string>() : std::string {};
        };
        result.name = text(rel, "name");
        result.body = text(rel, "body");
        result.published_at = text(rel, "published_at");
        result.is_prerelease = rel.value("prerelease", false);
        for (const auto &asset : rel["assets"]) {
          if (!asset.is_object()) continue;
          asset_info_t item {};
          item.name = text(asset, "name");
          item.download_url = text(asset, "browser_download_url");
          item.size = asset.value("size", 0LL);
          // GitHub's own SHA-256 of the file ("sha256:<hex>"), checked before installing it.
          item.sha256 = text(asset, "digest");
          if (item.sha256.rfind("sha256:", 0) == 0) item.sha256.erase(0, 7);
          std::transform(item.sha256.begin(), item.sha256.end(), item.sha256.begin(), [](unsigned char c) { return (char) std::tolower(c); });
          item.content_type = text(asset, "content_type");
          result.assets.push_back(std::move(item));
        }
        return result;
      };
      {
        // Read by the web console, the tray and paired clients (available_version()).
        std::lock_guard<std::mutex> lock(state.notification_mutex);
        state.latest_release = info(stable);
        state.latest_prerelease = (!any.is_null() && any.value("prerelease", false)) ? info(any) : release_info_t {};
      }
#if defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
      system_tray::update_available_changed();
#endif
      state.last_check_time = std::chrono::steady_clock::now();
      state.last_check_ok = true;

      if (!any.is_null()) {
        notify_new_version(any.value("tag_name", ""), any.value("prerelease", false));
      }
    } catch (std::exception &e) {
      BOOST_LOG(warning) << "Update check failed: "sv << e.what();
    }
  }

  void trigger_check(bool force) {
    bool expected = false;
    if (!state.check_in_progress.compare_exchange_strong(expected, true)) {
      BOOST_LOG(info) << "Update check trigger skipped: another check is in progress (force="sv << (force ? "true"sv : "false"sv) << ')';
      return;
    }
    auto trigger_guard = util::fail_guard([]() { state.check_in_progress = false; });
    // Phase Desk Host checks its own releases (SUNSHINE_REPO_OWNER/NAME); 0 turns checks off.
    if (config::sunshine.update_check_interval_seconds == 0 || std::string_view {SUNSHINE_REPO_OWNER}.empty()) {
      BOOST_LOG(info) << "Update check trigger skipped: checks are disabled by config (interval=0)"sv;
      return;
    }
    if (!force) {
      auto now = std::chrono::steady_clock::now();
      auto since_last = std::chrono::duration_cast<std::chrono::seconds>(now - state.last_check_time);
      auto wait = std::chrono::seconds(config::sunshine.update_check_interval_seconds);
      if (!state.last_check_ok) wait = std::min(wait, retry_interval);
      if (since_last < wait) {
        BOOST_LOG(info) << "Update check trigger throttled: last ran "sv << since_last.count() << "s ago (interval="sv << config::sunshine.update_check_interval_seconds << 's' << ')';
        return;
      }
    }
    BOOST_LOG(info) << "Update check trigger accepted (force="sv << (force ? "true"sv : "false"sv) << ')';
    std::thread([]() {
      perform_check();
    }).detach();
    trigger_guard.disable();
  }

  // update command removed

  void on_stream_started() {
    // Kick a metadata refresh after a small delay but do not auto-execute updates while streaming.
    std::thread([]() {
      std::this_thread::sleep_for(3s);
      // Phase Desk: within the interval. Asking at every session start used up GitHub's hourly
      // allowance, which all PCs of a home share, so that none of them saw a new version.
      trigger_check(false);
    }).detach();
  }

  void periodic() {
    cleanup_downloads();
    // Only trigger checks if no streaming sessions are active
    if (rtsp_stream::session_count() == 0) {
      trigger_check(false);
    }
  }

  void open_last_notified_release_page() {
    try {
      std::string url;
      { std::lock_guard<std::mutex> lock(state.notification_mutex); url = state.last_notified_url; }
      if (!url.empty()) {
        platf::open_url(url);
      }
    } catch (...) {
      // swallow errors; opening the URL is best-effort
    }
  }
}  // namespace update

// ---------------------------------------------------------------------------------------------
// Phase Desk Host updates itself (see update.h).
namespace update {
  namespace {
    std::mutex install_mutex;
    std::string install_status;  ///< install_state() on Windows
    std::atomic<bool> install_running {false};

    std::string plain_version(std::string version) {
      if (!version.empty() && (version[0] == 'v' || version[0] == 'V')) version.erase(0, 1);
      return version;
    }

    [[maybe_unused]] void set_status(const std::string &status) {
      std::lock_guard<std::mutex> lock(install_mutex);
      install_status = status;
    }

#ifdef _WIN32
    size_t write_to_file(void *data, size_t size, size_t count, void *file) {
      return std::fwrite(data, size, count, static_cast<FILE *>(file));
    }

    // HTTPS only; GitHub sends release files on to its file storage (a redirect).
    bool download_to(const std::string &url, const std::filesystem::path &path) {
      FILE *file = _wfopen(path.c_str(), L"wb");
      if (!file) return false;
      bool ok = false;
      if (CURL *curl = curl_easy_init()) {
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        http::configure_curl_tls(curl);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  #if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
        curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  #else
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS, CURLPROTO_HTTPS);
        curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
  #endif
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "PhaseDeskHost/" PROJECT_VERSION);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);  // stalled for a minute: give up
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
        curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_to_file);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, file);
        char errbuf[CURL_ERROR_SIZE] = {0};
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
        const CURLcode result = curl_easy_perform(curl);
        ok = result == CURLE_OK;
        if (!ok) BOOST_LOG(warning) << "Update: download failed: "sv << curl_easy_strerror(result) << (errbuf[0] ? " ("s + errbuf + ')' : ""s);
        curl_easy_cleanup(curl);
      }
      std::fclose(file);
      if (!ok) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
      }
      return ok;
    }

    std::string sha256_of(const std::filesystem::path &path) {
      std::ifstream in(path, std::ios::binary);
      if (!in) return {};
      EVP_MD_CTX *ctx = EVP_MD_CTX_new();
      if (!ctx) return {};
      EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr);
      std::vector<char> buffer(1 << 20);
      while (in) {
        in.read(buffer.data(), (std::streamsize) buffer.size());
        if (in.gcount() > 0) EVP_DigestUpdate(ctx, buffer.data(), (size_t) in.gcount());
      }
      unsigned char digest[EVP_MAX_MD_SIZE];
      unsigned int length = 0;
      EVP_DigestFinal_ex(ctx, digest, &length);
      EVP_MD_CTX_free(ctx);
      static const char *hex = "0123456789abcdef";
      std::string out;
      for (unsigned int i = 0; i < length; ++i) {
        out += hex[digest[i] >> 4];
        out += hex[digest[i] & 15];
      }
      return out;
    }

    // <install folder>\updates: only administrators can write there.
    std::filesystem::path download_folder() {
      wchar_t path[MAX_PATH];
      const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
      if (n == 0 || n >= MAX_PATH) return {};
      return std::filesystem::path(path).parent_path() / L"updates";
    }
#endif
  }  // namespace

  std::string available_version() {
    std::lock_guard<std::mutex> lock(state.notification_mutex);
    // latest_release is only set to a stable release newer than this host.
    return plain_version(state.latest_release.version);
  }

  bool can_self_update() {
    if (config::portable_mode()) return false;  // a new version is a new folder
#ifdef _WIN32
    // Installed by Phase Desk Setup (its uninstall entry), not a copy run from elsewhere.
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PhaseDeskHost", 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) {
      return false;
    }
    RegCloseKey(key);
    return true;
#elif defined(__linux__)
    std::error_code ec;
    return std::filesystem::exists("/usr/lib/systemd/system/phase-desk-host-update.service", ec);
#else
    return false;
#endif
  }

  std::string install_state() {
#ifdef __linux__
    // Written by phase-desk-host-update: downloading, installing, done or "failed: <reason>".
    std::ifstream in("/run/phase-desk-host-update/status");
    std::string line;
    if (in && std::getline(in, line) && line != "done") return line;
    return {};
#else
    std::lock_guard<std::mutex> lock(install_mutex);
    return install_status;
#endif
  }

  bool start_install(const std::string &version, std::string &reason) {
    if (!can_self_update()) {
      reason = "This host was not installed in a way that lets it update itself.";
      return false;
    }
    const std::string available = available_version();
    if (available.empty() || version != available) {
      reason = "There is no update to version " + version + ".";
      return false;
    }
    if (rtsp_stream::session_count() > 0) {
      reason = "A session is open on this host. Update it after the session ends.";
      return false;
    }
    if (install_running.exchange(true)) {
      reason = "The update is already being installed.";
      return false;
    }
#ifdef _WIN32
    // Install the newest release at this moment, not the one the last check saw: a release can
    // come out between that check and this click (the host could otherwise install an older
    // version and need a second update). The check runs first, on the install thread.
    std::thread([version]() {
      auto running = util::fail_guard([]() { install_running = false; });
      set_status("downloading");
      {
        bool expected = false;
        if (state.check_in_progress.compare_exchange_strong(expected, true)) {
          perform_check();  // clears check_in_progress itself
        } else {
          for (int i = 0; i < 200 && state.check_in_progress.load(); ++i) {
            std::this_thread::sleep_for(100ms);
          }
        }
      }
      std::string install_version = available_version();
      if (install_version.empty()) {
        install_version = version;  // the check failed: the release this host offered
      }
      std::string url, sha;
      {
        std::lock_guard<std::mutex> lock(state.notification_mutex);
        for (const auto &asset : state.latest_release.assets) {
          if (asset.name == "Phase-Desk-Setup-" + install_version + ".exe" || asset.name == "Phase-Desk-Setup.exe") {
            url = asset.download_url;
            sha = asset.sha256;
          }
        }
      }
      const std::string from = "https://github.com/" SUNSHINE_REPO_OWNER "/" SUNSHINE_REPO_NAME "/releases/download/";
      if (url.rfind(from, 0) != 0 || sha.size() != 64) {
        set_status("failed: This release has no Phase Desk Setup for Windows.");
        return;
      }
      if (install_version != version) {
        BOOST_LOG(info) << "Update: "sv << install_version << " is newer than the offered "sv << version << "; installing "sv << install_version;
      }
      const auto &version_to_install = install_version;
      const auto folder = download_folder();
      std::error_code ec;
      std::filesystem::remove_all(folder, ec);
      std::filesystem::create_directories(folder, ec);
      const auto file = folder / ("Phase-Desk-Setup-" + version_to_install + ".exe");
      BOOST_LOG(info) << "Update: downloading Phase Desk Setup "sv << version_to_install;
      if (folder.empty() || !download_to(url, file)) {
        set_status("failed: The download failed. Is this computer online?");
        return;
      }
      if (sha256_of(file) != sha) {
        std::filesystem::remove(file, ec);
        BOOST_LOG(warning) << "Update: the download's SHA-256 does not match the release"sv;
        set_status("failed: The download was damaged. Nothing was changed.");
        return;
      }
      set_status("installing");
      std::wstring command = L"\"" + file.wstring() + L"\" /S /UPDATE=host";
      STARTUPINFOW startup {};
      startup.cb = sizeof(startup);
      PROCESS_INFORMATION process {};
      // Outside the service's job: the installer stops the service, and this process with it.
      if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB, nullptr, folder.c_str(), &startup, &process)) {
        BOOST_LOG(error) << "Update: Phase Desk Setup could not be started: "sv << GetLastError();
        set_status("failed: The installer could not be started.");
        return;
      }
      CloseHandle(process.hThread);
      CloseHandle(process.hProcess);
      BOOST_LOG(info) << "Update: Phase Desk Setup "sv << version_to_install << " is installing"sv;
      running.disable();  // "installing" until the installer restarts the host
    }).detach();
    return true;
#elif defined(__linux__)
    // The update service (root) finds, checks and installs the newest release itself; nothing
    // but "start" goes from here to it.
    const int result = std::system("systemctl start --no-block phase-desk-host-update.service");
    install_running = false;
    if (result != 0) {
      BOOST_LOG(error) << "Update: phase-desk-host-update.service could not be started ("sv << result << ')';
      reason = "The update service could not be started.";
      return false;
    }
    BOOST_LOG(info) << "Update: phase-desk-host-update.service started for "sv << version;
    return true;
#else
    install_running = false;
    reason = "This host can't update itself.";
    return false;
#endif
  }

  void cleanup_downloads() {
#ifdef _WIN32
    if (install_running) return;
    const auto folder = download_folder();
    std::error_code ec;
    if (!folder.empty() && std::filesystem::exists(folder, ec)) {
      std::filesystem::remove_all(folder, ec);  // fails harmlessly while Setup still runs
    }
#endif
  }
}  // namespace update
