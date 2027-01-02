#define _GNU_SOURCE

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <wayland-client.h>

#include "dpms.h"
#include "plasma-window-management.h"
#include "wlr-foreign-toplevel-management-unstable-v1.h"
#include "xdg-output-unstable-v1.h"

#define MAX_OUTPUTS 64
#define MAX_OUTPUT_NAME 127

struct observed_output {
  struct observer *observer;
  uint32_t registry_name;
  struct wl_list link;
  struct wl_output *output;
  struct org_kde_kwin_dpms *dpms;
  struct zxdg_output_v1 *logical;
  char *name;
  unsigned mode;
  bool mode_known;
  bool supported;
  bool support_known;
  bool layout_changed;
  int32_t x, y, width, height, refresh, scale, transform;
  int32_t logical_x, logical_y, logical_width, logical_height;
};

struct observer {
  struct wl_display *display;
  struct wl_registry *registry;
  struct org_kde_kwin_dpms_manager *manager;
  struct zxdg_output_manager_v1 *logical_manager;
  struct wl_list outputs;
  unsigned output_count;
  bool failed;
  bool watch;
  bool ready;
};

static void dpms_supported(void *data, struct org_kde_kwin_dpms *dpms, uint32_t supported) {
  (void) dpms;
  struct observed_output *output = data;
  output->support_known = true;
  output->supported = supported != 0;
}

static void dpms_mode(void *data, struct org_kde_kwin_dpms *dpms, uint32_t mode) {
  (void) dpms;
  struct observed_output *output = data;
  output->mode_known = true;
  output->mode = mode;
}

static void emit_if_known(struct observed_output *output) {
  if (!output->name || !output->support_known || !output->mode_known) return;
  if (printf("%s%s\t%u\t%u\n", output->observer->watch ? "S\t" : "", output->name,
             output->supported ? 1u : 0u, output->mode) < 0 || fflush(stdout)) {
    // A closed consumer is an ordinary cancellation path.
    _exit(0);
  }
}

static void dpms_done(void *data, struct org_kde_kwin_dpms *dpms) {
  (void) dpms;
  emit_if_known(data);
}

static const struct org_kde_kwin_dpms_listener dpms_listener = {
  .supported = dpms_supported,
  .mode = dpms_mode,
  .done = dpms_done,
};

static void output_geometry(void *data, struct wl_output *output, int32_t x, int32_t y,
                            int32_t physical_width, int32_t physical_height, int32_t subpixel,
                            const char *make, const char *model, int32_t transform) {
  (void) output; (void) physical_width;
  (void) physical_height; (void) subpixel; (void) make; (void) model;
  struct observed_output *observed = data;
  observed->layout_changed |= observed->x != x || observed->y != y || observed->transform != transform;
  observed->x = x; observed->y = y; observed->transform = transform;
}

static void output_mode(void *data, struct wl_output *output, uint32_t flags,
                        int32_t width, int32_t height, int32_t refresh) {
  (void) output;
  if (!(flags & WL_OUTPUT_MODE_CURRENT)) return;
  struct observed_output *observed = data;
  observed->layout_changed |= observed->width != width || observed->height != height || observed->refresh != refresh;
  observed->width = width; observed->height = height; observed->refresh = refresh;
}

static void output_done(void *data, struct wl_output *output) {
  (void) output;
  struct observed_output *observed = data;
  if (observed->observer->watch && observed->observer->ready && observed->layout_changed && observed->name) {
    if (printf("T\t%s\n", observed->name) < 0 || fflush(stdout)) _exit(0);
  }
  observed->layout_changed = false;
}

static void output_scale(void *data, struct wl_output *output, int32_t factor) {
  (void) output;
  struct observed_output *observed = data;
  observed->layout_changed |= observed->scale != factor;
  observed->scale = factor;
}

// wl_output only tells whole scale factors (125 % and 150 % both as 2); the size on the
// desktop shows every change of scaling. wl_output's "done" closes these events too.
static void logical_position(void *data, struct zxdg_output_v1 *logical, int32_t x, int32_t y) {
  (void) logical;
  struct observed_output *observed = data;
  observed->layout_changed |= observed->logical_x != x || observed->logical_y != y;
  observed->logical_x = x; observed->logical_y = y;
}

static void logical_size(void *data, struct zxdg_output_v1 *logical, int32_t width, int32_t height) {
  (void) logical;
  struct observed_output *observed = data;
  observed->layout_changed |= observed->logical_width != width || observed->logical_height != height;
  observed->logical_width = width; observed->logical_height = height;
}

static void logical_done(void *data, struct zxdg_output_v1 *logical) { (void) data; (void) logical; }
static void logical_text(void *data, struct zxdg_output_v1 *logical, const char *text) {
  (void) data; (void) logical; (void) text;
}

static const struct zxdg_output_v1_listener logical_listener = {
  .logical_position = logical_position,
  .logical_size = logical_size,
  .done = logical_done,
  .name = logical_text,
  .description = logical_text,
};

static void attach_logical(struct observer *observer, struct observed_output *output) {
  if (!observer->watch || !observer->logical_manager || !output->output || output->logical) return;
  output->logical = zxdg_output_manager_v1_get_xdg_output(observer->logical_manager, output->output);
  if (!output->logical || zxdg_output_v1_add_listener(output->logical, &logical_listener, output)) {
    observer->failed = true;
  }
}

static void attach_dpms(struct observer *observer, struct observed_output *output) {
  if (!observer->manager || !output->output || output->dpms) return;
  output->dpms = org_kde_kwin_dpms_manager_get(observer->manager, output->output);
  if (!output->dpms || org_kde_kwin_dpms_add_listener(output->dpms, &dpms_listener, output)) {
    observer->failed = true;
  }
}

static void output_name(void *data, struct wl_output *output, const char *name) {
  (void) output;
  struct observed_output *observed = data;
  if (!name || !*name || strlen(name) > MAX_OUTPUT_NAME ||
      strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-") != strlen(name)) return;
  char *copy = strdup(name ? name : "");
  if (!copy) return;
  free(observed->name);
  observed->name = copy;
  observed->layout_changed = true;
  emit_if_known(observed);
}

static void output_description(void *data, struct wl_output *output, const char *description) {
  (void) data; (void) output; (void) description;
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
  struct observer *observer = data;
  if (!strcmp(interface, org_kde_kwin_dpms_manager_interface.name) && !observer->manager) {
    observer->manager = wl_registry_bind(registry, name,
      &org_kde_kwin_dpms_manager_interface,
      version < 1 ? version : 1);
    if (!observer->manager) observer->failed = true;
    struct observed_output *output;
    wl_list_for_each(output, &observer->outputs, link) attach_dpms(observer, output);
    return;
  }
  if (!strcmp(interface, zxdg_output_manager_v1_interface.name) && version >= 3 && !observer->logical_manager) {
    observer->logical_manager = wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, 3);
    if (!observer->logical_manager) observer->failed = true;
    struct observed_output *output;
    wl_list_for_each(output, &observer->outputs, link) attach_logical(observer, output);
    return;
  }
  if (strcmp(interface, wl_output_interface.name) || version < 4) return;
  if (observer->output_count >= MAX_OUTPUTS) {
    observer->failed = true;
    return;
  }
  struct observed_output *output = calloc(1, sizeof(*output));
  if (!output) {
    observer->failed = true;
    return;
  }
  wl_list_init(&output->link);
  output->observer = observer;
  output->registry_name = name;
  ++observer->output_count;
  wl_list_insert(observer->outputs.prev, &output->link);
  output->output = wl_registry_bind(registry, name, &wl_output_interface, 4);
  if (!output->output || wl_output_add_listener(output->output, &output_listener, output)) {
    observer->failed = true;
    return;
  }
  attach_dpms(observer, output);
  attach_logical(observer, output);
}

static void registry_remove(void *data, struct wl_registry *registry, uint32_t name) {
  (void) registry;
  struct observer *observer = data;
  struct observed_output *output, *temporary;
  wl_list_for_each_safe(output, temporary, &observer->outputs, link) {
    if (output->registry_name != name) continue;
    if (observer->watch && observer->ready && output->name) {
      if (printf("T\t%s\n", output->name) < 0 || fflush(stdout)) _exit(0);
    }
    wl_list_remove(&output->link);
    if (output->dpms) org_kde_kwin_dpms_release(output->dpms);
    if (output->logical) zxdg_output_v1_destroy(output->logical);
    if (output->output) wl_output_destroy(output->output);
    free(output->name);
    free(output);
    --observer->output_count;
  }
}

static const struct wl_registry_listener registry_listener = {
  .global = registry_global,
  .global_remove = registry_remove,
};

static void destroy_observer(struct observer *observer) {
  struct observed_output *output, *temporary;
  wl_list_for_each_safe(output, temporary, &observer->outputs, link) {
    wl_list_remove(&output->link);
    if (output->dpms) org_kde_kwin_dpms_release(output->dpms);
    if (output->logical) zxdg_output_v1_destroy(output->logical);
    if (output->output) wl_output_destroy(output->output);
    free(output->name);
    free(output);
  }
  if (observer->logical_manager) zxdg_output_manager_v1_destroy(observer->logical_manager);
  if (observer->manager) wl_proxy_destroy((struct wl_proxy *) observer->manager);
  if (observer->registry) wl_registry_destroy(observer->registry);
  if (observer->display) wl_display_disconnect(observer->display);
}

/*
 * Phase Desk Host: --windows reports, read-only, whether the active window is fullscreen,
 * for the client's automatic mouse mode (a fullscreen app that hides the pointer needs
 * captured mode; any other window keeps remote desktop mode). It reads the window list a
 * desktop publishes to taskbars and docks: KDE's org_kde_plasma_window_management, or
 * wlroots desktops' zwlr_foreign_toplevel_manager_v1. It sends no requests that change
 * anything. Output: "READY", then "F\t1" / "F\t0" whenever the answer changes; "NONE" and
 * exit when the desktop publishes neither list.
 */
#define MAX_WINDOWS 512

struct watched_window {
  struct window_watch *watch;
  struct wl_list link;
  struct org_kde_plasma_window *plasma;
  struct zwlr_foreign_toplevel_handle_v1 *wlr;
  bool active, fullscreen;
  bool pending_active, pending_fullscreen;   // wlroots: applied on done
};

struct window_watch {
  struct wl_display *display;
  struct wl_registry *registry;
  struct org_kde_plasma_window_management *plasma;
  struct zwlr_foreign_toplevel_manager_v1 *wlr;
  struct wl_list windows;
  unsigned count;
  int reported;   // -1: nothing reported yet
  bool ready, failed;
};

static void window_report(struct window_watch *watch) {
  if (!watch->ready) return;
  int fullscreen = 0;
  struct watched_window *window;
  wl_list_for_each(window, &watch->windows, link) {
    if (window->active && window->fullscreen) fullscreen = 1;
  }
  if (fullscreen == watch->reported) return;
  watch->reported = fullscreen;
  if (printf("F\t%d\n", fullscreen) < 0 || fflush(stdout)) _exit(0);
}

static struct watched_window *window_add(struct window_watch *watch) {
  if (watch->count >= MAX_WINDOWS) return NULL;
  struct watched_window *window = calloc(1, sizeof(*window));
  if (!window) return NULL;
  window->watch = watch;
  wl_list_insert(&watch->windows, &window->link);
  ++watch->count;
  return window;
}

static void window_remove(struct watched_window *window) {
  struct window_watch *watch = window->watch;
  wl_list_remove(&window->link);
  if (window->plasma) org_kde_plasma_window_destroy(window->plasma);
  if (window->wlr) zwlr_foreign_toplevel_handle_v1_destroy(window->wlr);
  free(window);
  --watch->count;
  window_report(watch);
}

// KDE's window list.
static void plasma_state(void *data, struct org_kde_plasma_window *w, uint32_t flags) {
  (void) w;
  struct watched_window *window = data;
  window->active = flags & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_ACTIVE;
  window->fullscreen = flags & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_FULLSCREEN;
  window_report(window->watch);
}
static void plasma_unmapped(void *data, struct org_kde_plasma_window *w) { (void) w; window_remove(data); }
static void plasma_str(void *data, struct org_kde_plasma_window *w, const char *s) { (void) data; (void) w; (void) s; }
static void plasma_int(void *data, struct org_kde_plasma_window *w, int32_t n) { (void) data; (void) w; (void) n; }
static void plasma_uint(void *data, struct org_kde_plasma_window *w, uint32_t n) { (void) data; (void) w; (void) n; }
static void plasma_none(void *data, struct org_kde_plasma_window *w) { (void) data; (void) w; }
static void plasma_parent(void *data, struct org_kde_plasma_window *w, struct org_kde_plasma_window *p) {
  (void) data; (void) w; (void) p;
}
static void plasma_rect(void *data, struct org_kde_plasma_window *w, int32_t x, int32_t y, uint32_t a, uint32_t b) {
  (void) data; (void) w; (void) x; (void) y; (void) a; (void) b;
}
static void plasma_menu(void *data, struct org_kde_plasma_window *w, const char *a, const char *b) {
  (void) data; (void) w; (void) a; (void) b;
}
static const struct org_kde_plasma_window_listener plasma_window_listener = {
  .title_changed = plasma_str, .app_id_changed = plasma_str, .state_changed = plasma_state,
  .virtual_desktop_changed = plasma_int, .themed_icon_name_changed = plasma_str,
  .unmapped = plasma_unmapped, .initial_state = plasma_none, .parent_window = plasma_parent,
  .geometry = plasma_rect, .icon_changed = plasma_none, .pid_changed = plasma_uint,
  .virtual_desktop_entered = plasma_str, .virtual_desktop_left = plasma_str,
  .application_menu = plasma_menu, .activity_entered = plasma_str, .activity_left = plasma_str,
  .resource_name_changed = plasma_str,
#ifdef ORG_KDE_PLASMA_WINDOW_CLIENT_GEOMETRY_SINCE_VERSION
  .client_geometry = plasma_rect,
#endif
};
static void plasma_show_desktop(void *data, struct org_kde_plasma_window_management *m, uint32_t s) {
  (void) data; (void) m; (void) s;
}
static void plasma_window(void *data, struct org_kde_plasma_window_management *m, uint32_t id) {
  (void) data; (void) m; (void) id;   // window_with_uuid carries the same windows
}
static void plasma_order(void *data, struct org_kde_plasma_window_management *m, struct wl_array *o) {
  (void) data; (void) m; (void) o;
}
static void plasma_order_uuid(void *data, struct org_kde_plasma_window_management *m, const char *o) {
  (void) data; (void) m; (void) o;
}
static void plasma_window_uuid(void *data, struct org_kde_plasma_window_management *m, uint32_t id, const char *uuid) {
  (void) id;
  struct window_watch *watch = data;
  struct watched_window *window = window_add(watch);
  if (!window) return;
  window->plasma = org_kde_plasma_window_management_get_window_by_uuid(m, uuid);
  if (!window->plasma || org_kde_plasma_window_add_listener(window->plasma, &plasma_window_listener, window)) {
    watch->failed = true;
  }
}
static const struct org_kde_plasma_window_management_listener plasma_management_listener = {
  .show_desktop_changed = plasma_show_desktop, .window = plasma_window,
  .stacking_order_changed = plasma_order, .stacking_order_uuid_changed = plasma_order_uuid,
  .window_with_uuid = plasma_window_uuid,
};

// wlroots desktops' toplevel list.
static void wlr_str(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *s) { (void) data; (void) h; (void) s; }
static void wlr_output(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
  (void) data; (void) h; (void) o;
}
static void wlr_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *states) {
  (void) h;
  struct watched_window *window = data;
  window->pending_active = window->pending_fullscreen = false;
  uint32_t *state;
  wl_array_for_each(state, states) {
    if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) window->pending_active = true;
    if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN) window->pending_fullscreen = true;
  }
}
static void wlr_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
  (void) h;
  struct watched_window *window = data;
  window->active = window->pending_active;
  window->fullscreen = window->pending_fullscreen;
  window_report(window->watch);
}
static void wlr_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) { (void) h; window_remove(data); }
static void wlr_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *p) {
  (void) data; (void) h; (void) p;
}
static const struct zwlr_foreign_toplevel_handle_v1_listener wlr_handle_listener = {
  .title = wlr_str, .app_id = wlr_str, .output_enter = wlr_output, .output_leave = wlr_output,
  .state = wlr_state, .done = wlr_done, .closed = wlr_closed, .parent = wlr_parent,
};
static void wlr_toplevel(void *data, struct zwlr_foreign_toplevel_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h) {
  (void) m;
  struct window_watch *watch = data;
  struct watched_window *window = window_add(watch);
  if (!window) {
    zwlr_foreign_toplevel_handle_v1_destroy(h);
    return;
  }
  window->wlr = h;
  if (zwlr_foreign_toplevel_handle_v1_add_listener(h, &wlr_handle_listener, window)) watch->failed = true;
}
static void wlr_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *m) {
  (void) m;
  ((struct window_watch *) data)->failed = true;
}
static const struct zwlr_foreign_toplevel_manager_v1_listener wlr_manager_listener = {
  .toplevel = wlr_toplevel, .finished = wlr_finished,
};

static void window_global(void *data, struct wl_registry *registry, uint32_t name,
                          const char *interface, uint32_t version) {
  struct window_watch *watch = data;
  if (!strcmp(interface, org_kde_plasma_window_management_interface.name) && !watch->plasma && !watch->wlr &&
      version >= 13) {   // window_with_uuid / get_window_by_uuid
    watch->plasma = wl_registry_bind(registry, name, &org_kde_plasma_window_management_interface,
                                     version < 16 ? version : 16);
    if (!watch->plasma ||
        org_kde_plasma_window_management_add_listener(watch->plasma, &plasma_management_listener, watch)) {
      watch->failed = true;
    }
  } else if (!strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) && !watch->plasma && !watch->wlr &&
             version >= 2) {   // the fullscreen state
    watch->wlr = wl_registry_bind(registry, name, &zwlr_foreign_toplevel_manager_v1_interface,
                                  version < 3 ? version : 3);
    if (!watch->wlr || zwlr_foreign_toplevel_manager_v1_add_listener(watch->wlr, &wlr_manager_listener, watch)) {
      watch->failed = true;
    }
  }
}
static void window_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
  (void) data; (void) registry; (void) name;
}
static const struct wl_registry_listener window_registry_listener = {
  .global = window_global, .global_remove = window_global_remove,
};

static int run_window_watch(void) {
  struct window_watch watch = {.reported = -1};
  wl_list_init(&watch.windows);
  watch.display = wl_display_connect(NULL);
  if (!watch.display) {
    if (puts("NONE") == EOF) _exit(0);
    return 0;
  }
  watch.registry = wl_display_get_registry(watch.display);
  if (!watch.registry || wl_registry_add_listener(watch.registry, &window_registry_listener, &watch) ||
      wl_display_roundtrip(watch.display) < 0 || watch.failed || (!watch.plasma && !watch.wlr)) {
    if (puts("NONE") == EOF) _exit(0);
    wl_display_disconnect(watch.display);
    return 0;
  }
  // The window list and each window's state arrive in the next roundtrips.
  if (wl_display_roundtrip(watch.display) < 0 || wl_display_roundtrip(watch.display) < 0 || watch.failed) {
    wl_display_disconnect(watch.display);
    return 0;
  }
  alarm(0);
  watch.ready = true;
  if (puts("READY") == EOF || fflush(stdout)) _exit(0);
  window_report(&watch);
  while (!watch.failed && wl_display_dispatch(watch.display) >= 0) {}
  wl_display_disconnect(watch.display);
  return 0;
}

int main(int argc, char **argv) {
  const bool watch = argc == 2 && !strcmp(argv[1], "--watch");
  const bool windows = argc == 2 && !strcmp(argv[1], "--windows");
  if ((argc != 1 && !watch && !windows) || getuid() == 0 || geteuid() != getuid() || getegid() != getgid() ||
      prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
      prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) return 126;
  if (windows) {
    alarm(4);
    return run_window_watch();
  }
  alarm(4);
  struct observer observer = {.watch = watch};
  wl_list_init(&observer.outputs);
  observer.display = wl_display_connect(NULL);
  if (!observer.display) return 0; // Unsupported/unavailable session: caller treats it as unknown.
  observer.registry = wl_display_get_registry(observer.display);
  if (!observer.registry || wl_registry_add_listener(observer.registry, &registry_listener, &observer) ||
      wl_display_roundtrip(observer.display) < 0 || observer.failed || (!observer.manager && !watch)) {
    destroy_observer(&observer);
    return 0;
  }
  struct observed_output *output;
  wl_list_for_each(output, &observer.outputs, link) attach_dpms(&observer, output);
  if (wl_display_roundtrip(observer.display) < 0 || observer.failed) {
    destroy_observer(&observer);
    return 0;
  }
  alarm(0);
  // One subscription remains idle between compositor events. Its initial
  // state only seeds the host baseline; it is not a monitor wake.
  if (watch) {
    observer.ready = true;
    if (puts("READY") == EOF || fflush(stdout)) _exit(0);
    while (!observer.failed && wl_display_dispatch(observer.display) >= 0) {}
  }
  // DPMS events are observations only. The helper sends no set request.
  destroy_observer(&observer);
  return 0;
}
