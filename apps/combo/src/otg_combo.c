#include "otg_combo.h"

#include <string.h>

#define NET_WAIT_MS 20u

static void net_lock(otg_combo_t* app) {
  (void)h2_pal_mutex_lock(app->runtime->sync, app->net_lock);
}

static void net_unlock(otg_combo_t* app) {
  (void)h2_pal_mutex_unlock(app->runtime->sync, app->net_lock);
}

static void net_wake(void* user) {
  otg_combo_t* app = user;
  (void)h2_pal_semaphore_give(app->runtime->sync, app->net_wake);
}

static bool net_queue_push(otg_combo_net_queue_t* q, const uint8_t* frame,
                           size_t len) {
  if (len == 0u || len > OTG_USB_ECM_MAX_FRAME_LEN || frame == NULL) {
    return false;
  }
  if (q->count >= OTG_COMBO_NET_QUEUE_DEPTH) {
    q->dropped_full++;
    return false;
  }
  otg_combo_frame_t* slot =
      &q->slots[(q->head + q->count) % OTG_COMBO_NET_QUEUE_DEPTH];
  slot->len = (uint16_t)len;
  memcpy(slot->data, frame, len);
  q->count++;
  return true;
}

static bool net_queue_pop(otg_combo_net_queue_t* q, uint8_t* out,
                          size_t* out_len) {
  if (q->count == 0u) return false;
  const otg_combo_frame_t* slot = &q->slots[q->head];
  memcpy(out, slot->data, slot->len);
  *out_len = slot->len;
  q->head = (q->head + 1u) % OTG_COMBO_NET_QUEUE_DEPTH;
  q->count--;
  return true;
}

/* ---- net sinks ---------------------------------------------------------- */

static void on_host_net_rx(void* user, const uint8_t* frame, size_t len) {
  otg_combo_t* app = user;
  net_lock(app);
  (void)net_queue_push(&app->from_host_q, frame, len);
  net_unlock(app);
  net_wake(app);
}

static void on_wifi_net_rx(void* user, const uint8_t* frame, size_t len) {
  otg_combo_t* app = user;
  net_lock(app);
  (void)net_queue_push(&app->from_wifi_q, frame, len);
  net_unlock(app);
  net_wake(app);
}

/* ---- wrapped control callbacks (inject LED/button status) --------------- */

static h2_pal_result_t ctrl_connect(void* user, const char* ssid,
                                    const char* psk) {
  otg_combo_t* app = user;
  if (app->radio_ctrl == NULL || app->radio_ctrl->connect == NULL) {
    return H2_PAL_ERR_UNSUPPORTED;
  }
  return app->radio_ctrl->connect(app->radio_ctrl->user, ssid, psk);
}

static h2_pal_result_t ctrl_disconnect(void* user) {
  otg_combo_t* app = user;
  if (app->radio_ctrl == NULL || app->radio_ctrl->disconnect == NULL) {
    return H2_PAL_ERR_UNSUPPORTED;
  }
  return app->radio_ctrl->disconnect(app->radio_ctrl->user);
}

static h2_pal_result_t ctrl_start_scan(void* user) {
  otg_combo_t* app = user;
  if (app->radio_ctrl == NULL || app->radio_ctrl->start_scan == NULL) {
    return H2_PAL_ERR_UNSUPPORTED;
  }
  return app->radio_ctrl->start_scan(app->radio_ctrl->user);
}

static size_t ctrl_get_scan_results(void* user, otg_wifi_scan_entry_t* out,
                                    size_t max_entries) {
  otg_combo_t* app = user;
  if (app->radio_ctrl == NULL || app->radio_ctrl->get_scan_results == NULL) {
    return 0u;
  }
  return app->radio_ctrl->get_scan_results(app->radio_ctrl->user, out,
                                           max_entries);
}

static void ctrl_get_status(void* user, otg_wifi_status_t* out) {
  otg_combo_t* app = user;
  memset(out, 0, sizeof(*out));
  if (app->radio_ctrl != NULL && app->radio_ctrl->get_status != NULL) {
    app->radio_ctrl->get_status(app->radio_ctrl->user, out);
  }
  out->led_mode = app->led_mode;
  out->button_pressed = app->button_last;
  out->button_presses = app->button_presses;
}

static void apply_led(otg_combo_t* app) {
  if (app->board_ops.set_led == NULL) return;
  bool on = false;
  if (app->led_mode == OTG_WIFI_LED_ON) {
    on = true;
  } else if (app->led_mode == OTG_WIFI_LED_OFF) {
    on = false;
  } else {
    otg_wifi_status_t st;
    ctrl_get_status(app, &st);
    if (st.link == OTG_WIFI_LINK_UP) {
      on = true;
    } else if (st.link == OTG_WIFI_LINK_CONNECTING ||
               otg_uac_mic_is_active(&app->mic)) {
      /* Slow blink while associating or streaming mic without Wi-Fi. */
      on = ((app->tick_count / 10u) & 1u) != 0u;
    }
  }
  app->board_ops.set_led(app->board_ops.user, on);
}

static h2_pal_result_t ctrl_set_led_mode(void* user, otg_wifi_led_mode_t mode) {
  otg_combo_t* app = user;
  app->led_mode = mode;
  apply_led(app);
  return H2_PAL_OK;
}

static void poll_board_io(otg_combo_t* app) {
  app->tick_count++;
  if (app->board_ops.read_button != NULL) {
    bool pressed = app->board_ops.read_button(app->board_ops.user);
    if (pressed && !app->button_last) {
      app->button_presses++;
    }
    app->button_last = pressed;
  }
  apply_led(app);
}

/* ---- lifecycle & pumps -------------------------------------------------- */

h2_pal_result_t otg_combo_init(otg_combo_t* app, const h2_runtime_t* runtime,
                               const uint8_t sta_mac[6]) {
  if (app == NULL || runtime == NULL) return H2_PAL_ERR_INVALID_ARG;
  memset(app, 0, sizeof(*app));
  app->runtime = runtime;
  app->led_mode = OTG_WIFI_LED_AUTO;

  h2_pal_result_t rc = otg_ble_init(&app->ble, runtime);
  if (rc != H2_PAL_OK) return rc;

  otg_uac_mic_init(&app->mic);

  app->wrapped_ctrl = (otg_wifi_ctrl_ops_t){
      .user = app,
      .connect = ctrl_connect,
      .disconnect = ctrl_disconnect,
      .start_scan = ctrl_start_scan,
      .get_scan_results = ctrl_get_scan_results,
      .get_status = ctrl_get_status,
      .set_led_mode = ctrl_set_led_mode,
  };
  otg_wifi_bridge_init(&app->wifi, sta_mac, NULL, NULL, &app->wrapped_ctrl);

  app->host_net_sink = (otg_net_sink_t){
      .user = app,
      .receive = on_host_net_rx,
      .writable = net_wake,
  };
  app->wifi_net_sink = (otg_net_sink_t){
      .user = app,
      .receive = on_wifi_net_rx,
      .writable = net_wake,
  };

  const h2_pal_mutex_config_t lock_cfg = {.name = "combo/net_q"};
  rc = h2_pal_mutex_create(runtime->sync, &lock_cfg, &app->net_lock);
  if (rc != H2_PAL_OK) {
    otg_ble_deinit(&app->ble);
    return rc;
  }

  const h2_pal_semaphore_config_t wake_cfg = {
      .name = "combo/net_wake",
      .initial_count = 0u,
      .max_count = 1u,
  };
  rc = h2_pal_semaphore_create(runtime->sync, &wake_cfg, &app->net_wake);
  if (rc != H2_PAL_OK) {
    (void)h2_pal_mutex_destroy(runtime->sync, app->net_lock);
    app->net_lock = NULL;
    otg_ble_deinit(&app->ble);
    return rc;
  }
  return H2_PAL_OK;
}

void otg_combo_deinit(otg_combo_t* app) {
  if (app == NULL || app->runtime == NULL) return;
  if (app->net_wake != NULL) {
    (void)h2_pal_semaphore_destroy(app->runtime->sync, app->net_wake);
  }
  if (app->net_lock != NULL) {
    (void)h2_pal_mutex_destroy(app->runtime->sync, app->net_lock);
  }
  otg_ble_deinit(&app->ble);
  memset(app, 0, sizeof(*app));
}

void otg_combo_attach_hci(otg_combo_t* app, const otg_hci_port_t* controller,
                          const otg_hci_port_t* host) {
  if (app == NULL) return;
  otg_ble_attach(&app->ble, controller, host);
}

void otg_combo_attach_net(otg_combo_t* app, const otg_net_port_t* host_tx,
                          const otg_net_port_t* wifi_tx,
                          const otg_wifi_ctrl_ops_t* radio_ctrl,
                          const otg_combo_board_ops_t* board_ops) {
  if (app == NULL) return;
  net_lock(app);
  app->wifi.host_tx = host_tx;
  app->wifi.wifi_tx = wifi_tx;
  app->radio_ctrl = radio_ctrl;
  if (board_ops != NULL) {
    app->board_ops = *board_ops;
  } else {
    memset(&app->board_ops, 0, sizeof(app->board_ops));
  }
  net_unlock(app);
  net_wake(app);
}

const otg_hci_sink_t* otg_combo_bt_controller_sink(otg_combo_t* app) {
  return app != NULL ? otg_ble_controller_sink(&app->ble) : NULL;
}

const otg_hci_sink_t* otg_combo_bt_host_sink(otg_combo_t* app) {
  return app != NULL ? otg_ble_host_sink(&app->ble) : NULL;
}

const otg_net_sink_t* otg_combo_net_host_sink(otg_combo_t* app) {
  return app != NULL ? &app->host_net_sink : NULL;
}

const otg_net_sink_t* otg_combo_net_wifi_sink(otg_combo_t* app) {
  return app != NULL ? &app->wifi_net_sink : NULL;
}

otg_uac_mic_t* otg_combo_mic(otg_combo_t* app) {
  return app != NULL ? &app->mic : NULL;
}

void otg_combo_pump_net(otg_combo_t* app) {
  if (app == NULL) return;
  size_t len = 0u;

  for (;;) {
    net_lock(app);
    bool got = net_queue_pop(&app->from_host_q, app->net_scratch, &len);
    net_unlock(app);
    if (!got) break;
    otg_wifi_bridge_on_host_frame(&app->wifi, app->net_scratch, len);
  }

  for (;;) {
    net_lock(app);
    bool got = net_queue_pop(&app->from_wifi_q, app->net_scratch, &len);
    net_unlock(app);
    if (!got) break;
    otg_wifi_bridge_on_wifi_frame(&app->wifi, app->net_scratch, len);
  }

  poll_board_io(app);
}

void otg_combo_run_hci(otg_combo_t* app) {
  if (app == NULL) return;
  otg_ble_run(&app->ble);
}

void otg_combo_run_net(otg_combo_t* app) {
  if (app == NULL) return;
  for (;;) {
    (void)h2_pal_semaphore_take(app->runtime->sync, app->net_wake, NET_WAIT_MS);
    otg_combo_pump_net(app);
  }
}
