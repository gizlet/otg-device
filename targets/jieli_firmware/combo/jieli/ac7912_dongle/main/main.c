#include "app_config.h"
#include "generic/printf.h"

#include "os/h2_pal_log.h"
#include "otg_ac7912_dongle_board.h"
#include "otg_ac7912_dongle_pins.h"
#include "otg_combo.h"
#include "otg_jieli_amic.h"
#include "otg_jieli_btctrler.h"
#include "otg_jieli_husb_combo.h"
#include "otg_jieli_wifi_l2.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static const char* kTag = "combo";

static h2_runtime_t* s_runtime;
static otg_combo_t s_app;

static void board_set_led(void* user, bool on) {
  (void)user;
  otg_ac7912_dongle_set_led(on);
}

static bool board_read_button(void* user) {
  (void)user;
  return otg_ac7912_dongle_button_pressed();
}

static void on_mic_streaming_isr(void* user, bool active) {
  (void)user;
  otg_jieli_amic_request_streaming(active);
}

static bool hci_can_accept_cb(void* user, otg_hci_type_t type) {
  (void)user;
  size_t free_slots = otg_ble_to_controller_free(&s_app.ble);
  /* Reserve one slot for EP0 HCI commands (such as HCI_Reset) even under a
   * full-credit ACL burst so USB EP2 backpressure triggers before dropping. */
  return type == OTG_HCI_COMMAND ? (free_slots >= 1u) : (free_slots >= 2u);
}

static void hci_task(void* user) {
  (void)user;
  otg_combo_run_hci(&s_app);
}

static void net_and_mic_task(void* user) {
  (void)user;
  for (;;) {
    otg_combo_pump_net(&s_app);
    otg_jieli_amic_poll();
    (void)h2_pal_semaphore_take(s_runtime->sync, s_app.net_wake, 20u);
  }
}

static void fail(const char* stage, int rc) {
  if (s_runtime != NULL && s_runtime->log != NULL) {
    char msg[128];
    (void)snprintf(msg, sizeof(msg), "startup failed stage=%s rc=%d", stage,
                   rc);
    (void)h2_pal_log_write(s_runtime->log, H2_PAL_LOG_ERROR, kTag, msg);
  }
}

void app_main(void) {
  h2_runtime_config_t config;
  h2_pal_result_t rc = otg_ac7912_dongle_runtime_config(&config);
  if (rc != H2_PAL_OK) return fail("board", rc);

  rc = h2_runtime_init(&config, &s_runtime);
  if (rc != H2_PAL_OK) return fail("runtime", rc);

  uint8_t sta_mac[6];
  rc = (h2_pal_result_t)otg_ac7912_dongle_get_base_mac(sta_mac);
  if (rc != H2_PAL_OK) return fail("mac", rc);

  char serial[16];
  otg_ac7912_dongle_format_serial(serial, sizeof(serial));

  rc = otg_combo_init(&s_app, s_runtime, sta_mac);
  if (rc != H2_PAL_OK) return fail("app", rc);

  rc = otg_jieli_amic_init(otg_combo_mic(&s_app));
  if (rc != H2_PAL_OK) return fail("amic", rc);

  const otg_hci_port_t* bt_controller = NULL;
  rc = otg_jieli_btctrler_start(otg_combo_bt_controller_sink(&s_app),
                                &bt_controller);
  if (rc != H2_PAL_OK) return fail("btctrler", rc);

  const otg_net_port_t* wifi_tx = NULL;
  const otg_wifi_ctrl_ops_t* wifi_ctrl = NULL;
  rc = otg_jieli_wifi_l2_start(sta_mac, otg_combo_net_wifi_sink(&s_app),
                               &wifi_tx, &wifi_ctrl);
  if (rc != H2_PAL_OK) return fail("wifi", rc);

  otg_jieli_husb_combo_config_t usb_cfg = {
      .usb_id = (uint8_t)OTG_AC7912_DONGLE_USB_ID,
      .serial = serial,
      .max_hci_cmd_len = OTG_JIELI_BTCTRLER_MAX_CMD_LEN,
      .hci_sink = otg_combo_bt_host_sink(&s_app),
      .hci_can_accept = hci_can_accept_cb,
      .net_sink = otg_combo_net_host_sink(&s_app),
      .mic = otg_combo_mic(&s_app),
      .on_mic_streaming = on_mic_streaming_isr,
      .user = NULL,
  };
  memcpy(usb_cfg.ecm_mac, sta_mac, sizeof(usb_cfg.ecm_mac));

  const otg_hci_port_t* bt_host = NULL;
  const otg_net_port_t* net_host = NULL;
  rc = otg_jieli_husb_combo_start(&usb_cfg, &bt_host, &net_host);
  if (rc != H2_PAL_OK) return fail("usb", rc);

  const otg_combo_board_ops_t board_ops = {
      .user = NULL,
      .set_led = board_set_led,
      .read_button = board_read_button,
  };
  otg_combo_attach_hci(&s_app, bt_controller, bt_host);
  otg_combo_attach_net(&s_app, net_host, wifi_tx, wifi_ctrl, &board_ops);

  const h2_pal_task_options_t hci_opts = {
      .name = OTG_BLE_TASK_NAME,
      .min_stack_size = OTG_BLE_TASK_STACK_SIZE,
  };
  h2_pal_task_t* hci_handle = NULL;
  rc = h2_pal_task_start(s_runtime->task, &hci_opts, hci_task, NULL,
                         &hci_handle);
  if (rc != H2_PAL_OK) return fail("hci-task", rc);

  const h2_pal_task_options_t net_opts = {
      .name = OTG_COMBO_NET_TASK_NAME,
      .min_stack_size = OTG_COMBO_NET_TASK_STACK_SIZE,
  };
  h2_pal_task_t* net_handle = NULL;
  rc = h2_pal_task_start(s_runtime->task, &net_opts, net_and_mic_task, NULL,
                         &net_handle);
  if (rc != H2_PAL_OK) return fail("net-task", rc);

  char banner[160];
  (void)snprintf(
      banner, sizeof(banner),
      "combo %s ready on %s (USB1 HUSB: BT/BLE + Wi-Fi CDC-ECM + UAC Mic)",
      OTG_COMBO_VERSION, s_runtime->board);
  (void)h2_pal_log_write(s_runtime->log, H2_PAL_LOG_INFO, kTag, banner);
}
