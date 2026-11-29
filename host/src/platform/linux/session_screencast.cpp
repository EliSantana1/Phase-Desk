/**
 * @file src/platform/linux/session_screencast.cpp
 * @brief Phase Desk Host: KWin's screen cast for the machine host (see the header).
 */
#include "session_screencast.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string_view>
#include <drm_fourcc.h>
#include <optional>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "kmsgrab_framebuffer.h"
#include "scoped_capability.h"
#include "src/config.h"
#include "src/logging.h"
#include "src/pointer_state.h"
#include "src/video.h"

extern char **environ;

using namespace std::literals;

namespace platf::session_screencast {
  namespace {
    constexpr char session_exec[] = "/usr/libexec/vibeshine/vibepollo-session-exec";
    constexpr std::string_view socket_prefix = "phasedesk-cast-";

    bool environment_is(const char *name, std::string_view value) {
      const char *actual = std::getenv(name);
      return actual && value == actual;
    }

    // The broker and the helper check the same rules.
    bool output_name_is_safe(std::string_view name) {
      return !name.empty() && name.size() <= 63 && std::ranges::all_of(name, [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
      });
    }

    std::optional<std::string> random_hex(std::size_t bytes) {
      std::array<unsigned char, 32> buffer {};
      if (bytes > buffer.size()) return std::nullopt;
      std::size_t filled = 0;
      while (filled < bytes) {
        const auto got = getrandom(buffer.data() + filled, bytes - filled, 0);
        if (got < 0) {
          if (errno == EINTR) continue;
          return std::nullopt;
        }
        filled += static_cast<std::size_t>(got);
      }
      static constexpr char digits[] = "0123456789abcdef";
      std::string text;
      for (std::size_t i = 0; i < bytes; ++i) {
        text.push_back(digits[buffer[i] >> 4]);
        text.push_back(digits[buffer[i] & 0xf]);
      }
      return text;
    }

    std::optional<uid_t> session_uid() {
      const char *value = std::getenv("VIBEPOLLO_SESSION_UID");
      if (!value || !*value) return std::nullopt;
      char *end = nullptr;
      errno = 0;
      const auto parsed = std::strtoul(value, &end, 10);
      if (errno || !end || *end || parsed == 0) return std::nullopt;
      return static_cast<uid_t>(parsed);
    }

    void close_fd(int &fd) {
      if (fd >= 0) {
        close(fd);
        fd = -1;
      }
    }

    /** Wait for @p child to exit until @p deadline; true once reaped (or already gone). */
    bool reap_until(pid_t child, int &status, std::chrono::steady_clock::time_point deadline) {
      do {
        const pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child || (waited < 0 && errno != EINTR)) return true;
        std::this_thread::sleep_for(10ms);
      } while (std::chrono::steady_clock::now() < deadline);
      return false;
    }

    std::string describe_exit(int status) {
      if (WIFEXITED(status)) return "exit " + std::to_string(WEXITSTATUS(status));
      if (WIFSIGNALED(status)) return "signal " + std::to_string(WTERMSIG(status));
      return "status " + std::to_string(status);
    }

    class session_lease_t: public lease_t {
    public:
      session_lease_t(pid_t child, int connection, int pipewire, std::uint32_t node, std::uint64_t serial, std::string output):
          child_ {child},
          connection_ {connection},
          pipewire_ {pipewire},
          node_ {node},
          serial_ {serial},
          output_ {std::move(output)} {
      }

      ~session_lease_t() override {
        close_fd(pipewire_);
        // Closing our end is the helper's signal to close the cast and exit.
        close_fd(connection_);
        if (child_ <= 0) return;
        int status = 0;
        if (!reap_until(child_, status, std::chrono::steady_clock::now() + 2s)) {
          kill(child_, SIGTERM);
          if (!reap_until(child_, status, std::chrono::steady_clock::now() + 1s)) {
            kill(child_, SIGKILL);
            (void) reap_until(child_, status, std::chrono::steady_clock::now() + 1s);
          }
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status)) {
          BOOST_LOG(warning) << "KWin screen cast of [" << output_ << "] ended; its helper " << describe_exit(status);
        }
      }

      int take_pipewire_fd() override {
        const int fd = pipewire_;
        pipewire_ = -1;
        return fd;
      }

      std::uint32_t node() const override {
        return node_;
      }

      std::uint64_t object_serial() const override {
        return serial_;
      }

    private:
      pid_t child_;
      int connection_;
      int pipewire_;
      std::uint32_t node_;
      std::uint64_t serial_;
      std::string output_;
    };

    pid_t spawn_helper(const std::string &output, const std::string &socket_name, const std::string &token) {
      posix_spawn_file_actions_t actions;
      posix_spawnattr_t attributes;
      if (posix_spawn_file_actions_init(&actions)) return -1;
      if (posix_spawnattr_init(&attributes)) {
        posix_spawn_file_actions_destroy(&actions);
        return -1;
      }
      int error = 0;
      auto step = [&](int result) {
        if (!error && result) error = result;
      };
      // Its output goes nowhere; its errors reach the host's log as the other helpers' do.
      step(posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0));
      step(posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0));
      step(posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1));
      sigset_t mask, defaults;
      sigemptyset(&mask);
      sigemptyset(&defaults);
      for (int signal : {SIGTERM, SIGINT, SIGHUP, SIGPIPE, SIGCHLD}) sigaddset(&defaults, signal);
      step(posix_spawnattr_setsigmask(&attributes, &mask));
      step(posix_spawnattr_setsigdefault(&attributes, &defaults));
      step(posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF));
      std::string executable = session_exec;
      std::string operation = "screencast";
      std::string output_argument = output, socket_argument = socket_name, token_argument = token;
      char *argv[] {executable.data(), operation.data(), output_argument.data(), socket_argument.data(), token_argument.data(), nullptr};
      pid_t child = -1;
      // The host's environment carries VIBEPOLLO_SESSION_GENERATION, which the broker checks.
      if (!error) error = posix_spawn(&child, session_exec, &actions, &attributes, argv, environ);
      posix_spawn_file_actions_destroy(&actions);
      posix_spawnattr_destroy(&attributes);
      if (error) {
        errno = error;
        return -1;
      }
      return child;
    }
  }  // namespace

  bool wanted(const ::video::config_t &config) {
    if (!config.live_capture || (config.dynamicRange && !config.force_sdr)) return false;
    // A capture method set in the configuration is respected as it is.
    if (!config::video.capture.empty()) return false;
    return environment_is("VIBEPOLLO_MACHINE_HOST", "1") && environment_is("VIBEPOLLO_SESSION_BACKEND", "kwin") &&
           environment_is("VIBEPOLLO_SESSION_ROLE", "desktop");
  }

  std::optional<std::pair<std::uint32_t, std::uint64_t>> parse_message(std::string_view message, std::string_view token) {
    if (message.empty() || message.back() != '\n') return std::nullopt;
    message.remove_suffix(1);
    std::array<std::string_view, 4> fields {};
    std::size_t count = 0;
    while (!message.empty()) {
      const auto space = message.find(' ');
      const auto field = message.substr(0, space);
      if (field.empty() || count == fields.size()) return std::nullopt;
      fields[count++] = field;
      if (space == std::string_view::npos) break;
      message.remove_prefix(space + 1);
    }
    if (count != fields.size() || fields[0] != "PDSC1" || fields[1] != token) return std::nullopt;
    auto number = [](std::string_view text, std::uint64_t max) -> std::optional<std::uint64_t> {
      if (text.empty() || text.size() > 20) return std::nullopt;
      std::uint64_t value = 0;
      for (const char c : text) {
        if (c < '0' || c > '9') return std::nullopt;
        const auto digit = static_cast<std::uint64_t>(c - '0');
        if (value > (max - digit) / 10) return std::nullopt;
        value = value * 10 + digit;
      }
      return value;
    };
    const auto node = number(fields[2], UINT32_MAX);
    const auto serial = number(fields[3], UINT64_MAX);
    if (!node || !serial) return std::nullopt;
    return std::pair {static_cast<std::uint32_t>(*node), *serial};
  }

  std::unique_ptr<lease_t> start(const std::string &output_name) {
    if (!output_name_is_safe(output_name)) {
      BOOST_LOG(warning) << "KWin screen cast: no usable output name [" << output_name << ']';
      return nullptr;
    }
    const auto uid = session_uid();
    const auto suffix = random_hex(8);
    const auto token = random_hex(16);
    if (!uid || !suffix || !token) {
      BOOST_LOG(warning) << "KWin screen cast: no session identity or randomness for the request";
      return nullptr;
    }
    const std::string socket_name = std::string {socket_prefix} + *suffix;

    int listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener < 0) {
      BOOST_LOG(warning) << "KWin screen cast: socket: " << std::strerror(errno);
      return nullptr;
    }
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    // Abstract: the leading NUL, then the exact name with no terminator.
    std::memcpy(address.sun_path + 1, socket_name.data(), socket_name.size());
    const auto address_length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + socket_name.size());
    if (bind(listener, reinterpret_cast<sockaddr *>(&address), address_length) || listen(listener, 1)) {
      BOOST_LOG(warning) << "KWin screen cast: bind: " << std::strerror(errno);
      close(listener);
      return nullptr;
    }

    const pid_t child = spawn_helper(output_name, socket_name, *token);
    if (child <= 0) {
      BOOST_LOG(warning) << "KWin screen cast: could not start the session helper: " << std::strerror(errno);
      close(listener);
      return nullptr;
    }
    auto fail = [&](std::string_view why, int connection = -1) -> std::unique_ptr<lease_t> {
      close(listener);
      if (connection >= 0) close(connection);
      int status = 0;
      if (!reap_until(child, status, std::chrono::steady_clock::now() + 2s)) {
        kill(child, SIGTERM);
        if (!reap_until(child, status, std::chrono::steady_clock::now() + 1s)) {
          kill(child, SIGKILL);
          (void) reap_until(child, status, std::chrono::steady_clock::now() + 1s);
        }
      }
      BOOST_LOG(warning) << "KWin screen cast of [" << output_name << "]: " << why << " (helper " << describe_exit(status) << ')';
      return nullptr;
    };

    // KWin starts a cast within a second or two; 8 s covers a busy session.
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    int connection = -1;
    while (connection < 0) {
      const auto now = std::chrono::steady_clock::now();
      if (now >= deadline) return fail("the helper did not answer within 8 s");
      int status = 0;
      if (waitpid(child, &status, WNOHANG) == child) {
        close(listener);
        BOOST_LOG(warning) << "KWin screen cast of [" << output_name << "]: the helper stopped before answering ("
                           << describe_exit(status) << ')';
        return nullptr;
      }
      pollfd ready {listener, POLLIN, 0};
      const auto wait = std::min<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count(), 100);
      if (poll(&ready, 1, static_cast<int>(wait)) <= 0) continue;
      connection = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
      if (connection < 0) continue;
      ucred peer {};
      socklen_t peer_size = sizeof(peer);
      // Anyone on this machine can reach an abstract socket; only the session user may answer.
      if (getsockopt(connection, SOL_SOCKET, SO_PEERCRED, &peer, &peer_size) || peer_size != sizeof(peer) ||
          peer.uid != *uid) {
        BOOST_LOG(warning) << "KWin screen cast: refused a connection from uid " << peer.uid;
        close(connection);
        connection = -1;
      }
    }

    pollfd readable {connection, POLLIN, 0};
    if (poll(&readable, 1, 2000) != 1) return fail("the helper connected but sent nothing", connection);
    std::array<char, 256> payload {};
    union {
      cmsghdr align;
      unsigned char bytes[CMSG_SPACE(sizeof(int))];
    } control {};
    iovec vector {payload.data(), payload.size() - 1};
    msghdr message {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control.bytes;
    message.msg_controllen = sizeof(control.bytes);
    ssize_t received;
    do {
      received = recvmsg(connection, &message, MSG_CMSG_CLOEXEC);
    } while (received < 0 && errno == EINTR);
    int pipewire = -1;
    for (cmsghdr *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header)) {
      if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS && header->cmsg_len == CMSG_LEN(sizeof(int))) {
        std::memcpy(&pipewire, CMSG_DATA(header), sizeof(int));
      }
    }
    const auto parsed = received > 0 && !(message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) ?
                          parse_message(std::string_view {payload.data(), static_cast<std::size_t>(received)}, *token) :
                          std::nullopt;
    if (!parsed || pipewire < 0) {
      if (pipewire >= 0) close(pipewire);
      return fail("the helper's answer was not valid", connection);
    }
    close(listener);
    BOOST_LOG(info) << "KWin screen cast of [" << output_name << "] started: PipeWire node " << parsed->first
                    << ", object serial " << parsed->second;
    return std::make_unique<session_lease_t>(child, connection, pipewire, parsed->first, parsed->second, output_name);
  }

  pointer_observer_t::pointer_observer_t(const std::string &card_path, std::uint32_t crtc_id, int width, int height):
      width_ {width},
      height_ {height} {
    fd_ = open(card_path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd_ < 0) fd_ = open(card_path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) {
      BOOST_LOG(warning) << "KWin screen cast: cannot open " << card_path << " to follow the pointer: " << std::strerror(errno);
      return;
    }
    drmSetClientCap(fd_, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    // CRTC_X/CRTC_Y and the other position properties are only listed for atomic clients;
    // reading them commits nothing.
    if (drmSetClientCap(fd_, DRM_CLIENT_CAP_ATOMIC, 1)) {
      BOOST_LOG(warning) << "KWin screen cast: the display's pointer position can't be read: " << std::strerror(errno);
    }
    drmModeRes *resources = drmModeGetResources(fd_);
    int crtc_index = -1;
    for (int i = 0; resources && i < resources->count_crtcs; ++i) {
      if (resources->crtcs[i] == crtc_id) crtc_index = i;
    }
    drmModeFreeResources(resources);
    drmModePlaneRes *planes = crtc_index >= 0 ? drmModeGetPlaneResources(fd_) : nullptr;
    for (std::uint32_t i = 0; planes && i < planes->count_planes; ++i) {
      drmModePlane *plane = drmModeGetPlane(fd_, planes->planes[i]);
      if (!plane) continue;
      bool cursor = false;
      std::array<std::uint32_t, 8> ids {};  // CRTC_X, CRTC_Y, CRTC_W, CRTC_H, SRC_X, SRC_Y, SRC_W, SRC_H
      static constexpr std::array<const char *, 8> names {"CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H", "SRC_X", "SRC_Y", "SRC_W", "SRC_H"};
      if (drmModeObjectProperties *properties = drmModeObjectGetProperties(fd_, plane->plane_id, DRM_MODE_OBJECT_PLANE)) {
        for (std::uint32_t p = 0; p < properties->count_props; ++p) {
          drmModePropertyRes *property = drmModeGetProperty(fd_, properties->props[p]);
          if (property && !std::strcmp(property->name, "type")) cursor = properties->prop_values[p] == DRM_PLANE_TYPE_CURSOR;
          for (std::size_t n = 0; property && n < names.size(); ++n) {
            if (!std::strcmp(property->name, names[n])) ids[n] = property->prop_id;
          }
          drmModeFreeProperty(property);
        }
        drmModeFreeObjectProperties(properties);
      }
      // The cursor plane this CRTC can use; the one it uses now when there are several.
      if (cursor && (plane->possible_crtcs & (1u << crtc_index)) && (!plane_id_ || plane->crtc_id == crtc_id)) {
        plane_id_ = plane->plane_id;
        crtc_x_ = ids[0], crtc_y_ = ids[1], crtc_w_ = ids[2], crtc_h_ = ids[3];
        src_x_ = ids[4], src_y_ = ids[5], src_w_ = ids[6], src_h_ = ids[7];
      }
      drmModeFreePlane(plane);
    }
    drmModeFreePlaneResources(planes);
    if (!plane_id_) {
      // The compositor draws the pointer itself here, as KMS capture would also find.
      close_fd(fd_);
    }
  }

  pointer_observer_t::~pointer_observer_t() {
    close_fd(fd_);
  }

  void pointer_observer_t::report() {
    if (fd_ < 0 || !plane_id_) return;
    drmModePlane *plane = drmModeGetPlane(fd_, plane_id_);
    if (!plane) return;
    const std::uint32_t fb_id = plane->fb_id;
    drmModeFreePlane(plane);
    pointer_state::report_visible(fb_id != 0);
    if (!fb_id || !crtc_x_ || !crtc_y_) return;
    std::array<std::optional<std::int64_t>, 8> values;  // as the ids in the constructor
    const std::array<std::uint32_t, 8> ids {crtc_x_, crtc_y_, crtc_w_, crtc_h_, src_x_, src_y_, src_w_, src_h_};
    if (drmModeObjectProperties *properties = drmModeObjectGetProperties(fd_, plane_id_, DRM_MODE_OBJECT_PLANE)) {
      for (std::uint32_t p = 0; p < properties->count_props; ++p) {
        for (std::size_t n = 0; n < ids.size(); ++n) {
          if (ids[n] && properties->props[p] == ids[n]) values[n] = static_cast<std::int64_t>(properties->prop_values[p]);
        }
      }
      drmModeFreeObjectProperties(properties);
    }
    if (!values[0] || !values[1]) return;
    if (fb_id != tip_fb_id_) {
      read_tip(fb_id);
    }
    // Where the pointer is, as KMS capture reports it: the image's place on the display plus
    // its tip, scaled as the plane shows the image (SRC_* are 16.16 fixed point).
    std::int64_t tip_x = tip_x_, tip_y = tip_y_;
    const std::int64_t src_w = values[6].value_or(0) >> 16, src_h = values[7].value_or(0) >> 16;
    if (src_w > 0 && src_h > 0 && values[2] && values[3]) {
      tip_x = tip_x * *values[2] / src_w;
      tip_y = tip_y * *values[3] / src_h;
    }
    // CRTC_X/CRTC_Y are signed: the pointer's image can start left of or above the display.
    const auto x = static_cast<std::int32_t>(static_cast<std::uint32_t>(*values[0]));
    const auto y = static_cast<std::int32_t>(static_cast<std::uint32_t>(*values[1]));
    pointer_state::report_position({static_cast<int>(x + tip_x), static_cast<int>(y + tip_y), width_, height_});
  }

  void pointer_observer_t::read_tip(std::uint32_t fb_id) {
    tip_fb_id_ = fb_id;
    tip_x_ = tip_y_ = 0;
    drmModeFB2 *fb = nullptr;
    {
      // Reading another client's framebuffer takes the same narrowly raised capability as KMS
      // capture (kmsgrab.cpp); without it the pointer's corner is reported, a few pixels off.
      linux_security::scoped_effective_capability admin {CAP_SYS_ADMIN};
      if (admin.active()) fb = drmModeGetFB2(fd_, fb_id);
    }
    if (!fb) return;
    const auto close_handles = [&] {
      std::array<std::uint32_t, 4> handles;
      std::copy(std::begin(fb->handles), std::end(fb->handles), handles.begin());
      kms::close_framebuffer_handles(handles, [&](std::uint32_t handle) {
        struct drm_gem_close close_args = {};
        close_args.handle = handle;
        drmIoctl(fd_, DRM_IOCTL_GEM_CLOSE, &close_args);
      });
      drmModeFreeFB2(fb);
    };
    const bool linear = !(fb->flags & DRM_MODE_FB_MODIFIERS) || fb->modifier == DRM_FORMAT_MOD_LINEAR;
    const bool argb = fb->pixel_format == DRM_FORMAT_ARGB8888 || fb->pixel_format == DRM_FORMAT_ABGR8888;
    if (!fb->handles[0] || !linear || !argb) {
      close_handles();
      return;
    }
    // The part of the buffer the plane shows.
    std::uint64_t sx = 0, sy = 0, sw = fb->width, sh = fb->height;
    if (drmModeObjectProperties *properties = drmModeObjectGetProperties(fd_, plane_id_, DRM_MODE_OBJECT_PLANE)) {
      for (std::uint32_t p = 0; p < properties->count_props; ++p) {
        const auto value = properties->prop_values[p] >> 16;
        if (properties->props[p] == src_x_) sx = value;
        if (properties->props[p] == src_y_) sy = value;
        if (properties->props[p] == src_w_) sw = value;
        if (properties->props[p] == src_h_) sh = value;
      }
      drmModeFreeObjectProperties(properties);
    }
    if (sx + sw > fb->width || sy + sh > fb->height) {
      close_handles();
      return;
    }
    const std::size_t size = std::size_t(fb->pitches[0]) * fb->height;
    int prime = -1;
    void *mapped = MAP_FAILED;
    if (!drmPrimeHandleToFD(fd_, fb->handles[0], DRM_CLOEXEC, &prime)) {
      mapped = mmap(nullptr, size, PROT_READ, MAP_SHARED, prime, fb->offsets[0]);
    }
    if (mapped == MAP_FAILED) {
      // Some drivers only map cursor buffers as dumb buffers (as in kmsgrab.cpp).
      drm_mode_map_dumb map = {};
      map.handle = fb->handles[0];
      if (!drmIoctl(fd_, DRM_IOCTL_MODE_MAP_DUMB, &map)) {
        mapped = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd_, map.offset);
      }
    }
    if (mapped != MAP_FAILED) {
      // ARGB8888 and ABGR8888 both keep alpha in each pixel's 4th byte.
      const auto *bytes = static_cast<const std::uint8_t *>(mapped);
      bool found = false;
      for (std::uint64_t y = sy; y < sy + sh && !found; ++y) {
        for (std::uint64_t x = sx; x < sx + sw; ++x) {
          if (bytes[y * fb->pitches[0] + x * 4 + 3] > 64) {
            tip_x_ = static_cast<int>(x - sx);
            tip_y_ = static_cast<int>(y - sy);
            found = true;
            break;
          }
        }
      }
      munmap(mapped, size);
    }
    if (prime >= 0) close(prime);
    close_handles();
  }
}  // namespace platf::session_screencast
