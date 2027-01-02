/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Phase Desk Host: the part of vibepollo-clipboard.c that talks to the desktop. Included once
 * for each of the two data-control protocols, which differ in their prefix only: N() puts the
 * prefix in front of a name, PROTOCOL is the name of the table made here. No include guard.
 */

static void N(offer_offer)(void *data, struct N(data_control_offer_v1) *proxy, const char *type) {
  (void) proxy;
  offer_type(data, type);
}
static const struct N(data_control_offer_v1_listener) N(offer_listener) = {
  .offer = N(offer_offer),
};

static void N(device_data_offer)(void *data, struct N(data_control_device_v1) *device, struct N(data_control_offer_v1) *proxy) {
  (void) device;
  N(data_control_offer_v1_add_listener)(proxy, &N(offer_listener), add_offer(data, proxy));
}
static void N(device_selection)(void *data, struct N(data_control_device_v1) *device, struct N(data_control_offer_v1) *proxy) {
  (void) device;
  selection_changed(data, proxy);
}
static void N(device_finished)(void *data, struct N(data_control_device_v1) *device) {
  (void) device;
  ((struct state *) data)->finished = true;
}
/* What is only highlighted (middle click) is not the clipboard. */
static void N(device_primary_selection)(void *data, struct N(data_control_device_v1) *device, struct N(data_control_offer_v1) *proxy) {
  (void) device;
  struct state *state = data;
  struct offer *offer = proxy ? find_offer(state, proxy) : NULL;
  if (offer && offer != state->current) drop_offer(state, offer);
}
static const struct N(data_control_device_v1_listener) N(device_listener) = {
  .data_offer = N(device_data_offer),
  .selection = N(device_selection),
  .finished = N(device_finished),
  .primary_selection = N(device_primary_selection),
};

static void N(source_send)(void *data, struct N(data_control_source_v1) *source, const char *type, int32_t fd) {
  (void) type;
  send_text(data, source, fd);
}
static void N(source_cancelled)(void *data, struct N(data_control_source_v1) *source) {
  source_gone(data, source);
}
static const struct N(data_control_source_v1_listener) N(source_listener) = {
  .send = N(source_send),
  .cancelled = N(source_cancelled),
};

static void N(open)(struct state *state) {
  struct N(data_control_device_v1) *device = N(data_control_manager_v1_get_data_device)(state->manager, state->seat);
  N(data_control_device_v1_add_listener)(device, &N(device_listener), state);
  state->device = device;
}
static void N(receive)(void *offer, const char *type, int fd) {
  N(data_control_offer_v1_receive)(offer, type, fd);
}
static void N(drop_offer)(void *offer) {
  N(data_control_offer_v1_destroy)(offer);
}
static void *N(offer_text)(struct state *state) {
  struct N(data_control_source_v1) *source = N(data_control_manager_v1_create_data_source)(state->manager);
  if (!source) return NULL;
  N(data_control_source_v1_add_listener)(source, &N(source_listener), state);
  for (size_t i = 0; i < TEXT_TYPES; ++i) N(data_control_source_v1_offer)(source, text_types[i]);
  N(data_control_device_v1_set_selection)(state->device, source);
  return source;
}
static void N(drop_source)(void *source) {
  N(data_control_source_v1_destroy)(source);
}

static const struct protocol PROTOCOL = {
  .open = N(open),
  .receive = N(receive),
  .drop_offer = N(drop_offer),
  .offer_text = N(offer_text),
  .drop_source = N(drop_source),
};
