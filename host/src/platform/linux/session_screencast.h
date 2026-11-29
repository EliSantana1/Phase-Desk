/**
 * @file src/platform/linux/session_screencast.h
 * @brief Phase Desk Host: KWin's screen cast for the machine host, through a session helper.
 *
 * Why: KMS capture takes the finished picture the screen shows, after KDE's brightness, idle
 * dimming and HDR transfer. Where KDE sets brightness by darkening the picture (an OLED, or
 * any screen in HDR mode) the client saw the host's brightness slider: an Intel laptop at 29% gave
 * a dim stream (29/11/2026; backlight 400/400, CRTC GAMMA_LUT unchanged while the slider
 * moved, so the darkening is in the framebuffer). KWin draws its screen cast separately, in
 * plain sRGB, with none of the screen's settings; measured through this very path on
 * that laptop: identical frames at brightness 100% and 20%.
 *
 * The machine host's account can reach neither KWin's Wayland socket nor the desktop's
 * PipeWire, so vibepollo-screencast (packaging/linux), run as the desktop user by the session
 * broker, asks KWin for the cast and hands the host a PipeWire connection over an abstract
 * socket made for that one request. The host checks the caller's uid and a one-time token.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "src/platform/common.h"

namespace platf {
  /**
   * @brief Where KMS capture would place a display: the same geometry, so input maps exactly
   * as it does with KMS capture (kmsgrab.cpp).
   */
  struct kms_output_geometry_t {
    std::string card_path;  ///< The DRM card driving the output.
    std::uint32_t crtc_id {};
    touch_port_t viewport {};  ///< Pixel size, desktop position and logical size.
    int env_width {}, env_height {};
    int env_logical_width {}, env_logical_height {};
  };

  std::optional<kms_output_geometry_t> kms_output_geometry(mem_type_e hwdevice_type, const std::string &display_name);
}  // namespace platf

namespace platf::session_screencast {
  /**
   * @brief One cast KWin is giving the host. Destroying it ends the cast: the helper sees its
   * socket close, closes the cast and exits, and is reaped here.
   */
  class lease_t {
  public:
    virtual ~lease_t() = default;
    /** The PipeWire connection, owned by the caller once taken (-1 after). */
    virtual int take_pipewire_fd() = 0;
    virtual std::uint32_t node() const = 0;
    /** PipeWire's object serial for the cast; 0 when KWin gave none (older KWin). */
    virtual std::uint64_t object_serial() const = 0;
  };

  /**
   * @brief Whether this capture should come from KWin's screen cast.
   *
   * Only for the machine host in a KDE desktop session (not the login screen), automatic
   * capture (no capture method set in the configuration), a live stream (never an encoder
   * probe) and an SDR picture: KWin's cast is sRGB, so a client that asks for HDR keeps KMS.
   */
  bool wanted(const ::video::config_t &config);

  /**
   * @brief Ask KWin, through the session helper, for a cast of @p output_name.
   * @return The lease, or nullptr after logging why (the caller falls back to KMS).
   */
  std::unique_ptr<lease_t> start(const std::string &output_name);

  /**
   * @brief Parse the helper's message: "PDSC1 <token> <node> <serial>\n".
   * @return node and serial when the message is well formed and carries @p token.
   */
  std::optional<std::pair<std::uint32_t, std::uint64_t>> parse_message(std::string_view message, std::string_view token);

  /**
   * @brief The pointer as the display's cursor plane shows it, for pointer_state.
   *
   * KWin draws the pointer into the cast, so the cast can't say whether an app has hidden it.
   * The cursor plane can, exactly as KMS capture reads it (kmsgrab.cpp report_pointer_state):
   * a hidden pointer leaves the plane without a framebuffer. Read-only; no DRM master needed.
   */
  class pointer_observer_t {
  public:
    pointer_observer_t(const std::string &card_path, std::uint32_t crtc_id, int width, int height);
    ~pointer_observer_t();
    pointer_observer_t(const pointer_observer_t &) = delete;
    pointer_observer_t &operator=(const pointer_observer_t &) = delete;

    void report();

  private:
    // The pointer image's top-left visible pixel, as KMS capture finds it (find_cursor_tip()).
    void read_tip(std::uint32_t fb_id);

    int fd_ = -1;
    std::uint32_t plane_id_ = 0;
    // The plane's atomic properties: where it is on the display, and its source and shown sizes.
    std::uint32_t crtc_x_ = 0, crtc_y_ = 0, crtc_w_ = 0, crtc_h_ = 0;
    std::uint32_t src_x_ = 0, src_y_ = 0, src_w_ = 0, src_h_ = 0;
    std::uint32_t tip_fb_id_ = 0;
    int tip_x_ = 0, tip_y_ = 0;
    int width_, height_;
  };
}  // namespace platf::session_screencast
