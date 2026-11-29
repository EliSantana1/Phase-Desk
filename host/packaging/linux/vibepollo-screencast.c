/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Phase Desk Host: asks KWin, as the desktop user, for a screen cast of one output and hands
 * the host a PipeWire connection to it.
 *
 * Why the host takes its picture from KWin's screen cast and not from the display hardware:
 * the hardware image is the finished picture the screen shows, after KDE's brightness, idle
 * dimming and HDR transfer. On a screen whose brightness KDE sets by darkening the picture
 * (an OLED, or any screen in HDR mode) a client then saw the host's brightness slider. KWin
 * draws the cast separately, in plain sRGB, with none of the screen's settings
 * (KWin 6.8 src/plugins/screencast/screencastlayer.cpp: RenderTarget(m_buffer), whose colour
 * description defaults to sRGB). Measured on an Intel laptop (29/11/2026): average grey of the
 * cast 28.2 at brightness 100%, 29.3 at 20%, 29.9 at dimming 30%.
 *
 * The machine host runs as its own account, which neither KWin's Wayland socket nor the
 * desktop's PipeWire admits (vibepollo-machine-host). This helper, run as the desktop user by
 * the session broker ("screencast" request), does the two things that need that account:
 *   1. connects to KWin and asks for the output's cast (zkde_screencast_unstable_v1, pointer
 *      drawn in). KWin admits the request because of the desktop file that names this
 *      program with X-KDE-Wayland-Interfaces=zkde_screencast_unstable_v1;
 *   2. connects to the desktop's PipeWire socket.
 * It sends the PipeWire connection, the cast's node and the host's token over the abstract
 * socket the host made for this request, then holds the Wayland connection - the cast lives
 * as long as it does - until the host closes its end. It never handles a picture itself.
 *
 * Usage: vibepollo-screencast <output> <socket> <token>
 * Exit: 0 host closed the cast; 2 bad arguments; 3 no cast; 4 no PipeWire; 5 host unreachable;
 *       6 KWin ended the cast.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "zkde-screencast-unstable-v1.h"

#define MAX_OUTPUTS 32

struct output {
  struct wl_output *proxy;
  char name[64];
};

struct state {
  struct zkde_screencast_unstable_v1 *cast;
  struct output outputs[MAX_OUTPUTS];
  int output_count;
  bool created;
  bool ended;
  uint32_t node;
  uint64_t serial;
  bool have_serial;
};

static bool all_in(const char *value, size_t min, size_t max, const char *allowed) {
  const size_t length = value ? strlen(value) : 0;
  if (length < min || length > max) return false;
  return strspn(value, allowed) == length;
}

static const char hex[] = "0123456789abcdef";

/* The broker checks the same rules before it runs this; checked again so the helper never
 * depends on its caller for its own input. */
static bool arguments_are_safe(int argc, char **argv) {
  static const char socket_prefix[] = "phasedesk-cast-";
  return argc == 4 &&
         all_in(argv[1], 1, 63, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") &&
         !strncmp(argv[2], socket_prefix, sizeof(socket_prefix) - 1) &&
         all_in(argv[2] + sizeof(socket_prefix) - 1, 16, 16, hex) &&
         all_in(argv[3], 32, 32, hex);
}

static uint64_t now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t) now.tv_sec * 1000 + (uint64_t) now.tv_nsec / 1000000;
}

static void output_geometry(void *data, struct wl_output *proxy, int32_t x, int32_t y,
                            int32_t physical_width, int32_t physical_height, int32_t subpixel,
                            const char *make, const char *model, int32_t transform) {
  (void) data; (void) proxy; (void) x; (void) y; (void) physical_width; (void) physical_height;
  (void) subpixel; (void) make; (void) model; (void) transform;
}
static void output_mode(void *data, struct wl_output *proxy, uint32_t flags, int32_t width,
                        int32_t height, int32_t refresh) {
  (void) data; (void) proxy; (void) flags; (void) width; (void) height; (void) refresh;
}
static void output_done(void *data, struct wl_output *proxy) { (void) data; (void) proxy; }
static void output_scale(void *data, struct wl_output *proxy, int32_t factor) {
  (void) data; (void) proxy; (void) factor;
}
static void output_name(void *data, struct wl_output *proxy, const char *name) {
  struct state *state = data;
  for (int i = 0; i < state->output_count; ++i) {
    if (state->outputs[i].proxy == proxy) {
      snprintf(state->outputs[i].name, sizeof(state->outputs[i].name), "%s", name);
    }
  }
}
static void output_description(void *data, struct wl_output *proxy, const char *description) {
  (void) data; (void) proxy; (void) description;
}
static const struct wl_output_listener output_listener = {
  .geometry = output_geometry,
  .mode = output_mode,
  .done = output_done,
  .scale = output_scale,
  .name = output_name,
  .description = output_description,
};

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version) {
  struct state *state = data;
  if (!strcmp(interface, zkde_screencast_unstable_v1_interface.name) && !state->cast) {
    /* The serial event (a reuse-safe PipeWire object serial) arrived in a later version;
     * stream_output itself is in version 1. Same range as the host's own KWin backend. */
    state->cast = wl_registry_bind(registry, name, &zkde_screencast_unstable_v1_interface,
                                   version < 6 ? version : 6);
  } else if (!strcmp(interface, wl_output_interface.name) && version >= 4 &&
             state->output_count < MAX_OUTPUTS) {
    struct output *output = &state->outputs[state->output_count++];
    output->proxy = wl_registry_bind(registry, name, &wl_output_interface, 4);
    wl_output_add_listener(output->proxy, &output_listener, state);
  }
}
static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
  (void) data; (void) registry; (void) name;
}
static const struct wl_registry_listener registry_listener = {
  .global = registry_global,
  .global_remove = registry_global_remove,
};

static void stream_closed(void *data, struct zkde_screencast_stream_unstable_v1 *stream) {
  (void) stream;
  ((struct state *) data)->ended = true;
}
static void stream_created(void *data, struct zkde_screencast_stream_unstable_v1 *stream, uint32_t node) {
  (void) stream;
  struct state *state = data;
  state->node = node;
  state->created = true;
}
static void stream_failed(void *data, struct zkde_screencast_stream_unstable_v1 *stream, const char *error) {
  (void) stream;
  fprintf(stderr, "vibepollo-screencast: KWin refused the cast: %s\n", error ? error : "no reason given");
  ((struct state *) data)->ended = true;
}
static void stream_serial(void *data, struct zkde_screencast_stream_unstable_v1 *stream,
                          uint32_t serial_high, uint32_t serial_low) {
  (void) stream;
  struct state *state = data;
  state->serial = (uint64_t) serial_high << 32 | serial_low;
  state->have_serial = true;
}
static const struct zkde_screencast_stream_unstable_v1_listener stream_listener = {
  .closed = stream_closed,
  .created = stream_created,
  .failed = stream_failed,
  .serial = stream_serial,
};

static int connect_unix(const char *path, bool abstract, int type) {
  struct sockaddr_un address = {.sun_family = AF_UNIX};
  const size_t length = strlen(path);
  if (length + (abstract ? 1 : 0) >= sizeof(address.sun_path)) {
    errno = ENAMETOOLONG;
    return -1;
  }
  memcpy(address.sun_path + (abstract ? 1 : 0), path, length);
  /* One more byte either way: the leading NUL of an abstract name (whose length is exact,
   * no terminator), or a path's terminating NUL. */
  const socklen_t address_length = (socklen_t) (offsetof(struct sockaddr_un, sun_path) + length + 1);
  const int fd = socket(AF_UNIX, type | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  if (connect(fd, (const struct sockaddr *) &address, address_length)) {
    const int saved = errno;
    close(fd);
    errno = saved;
    return -1;
  }
  return fd;
}

/* The desktop user's PipeWire, as libpipewire finds it: PIPEWIRE_RUNTIME_DIR (the broker sets
 * it to the session's runtime directory), then XDG_RUNTIME_DIR; PIPEWIRE_REMOTE names the
 * socket when set, "pipewire-0" otherwise. */
static int connect_pipewire(void) {
  const char *directory = getenv("PIPEWIRE_RUNTIME_DIR");
  if (!directory || directory[0] != '/') directory = getenv("XDG_RUNTIME_DIR");
  if (!directory || directory[0] != '/') {
    errno = ENOENT;
    return -1;
  }
  const char *remote = getenv("PIPEWIRE_REMOTE");
  if (!remote || !remote[0] || strchr(remote, '/')) remote = "pipewire-0";
  char path[sizeof(((struct sockaddr_un *) 0)->sun_path)];
  if (snprintf(path, sizeof(path), "%s/%s", directory, remote) >= (int) sizeof(path)) {
    errno = ENAMETOOLONG;
    return -1;
  }
  return connect_unix(path, false, SOCK_STREAM);
}

static bool send_cast(int host, const char *token, const struct state *state, int pipewire) {
  char message[160];
  const int length = snprintf(message, sizeof(message), "PDSC1 %s %u %llu\n", token, state->node,
                              state->have_serial ? (unsigned long long) state->serial : 0ULL);
  if (length <= 0 || length >= (int) sizeof(message)) return false;
  union {
    struct cmsghdr align;
    unsigned char bytes[CMSG_SPACE(sizeof(int))];
  } control = {0};
  struct iovec vector = {.iov_base = message, .iov_len = (size_t) length};
  struct msghdr header = {
    .msg_iov = &vector,
    .msg_iovlen = 1,
    .msg_control = control.bytes,
    .msg_controllen = sizeof(control.bytes),
  };
  struct cmsghdr *descriptor = CMSG_FIRSTHDR(&header);
  descriptor->cmsg_level = SOL_SOCKET;
  descriptor->cmsg_type = SCM_RIGHTS;
  descriptor->cmsg_len = CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(descriptor), &pipewire, sizeof(int));
  ssize_t sent;
  do {
    sent = sendmsg(host, &header, MSG_NOSIGNAL);
  } while (sent < 0 && errno == EINTR);
  return sent == length;
}

int main(int argc, char **argv) {
  if (!arguments_are_safe(argc, argv)) {
    fprintf(stderr, "vibepollo-screencast: usage: vibepollo-screencast <output> <socket> <token>\n");
    return 2;
  }
  const char *wanted = argv[1];

  struct state state = {0};
  struct wl_display *display = wl_display_connect(NULL);
  if (!display) {
    fprintf(stderr, "vibepollo-screencast: cannot connect to the desktop's Wayland display: %s\n", strerror(errno));
    return 3;
  }
  struct wl_registry *registry = wl_display_get_registry(display);
  wl_registry_add_listener(registry, &registry_listener, &state);
  /* Globals, then each output's name. */
  if (wl_display_roundtrip(display) < 0 || wl_display_roundtrip(display) < 0) {
    fprintf(stderr, "vibepollo-screencast: the Wayland display stopped answering\n");
    return 3;
  }
  if (!state.cast) {
    fprintf(stderr, "vibepollo-screencast: KWin does not offer this program its screen cast "
                    "(missing desktop file with X-KDE-Wayland-Interfaces=zkde_screencast_unstable_v1?)\n");
    return 3;
  }
  struct wl_output *target = NULL;
  for (int i = 0; i < state.output_count; ++i) {
    if (!strcmp(state.outputs[i].name, wanted)) target = state.outputs[i].proxy;
  }
  if (!target) {
    fprintf(stderr, "vibepollo-screencast: KWin has no output named %s\n", wanted);
    return 3;
  }

  struct zkde_screencast_stream_unstable_v1 *stream =
    zkde_screencast_unstable_v1_stream_output(state.cast, target, ZKDE_SCREENCAST_UNSTABLE_V1_POINTER_EMBEDDED);
  zkde_screencast_stream_unstable_v1_add_listener(stream, &stream_listener, &state);

  /* created (with serial first on newer KWin), or failed. */
  const uint64_t deadline = now_ms() + 5000;
  while (!state.created && !state.ended) {
    if (wl_display_flush(display) < 0 && errno != EAGAIN) break;
    const uint64_t now = now_ms();
    if (now >= deadline) break;
    struct pollfd wayland = {.fd = wl_display_get_fd(display), .events = POLLIN};
    const int ready = poll(&wayland, 1, (int) (deadline - now));
    if (ready < 0 && errno != EINTR) break;
    if (ready > 0 && wl_display_dispatch(display) < 0) break;
  }
  if (!state.created) {
    if (!state.ended) fprintf(stderr, "vibepollo-screencast: KWin did not start the cast of %s within 5 s\n", wanted);
    return 3;
  }

  const int pipewire = connect_pipewire();
  if (pipewire < 0) {
    fprintf(stderr, "vibepollo-screencast: cannot connect to the desktop's PipeWire: %s\n", strerror(errno));
    return 4;
  }
  const int host = connect_unix(argv[2], true, SOCK_SEQPACKET);
  if (host < 0) {
    fprintf(stderr, "vibepollo-screencast: cannot reach the host: %s\n", strerror(errno));
    return 5;
  }
  if (!send_cast(host, argv[3], &state, pipewire)) {
    fprintf(stderr, "vibepollo-screencast: cannot hand the cast to the host: %s\n", strerror(errno));
    return 5;
  }
  close(pipewire);

  /* Hold the cast until the host closes its end (or KWin ends it). The host never writes:
   * readable means closed. */
  int status = 0;
  while (true) {
    if (wl_display_flush(display) < 0 && errno != EAGAIN) {
      status = 6;
      break;
    }
    struct pollfd watched[2] = {
      {.fd = host, .events = POLLIN},
      {.fd = wl_display_get_fd(display), .events = POLLIN},
    };
    const int ready = poll(watched, 2, -1);
    if (ready < 0) {
      if (errno == EINTR) continue;
      status = 6;
      break;
    }
    if (watched[0].revents) break;
    if (watched[1].revents & (POLLERR | POLLHUP)) {
      status = 6;
      break;
    }
    if ((watched[1].revents & POLLIN) && wl_display_dispatch(display) < 0) {
      status = 6;
      break;
    }
    if (state.ended) {
      fprintf(stderr, "vibepollo-screencast: KWin ended the cast of %s\n", wanted);
      status = 6;
      break;
    }
  }
  close(host);
  zkde_screencast_stream_unstable_v1_close(stream);
  wl_display_flush(display);
  wl_display_disconnect(display);
  return status;
}
