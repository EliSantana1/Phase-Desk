#pragma once

#include "vibepollo-touch-map-policy.h"
#include <gio/gio.h>

// Flat pointer acceleration for the host's relative virtual mouse. The client sends movement
// it has already accelerated (as its own cursor moves); a second curve here would distort it.
// Only the host's own device is ever changed: vendor/product, name and node must all match.
static int pointer_flat_device(GDBusConnection *bus, const char *owner, const char *node) {
  char path[96];
  g_snprintf(path, sizeof(path), "/org/kde/KWin/InputDevice/%s", node);
  GVariant *reply = g_dbus_connection_call_sync(
    bus, owner, path, "org.freedesktop.DBus.Properties", "GetAll",
    g_variant_new("(s)", "org.kde.KWin.InputDevice"), G_VARIANT_TYPE("(a{sv})"),
    G_DBUS_CALL_FLAGS_NO_AUTO_START, 200, NULL, NULL);
  if (!reply) return 1;  // The new uinput device may not be registered yet.
  GVariant *properties;
  g_variant_get(reply, "(@a{sv})", &properties);
  guint vendor = 0, product = 0;
  gboolean pointer = FALSE, flat = FALSE, supported = FALSE;
  const char *name = NULL, *sysname = NULL;
  const bool ours = g_variant_lookup(properties, "vendor", "u", &vendor) && vendor == 0xBEEF &&
    g_variant_lookup(properties, "product", "u", &product) && product == 0xDEAD &&
    g_variant_lookup(properties, "pointer", "b", &pointer) && pointer &&
    g_variant_lookup(properties, "sysName", "&s", &sysname) && !strcmp(sysname, node) &&
    g_variant_lookup(properties, "name", "&s", &name) &&
    (!strcmp(name, "Mouse passthrough") || g_str_has_prefix(name, "Mouse passthrough (seat"));
  g_variant_lookup(properties, "supportsPointerAccelerationProfileFlat", "b", &supported);
  g_variant_lookup(properties, "pointerAccelerationProfileFlat", "b", &flat);
  g_variant_unref(properties);
  g_variant_unref(reply);
  if (!ours) return 126;  // Never change a physical input device (or the absolute one).
  if (!supported) return 3;
  if (flat) return 0;
  reply = g_dbus_connection_call_sync(
    bus, owner, path, "org.freedesktop.DBus.Properties", "Set",
    g_variant_new("(ssv)", "org.kde.KWin.InputDevice", "pointerAccelerationProfileFlat", g_variant_new_boolean(TRUE)),
    G_VARIANT_TYPE("()"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 200, NULL, NULL);
  if (!reply) return 1;
  g_variant_unref(reply);
  reply = g_dbus_connection_call_sync(
    bus, owner, path, "org.freedesktop.DBus.Properties", "Get",
    g_variant_new("(ss)", "org.kde.KWin.InputDevice", "pointerAccelerationProfileFlat"), G_VARIANT_TYPE("(v)"),
    G_DBUS_CALL_FLAGS_NO_AUTO_START, 200, NULL, NULL);
  if (!reply) return 1;
  GVariant *value;
  g_variant_get(reply, "(v)", &value);
  const bool done = g_variant_is_of_type(value, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(value);
  g_variant_unref(value);
  g_variant_unref(reply);
  return done ? 0 : 1;
}

static int pointer_flat_run(const char *node) {
  if (!touch_map_arguments_are_safe(node, "pointer")) return 126;
  GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
  if (!bus) return 1;
  GVariant *has = g_dbus_connection_call_sync(
    bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
    g_variant_new("(s)", "org.kde.KWin"), G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, 200, NULL, NULL);
  gboolean available = FALSE;
  const bool queried = has != NULL;
  if (has) {
    g_variant_get(has, "(b)", &available);
    g_variant_unref(has);
  }
  if (!available) {
    g_object_unref(bus);
    return queried ? 3 : 1;  // Another compositor: its own pointer handling stays.
  }
  const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
  int result = 1;
  do {
    // Pin validation, mutation and readback to one compositor instance.
    GVariant *owner = g_dbus_connection_call_sync(
      bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner",
      g_variant_new("(s)", "org.kde.KWin"), G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE, 200, NULL, NULL);
    if (owner) {
      const char *unique = NULL;
      g_variant_get(owner, "(&s)", &unique);
      result = pointer_flat_device(bus, unique, node);
      g_variant_unref(owner);
    }
    if (result != 1) break;
    g_usleep(50000);
  } while (g_get_monotonic_time() < deadline);
  g_object_unref(bus);
  return result;
}
