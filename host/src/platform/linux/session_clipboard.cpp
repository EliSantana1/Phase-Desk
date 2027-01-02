/**
 * @file src/platform/linux/session_clipboard.cpp
 * @brief Phase Desk Host: the desktop's clipboard for the host (see the header).
 */
#include "session_clipboard.h"

#ifdef __linux__

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <optional>
#include <poll.h>
#include <spawn.h>
#include <string_view>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#include "src/logging.h"

extern char **environ;

using namespace std::literals;

namespace platf::session_clipboard {
  namespace {
    constexpr char session_exec[] = "/usr/libexec/vibeshine/vibepollo-session-exec";
    constexpr char helper[] = "/usr/libexec/vibeshine/vibepollo-clipboard";
    constexpr std::string_view socket_prefix = "phasedesk-clip-";
    constexpr std::size_t max_text = 1024 * 1024;  // as in the helper
    constexpr std::size_t frame_header = 5;

    using clock = std::chrono::steady_clock;

    bool environment_is(const char *name, std::string_view value) {
      const char *actual = std::getenv(name);
      return actual && value == actual;
    }

    bool machine_host() {
      return environment_is("VIBEPOLLO_MACHINE_HOST", "1");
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

    /** The account the helper runs as. */
    std::optional<uid_t> session_uid() {
      if (!machine_host()) return getuid();
      const char *value = std::getenv("VIBEPOLLO_SESSION_UID");
      if (!value || !*value) return std::nullopt;
      char *end = nullptr;
      errno = 0;
      const auto parsed = std::strtoul(value, &end, 10);
      if (errno || !end || *end || parsed == 0) return std::nullopt;
      return static_cast<uid_t>(parsed);
    }

    bool wait_for(int fd, short events, clock::time_point deadline) {
      for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
        if (left <= 0) return false;
        pollfd watched {fd, events, 0};
        const int ready = poll(&watched, 1, static_cast<int>(left));
        if (ready > 0) return true;
        if (ready < 0 && errno != EINTR) return false;
      }
    }

    bool write_all(int fd, std::string_view bytes, clock::time_point deadline) {
      while (!bytes.empty()) {
        const auto sent = send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
        if (sent > 0) {
          bytes.remove_prefix(static_cast<std::size_t>(sent));
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
          if (!wait_for(fd, POLLOUT, deadline)) return false;
        } else if (errno != EINTR) {
          return false;
        }
      }
      return true;
    }

    bool read_all(int fd, char *bytes, std::size_t length, clock::time_point deadline) {
      while (length) {
        const auto got = recv(fd, bytes, length, 0);
        if (got > 0) {
          bytes += got;
          length -= static_cast<std::size_t>(got);
        } else if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
          if (!wait_for(fd, POLLIN, deadline)) return false;
        } else if (!got || errno != EINTR) {
          return false;
        }
      }
      return true;
    }

    pid_t spawn_helper(std::string socket_name, std::string token) {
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
      std::string executable = machine_host() ? session_exec : helper;
      std::string operation = "clipboard";
      // The host's environment carries what both ways need: the broker's session generation, or the Wayland display.
      char *through_broker[] {executable.data(), operation.data(), socket_name.data(), token.data(), nullptr};
      char *directly[] {executable.data(), socket_name.data(), token.data(), nullptr};
      pid_t child = -1;
      if (!error) error = posix_spawn(&child, executable.c_str(), &actions, &attributes, machine_host() ? through_broker : directly, environ);
      posix_spawn_file_actions_destroy(&actions);
      posix_spawnattr_destroy(&attributes);
      if (error) {
        errno = error;
        return -1;
      }
      return child;
    }

    /** The running helper. Used under its mutex only. */
    class helper_t {
    public:
      ~helper_t() {
        stop();
      }

      std::mutex mutex;
      std::string last;  ///< The clipboard as last known.

      /** One request and its answer; the answer's letter, or nothing when the helper is not there (any more). */
      std::optional<char> ask(char letter, std::string_view text, std::string &answer) {
        if (!running() && !start()) return std::nullopt;
        // Longer than the helper waits for the program that holds the clipboard.
        const auto deadline = clock::now() + 2500ms;
        const auto length = static_cast<std::uint32_t>(text.size());
        const char header[frame_header] {letter, static_cast<char>(length), static_cast<char>(length >> 8), static_cast<char>(length >> 16), static_cast<char>(length >> 24)};
        char got[frame_header] {};
        if (!write_all(connection_, {header, sizeof(header)}, deadline) || !write_all(connection_, text, deadline) ||
            !read_all(connection_, got, sizeof(got), deadline)) {
          stop();
          return std::nullopt;
        }
        std::size_t size = 0;
        for (int i = 4; i > 0; --i) size = size << 8 | static_cast<unsigned char>(got[i]);
        if (size > max_text) {
          stop();
          return std::nullopt;
        }
        answer.resize(size);
        if (!read_all(connection_, answer.data(), size, deadline)) {
          stop();
          return std::nullopt;
        }
        return got[0];
      }

    private:
      pid_t child_ = -1;
      int connection_ = -1;
      clock::time_point next_try_ {};
      bool told_ = false;  ///< The log says once why there is no clipboard, not at every ask.

      bool running() {
        if (connection_ < 0) return false;
        int status = 0;
        if (waitpid(child_, &status, WNOHANG) != child_) return true;
        // The desktop user logged out, or the desktop restarted.
        child_ = -1;
        stop();
        return false;
      }

      void stop() {
        if (connection_ >= 0) {
          close(connection_);  // the helper's signal to go
          connection_ = -1;
        }
        if (child_ <= 0) return;
        for (const int signal : {0, SIGTERM, SIGKILL}) {
          if (signal) kill(child_, signal);
          for (int i = 0; i < 50; ++i) {
            const pid_t waited = waitpid(child_, nullptr, WNOHANG);
            if (waited == child_ || (waited < 0 && errno != EINTR)) {
              child_ = -1;
              return;
            }
            std::this_thread::sleep_for(10ms);
          }
        }
        child_ = -1;
      }

      bool failed(std::string_view why) {
        stop();
        // A device asks every second; a desktop that cannot do it is not asked as often.
        next_try_ = clock::now() + 15s;
        if (!told_) BOOST_LOG(warning) << "Shared clipboard: " << why;
        told_ = true;
        return false;
      }

      bool start() {
        if (clock::now() < next_try_) return false;
        if (machine_host() && !environment_is("VIBEPOLLO_SESSION_ROLE", "desktop")) return failed("nobody is signed in to the desktop");
        const auto uid = session_uid();
        const auto suffix = random_hex(8);
        const auto token = random_hex(16);
        if (!uid || !suffix || !token) return failed("no session identity or randomness for the request");
        const std::string socket_name = std::string {socket_prefix} + *suffix;

        const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (listener < 0) return failed("socket: "s + std::strerror(errno));
        sockaddr_un address {};
        address.sun_family = AF_UNIX;
        // Abstract: the leading NUL, then the exact name with no terminator.
        std::memcpy(address.sun_path + 1, socket_name.data(), socket_name.size());
        const auto address_length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + socket_name.size());
        if (bind(listener, reinterpret_cast<sockaddr *>(&address), address_length) || listen(listener, 4)) {
          const auto why = "bind: "s + std::strerror(errno);
          close(listener);
          return failed(why);
        }
        child_ = spawn_helper(socket_name, *token);
        if (child_ <= 0) {
          const auto why = "could not start its helper: "s + std::strerror(errno);
          close(listener);
          return failed(why);
        }
        const auto deadline = clock::now() + 4s;
        int connection = -1;
        while (connection < 0 && clock::now() < deadline) {
          int status = 0;
          if (waitpid(child_, &status, WNOHANG) == child_) {
            child_ = -1;
            break;
          }
          if (!wait_for(listener, POLLIN, std::min(deadline, clock::now() + 100ms))) continue;
          connection = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
          if (connection < 0) continue;
          ucred peer {};
          socklen_t peer_size = sizeof(peer);
          // Anyone on this machine can reach an abstract socket; only the session user's helper knows the token.
          const std::string hello = "PDCL1 " + *token + "\n";
          std::string said(hello.size(), '\0');
          if (getsockopt(connection, SOL_SOCKET, SO_PEERCRED, &peer, &peer_size) || peer_size != sizeof(peer) || peer.uid != *uid ||
              !read_all(connection, said.data(), said.size(), clock::now() + 1s) || said != hello) {
            BOOST_LOG(warning) << "Shared clipboard: refused a connection from uid " << peer.uid;
            close(connection);
            connection = -1;
          }
        }
        close(listener);
        if (connection < 0) return failed("this desktop's clipboard could not be reached; copied text stays where it was copied");
        connection_ = connection;
        told_ = false;
        BOOST_LOG(info) << "Shared clipboard: connected to the desktop's clipboard";
        return true;
      }
    };

    helper_t &instance() {
      static helper_t helper;
      return helper;
    }
  }  // namespace

  std::string get() {
    auto &clipboard = instance();
    std::lock_guard lock {clipboard.mutex};
    std::string text;
    if (clipboard.ask('G', {}, text) == 'T') clipboard.last = std::move(text);
    return clipboard.last;
  }

  bool set(const std::string &text) {
    if (text.size() > max_text) return false;
    auto &clipboard = instance();
    std::lock_guard lock {clipboard.mutex};
    std::string nothing;
    if (clipboard.ask('S', text, nothing) != 'K') return false;
    clipboard.last = text;
    return true;
  }
}  // namespace platf::session_clipboard
#else
namespace platf::session_clipboard {
  std::string get() {
    return {};
  }

  bool set(const std::string &) {
    return false;
  }
}  // namespace platf::session_clipboard
#endif
