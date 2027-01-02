/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Phase Desk Host: the desktop's clipboard (text only) for the host.
 *
 * The machine host runs as its own account, which the desktop's Wayland socket does not admit,
 * so "Shared clipboard" needs a program that runs as the desktop user. The session broker
 * starts this one ("clipboard" request); a host that runs as the desktop user starts it itself.
 * It uses the data-control protocol, which KWin, wlroots, Hyprland, COSMIC and others offer
 * (ext-data-control-v1, or the older wlr-data-control-unstable-v1): reading and setting the
 * clipboard without a window and without the focus.
 *
 * It connects to the abstract socket the host made for it and says "PDCL1 <token>\n". Then the
 * host asks, one request at a time; every message is a letter, a length (4 bytes, little
 * endian) and that many bytes:
 *   G        what is in the clipboard?   ->  T <text> (empty: no text), F (could not be read)
 *   S <text> put this into the clipboard ->  K (done), F (not done)
 * The clipboard is read only when the host asks, which it does only for a device that is
 * allowed to read it and has a session open. A copied password that its program marks as
 * secret (KDE's and KeePassXC's x-kde-passwordManagerHint) is not handed over.
 *
 * Usage: vibepollo-clipboard <socket> <token>
 * Exit: 0 host gone; 2 bad arguments; 3 no Wayland display; 4 no data-control; 5 host unreachable;
 *       6 the desktop ended.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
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

#include "ext-data-control-v1.h"
#include "wlr-data-control-unstable-v1.h"

/* The client shares at most this much (HostClipboard::MaxBytes). */
#define MAX_TEXT (1024u * 1024u)
#define FRAME_HEADER 5u

/* Best first. */
static const char *const text_types[] = {
  "text/plain;charset=utf-8", "text/plain;charset=UTF-8", "UTF8_STRING", "text/plain", "STRING", "TEXT",
};
#define TEXT_TYPES (sizeof(text_types) / sizeof(text_types[0]))

struct state;

/* One of the two protocols; they differ in their names only. */
struct protocol {
  void (*open)(struct state *state);
  void (*receive)(void *offer, const char *type, int fd);
  void (*drop_offer)(void *offer);
  void *(*offer_text)(struct state *state);
  void (*drop_source)(void *source);
};

struct offer {
  void *proxy;
  int type; /* index into text_types, or -1 */
  bool secret;
  struct offer *next;
};

struct state {
  struct wl_display *display;
  struct wl_seat *seat;
  void *manager;
  void *device;
  const struct protocol *protocol;
  struct offer *offers; /* every offer not dropped yet */
  struct offer *current; /* the clipboard's, or NULL */
  void *source; /* ours, while the clipboard holds what the host put there */
  bool known; /* text is what the clipboard holds */
  bool finished;
  char *text;
  size_t length;
};

static uint64_t now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t) now.tv_sec * 1000 + (uint64_t) now.tv_nsec / 1000000;
}

/* Waits for a descriptor until the deadline; false when it is over. */
static bool wait_for(int fd, short events, uint64_t deadline) {
  for (;;) {
    const uint64_t now = now_ms();
    if (now >= deadline) return false;
    struct pollfd watched = {.fd = fd, .events = events};
    const int ready = poll(&watched, 1, (int) (deadline - now));
    if (ready > 0) return true;
    if (ready < 0 && errno != EINTR) return false;
  }
}

/* The descriptor is non-blocking. */
static bool write_all(int fd, const char *bytes, size_t length, uint64_t deadline) {
  while (length) {
    const ssize_t written = write(fd, bytes, length);
    if (written > 0) {
      bytes += written;
      length -= (size_t) written;
    } else if (written < 0 && errno == EINTR) {
      continue;
    } else if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      if (!wait_for(fd, POLLOUT, deadline)) return false;
    } else {
      return false;
    }
  }
  return true;
}

static void forget_text(struct state *state) {
  free(state->text);
  state->text = NULL;
  state->length = 0;
  state->known = false;
}

static void drop_offer(struct state *state, struct offer *offer) {
  if (!offer) return;
  for (struct offer **link = &state->offers; *link; link = &(*link)->next) {
    if (*link == offer) {
      *link = offer->next;
      break;
    }
  }
  if (state->current == offer) state->current = NULL;
  state->protocol->drop_offer(offer->proxy);
  free(offer);
}

static struct offer *find_offer(struct state *state, void *proxy) {
  for (struct offer *offer = state->offers; offer; offer = offer->next) {
    if (offer->proxy == proxy) return offer;
  }
  return NULL;
}

static void offer_type(struct offer *offer, const char *type) {
  if (!strcmp(type, "x-kde-passwordManagerHint")) offer->secret = true;
  for (int i = 0; i < (int) TEXT_TYPES; ++i) {
    if (!strcmp(type, text_types[i]) && (offer->type < 0 || i < offer->type)) offer->type = i;
  }
}

static struct offer *add_offer(struct state *state, void *proxy) {
  struct offer *offer = calloc(1, sizeof(*offer));
  if (!offer) abort();
  offer->proxy = proxy;
  offer->type = -1;
  offer->next = state->offers;
  state->offers = offer;
  return offer;
}

/* Another selection (or none). What the host put there itself comes back as an offer too. */
static void selection_changed(struct state *state, void *proxy) {
  struct offer *offer = proxy ? find_offer(state, proxy) : NULL;
  if (state->current && state->current != offer) drop_offer(state, state->current);
  state->current = offer;
  if (!state->source) forget_text(state);
}

static void send_text(struct state *state, void *source, int fd) {
  /* A program that asks and then does not read must not hold this one up for ever. */
  if (source == state->source && state->text) {
    (void) fcntl(fd, F_SETFL, O_NONBLOCK);
    (void) write_all(fd, state->text, state->length, now_ms() + 2000);
  }
  close(fd);
}

static void source_gone(struct state *state, void *source) {
  state->protocol->drop_source(source);
  if (source != state->source) return;
  state->source = NULL;
  forget_text(state);
}

#define CONCATENATE_(a, b) a##b
#define CONCATENATE(a, b) CONCATENATE_(a, b)

#define PREFIX ext_
#define N(name) CONCATENATE(PREFIX, name)
#define PROTOCOL ext_protocol
#include "vibepollo-clipboard-protocol.h"
#undef PROTOCOL
#undef N
#undef PREFIX

#define PREFIX zwlr_
#define N(name) CONCATENATE(PREFIX, name)
#define PROTOCOL wlr_protocol
#include "vibepollo-clipboard-protocol.h"
#undef PROTOCOL
#undef N
#undef PREFIX

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version) {
  struct state *state = data;
  (void) version;
  if (!strcmp(interface, wl_seat_interface.name) && !state->seat) {
    state->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
  } else if (!strcmp(interface, ext_data_control_manager_v1_interface.name)) {
    if (state->manager) zwlr_data_control_manager_v1_destroy(state->manager);
    state->manager = wl_registry_bind(registry, name, &ext_data_control_manager_v1_interface, 1);
    state->protocol = &ext_protocol;
  } else if (!strcmp(interface, zwlr_data_control_manager_v1_interface.name) && !state->manager) {
    state->manager = wl_registry_bind(registry, name, &zwlr_data_control_manager_v1_interface, 1);
    state->protocol = &wlr_protocol;
  }
}
static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
  (void) data;
  (void) registry;
  (void) name;
}
static const struct wl_registry_listener registry_listener = {
  .global = registry_global,
  .global_remove = registry_global_remove,
};

static bool read_clipboard(struct state *state) {
  if (state->known) return true;
  const struct offer *offer = state->current;
  if (!offer || offer->type < 0 || offer->secret) {
    forget_text(state);
    state->known = true; /* no text: an answer as well */
    return true;
  }
  int ends[2];
  if (pipe2(ends, O_CLOEXEC)) return false;
  state->protocol->receive(offer->proxy, text_types[offer->type], ends[1]);
  close(ends[1]);
  if (wl_display_flush(state->display) < 0 && errno != EAGAIN) {
    close(ends[0]);
    return false;
  }
  (void) fcntl(ends[0], F_SETFL, O_NONBLOCK);
  char *text = malloc(MAX_TEXT + 1);
  size_t length = 0;
  bool complete = false;
  const uint64_t deadline = now_ms() + 1200;
  while (text) {
    const ssize_t got = read(ends[0], text + length, MAX_TEXT + 1 - length);
    if (!got) {
      complete = true;
      break;
    }
    if (got > 0) {
      length += (size_t) got;
      if (length > MAX_TEXT) { /* too much to share: the same as no text */
        length = 0;
        complete = true;
        break;
      }
    } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
      if (!wait_for(ends[0], POLLIN, deadline)) break;
    } else if (errno != EINTR) {
      break;
    }
  }
  close(ends[0]);
  if (!complete) {
    free(text);
    return false;
  }
  forget_text(state);
  state->text = text;
  state->length = strnlen(text, length); /* some programs end it with a NUL */
  state->known = true;
  return true;
}

static bool set_clipboard(struct state *state, const char *bytes, size_t length) {
  char *text = malloc(length + 1);
  if (!text) return false;
  memcpy(text, bytes, length);
  text[length] = '\0';
  /* The source before this one is told it is over (source_gone). */
  void *source = state->protocol->offer_text(state);
  if (!source) {
    free(text);
    return false;
  }
  forget_text(state);
  state->source = source;
  state->text = text;
  state->length = length;
  state->known = true;
  return wl_display_roundtrip(state->display) >= 0;
}

static bool answer(int host, char letter, const char *bytes, size_t length) {
  const unsigned char header[FRAME_HEADER] = {
    (unsigned char) letter, (unsigned char) length, (unsigned char) (length >> 8),
    (unsigned char) (length >> 16), (unsigned char) (length >> 24),
  };
  const uint64_t deadline = now_ms() + 3000;
  return write_all(host, (const char *) header, sizeof(header), deadline) && write_all(host, bytes, length, deadline);
}

/* Takes whole requests out of the buffer; false when the host is to be left. */
static bool serve(struct state *state, int host, unsigned char *buffer, size_t *filled) {
  for (;;) {
    if (*filled < FRAME_HEADER) return true;
    const size_t length = (size_t) buffer[1] | (size_t) buffer[2] << 8 | (size_t) buffer[3] << 16 | (size_t) buffer[4] << 24;
    if (length > MAX_TEXT) return false;
    if (*filled < FRAME_HEADER + length) return true;
    bool served;
    if (buffer[0] == 'G' && !length) {
      served = read_clipboard(state) ? answer(host, 'T', state->text ? state->text : "", state->length) : answer(host, 'F', "", 0);
    } else if (buffer[0] == 'S') {
      served = answer(host, set_clipboard(state, (const char *) buffer + FRAME_HEADER, length) ? 'K' : 'F', "", 0);
    } else {
      return false;
    }
    if (!served) return false;
    *filled -= FRAME_HEADER + length;
    memmove(buffer, buffer + FRAME_HEADER + length, *filled);
  }
}

static bool all_hex(const char *value, size_t length) {
  return value && strlen(value) == length && strspn(value, "0123456789abcdef") == length;
}

/* The broker checks the same rules before it runs this. */
static bool arguments_are_safe(int argc, char **argv) {
  static const char socket_prefix[] = "phasedesk-clip-";
  return argc == 3 && !strncmp(argv[1], socket_prefix, sizeof(socket_prefix) - 1) &&
         all_hex(argv[1] + sizeof(socket_prefix) - 1, 16) && all_hex(argv[2], 32);
}

static int connect_host(const char *name) {
  struct sockaddr_un address = {.sun_family = AF_UNIX};
  const size_t length = strlen(name);
  memcpy(address.sun_path + 1, name, length);
  const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  if (connect(fd, (const struct sockaddr *) &address, (socklen_t) (offsetof(struct sockaddr_un, sun_path) + 1 + length))) {
    const int saved = errno;
    close(fd);
    errno = saved;
    return -1;
  }
  return fd;
}

int main(int argc, char **argv) {
  if (!arguments_are_safe(argc, argv)) {
    fprintf(stderr, "vibepollo-clipboard: usage: vibepollo-clipboard <socket> <token>\n");
    return 2;
  }
  signal(SIGPIPE, SIG_IGN);

  struct state state = {0};
  state.display = wl_display_connect(NULL);
  if (!state.display) {
    fprintf(stderr, "vibepollo-clipboard: cannot connect to the desktop's Wayland display: %s\n", strerror(errno));
    return 3;
  }
  struct wl_registry *registry = wl_display_get_registry(state.display);
  wl_registry_add_listener(registry, &registry_listener, &state);
  if (wl_display_roundtrip(state.display) < 0) return 3;
  if (!state.manager || !state.seat) {
    fprintf(stderr, "vibepollo-clipboard: this desktop does not let programs without a window use the clipboard (no data-control protocol)\n");
    return 4;
  }
  state.protocol->open(&state);
  /* What the clipboard holds now. */
  if (wl_display_roundtrip(state.display) < 0) return 3;

  const int host = connect_host(argv[1]);
  if (host < 0) {
    fprintf(stderr, "vibepollo-clipboard: cannot reach the host: %s\n", strerror(errno));
    return 5;
  }
  (void) fcntl(host, F_SETFL, O_NONBLOCK);
  char hello[64];
  const int hello_length = snprintf(hello, sizeof(hello), "PDCL1 %s\n", argv[2]);
  if (!write_all(host, hello, (size_t) hello_length, now_ms() + 2000)) return 5;

  unsigned char *buffer = malloc(FRAME_HEADER + MAX_TEXT);
  size_t filled = 0;
  if (!buffer) return 5;
  int status = 0;
  while (!state.finished) {
    while (wl_display_prepare_read(state.display)) {
      if (wl_display_dispatch_pending(state.display) < 0) break;
    }
    if (wl_display_flush(state.display) < 0 && errno != EAGAIN) {
      wl_display_cancel_read(state.display);
      status = 6;
      break;
    }
    struct pollfd watched[2] = {
      {.fd = wl_display_get_fd(state.display), .events = POLLIN},
      {.fd = host, .events = POLLIN},
    };
    const int ready = poll(watched, 2, -1);
    if (ready < 0 && errno != EINTR) {
      wl_display_cancel_read(state.display);
      status = 6;
      break;
    }
    if (ready > 0 && (watched[0].revents & POLLIN)) {
      if (wl_display_read_events(state.display) < 0) {
        status = 6;
        break;
      }
    } else {
      wl_display_cancel_read(state.display);
      if (ready > 0 && (watched[0].revents & (POLLERR | POLLHUP))) {
        status = 6;
        break;
      }
    }
    if (wl_display_dispatch_pending(state.display) < 0) {
      status = 6;
      break;
    }
    if (ready > 0 && watched[1].revents) {
      const ssize_t got = read(host, buffer + filled, FRAME_HEADER + MAX_TEXT - filled);
      if (!got || (got < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) break;
      if (got > 0) {
        filled += (size_t) got;
        if (!serve(&state, host, buffer, &filled)) break;
      }
    }
  }
  if (state.finished) status = 6;
  close(host);
  wl_display_flush(state.display);
  wl_display_disconnect(state.display);
  return status;
}
