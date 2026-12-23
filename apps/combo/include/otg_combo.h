#ifndef OTG_COMBO_H
#define OTG_COMBO_H

/*
 * combo: a single standard-USB composite accessory combining:
 *   1. Bluetooth / BLE controller (E0/01/01 -> Linux btusb / BlueZ)
 *   2. Wi-Fi STA Ethernet adapter (CDC-ECM -> Linux cdc_ether) + in-band
 *      link-local control responder (169.254.79.12:7912 UDP)
 *   3. Microphone (UAC 1.0 -> Linux snd-usb-audio / ALSA)
 *
 * Portable across boards: depends only on GizOS PAL/Runtime and the portable
 * HCI, CDC-ECM bridge, and UAC mic libraries.
 */

#include "h2_runtime.h"
#include "os/h2_pal_sync.h"
#include "otg_ble.h"
#include "otg_uac_mic.h"
#include "otg_wifi_bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTG_COMBO_VERSION "0.1.0"
#define OTG_COMBO_NET_TASK_NAME "combo/net"
#define OTG_COMBO_NET_TASK_STACK_SIZE 4096u

#define OTG_COMBO_NET_QUEUE_DEPTH 8u

typedef struct otg_combo_frame {
  uint16_t len;
  uint8_t data[OTG_USB_ECM_MAX_FRAME_LEN];
} otg_combo_frame_t;

typedef struct otg_combo_net_queue {
  otg_combo_frame_t slots[OTG_COMBO_NET_QUEUE_DEPTH];
  size_t head;
  size_t count;
  uint32_t dropped_full;
} otg_combo_net_queue_t;

/** Optional board LED/button hooks (NULL fields are safely ignored). */
typedef struct otg_combo_board_ops {
  void* user;
  void (*set_led)(void* user, bool on);
  bool (*read_button)(void* user);
} otg_combo_board_ops_t;

typedef struct otg_combo {
  const h2_runtime_t* runtime;
  otg_ble_t ble;
  otg_uac_mic_t mic;
  otg_wifi_bridge_t wifi;

  otg_net_sink_t host_net_sink;
  otg_net_sink_t wifi_net_sink;
  otg_wifi_ctrl_ops_t wrapped_ctrl;
  const otg_wifi_ctrl_ops_t* radio_ctrl;
  otg_combo_board_ops_t board_ops;

  h2_pal_mutex_t* net_lock;
  h2_pal_semaphore_t* net_wake;
  otg_combo_net_queue_t from_host_q;
  otg_combo_net_queue_t from_wifi_q;
  uint8_t net_scratch[OTG_USB_ECM_MAX_FRAME_LEN];

  otg_wifi_led_mode_t led_mode;
  bool button_last;
  uint32_t button_presses;
  uint32_t tick_count;
} otg_combo_t;

h2_pal_result_t otg_combo_init(otg_combo_t* app, const h2_runtime_t* runtime,
                               const uint8_t sta_mac[6]);
void otg_combo_deinit(otg_combo_t* app);

/** Attach Bluetooth/BLE HCI ports (delegates to the embedded otg_ble relay). */
void otg_combo_attach_hci(otg_combo_t* app, const otg_hci_port_t* controller,
                          const otg_hci_port_t* host);

/** Attach Wi-Fi CDC-ECM data ports and radio/board control callbacks. */
void otg_combo_attach_net(otg_combo_t* app, const otg_net_port_t* host_tx,
                          const otg_net_port_t* wifi_tx,
                          const otg_wifi_ctrl_ops_t* radio_ctrl,
                          const otg_combo_board_ops_t* board_ops);

/** Sinks for transport drivers to deliver incoming HCI and Ethernet traffic. */
const otg_hci_sink_t* otg_combo_bt_controller_sink(otg_combo_t* app);
const otg_hci_sink_t* otg_combo_bt_host_sink(otg_combo_t* app);
const otg_net_sink_t* otg_combo_net_host_sink(otg_combo_t* app);
const otg_net_sink_t* otg_combo_net_wifi_sink(otg_combo_t* app);

/** Shared lock-free UAC microphone ring buffer. */
otg_uac_mic_t* otg_combo_mic(otg_combo_t* app);

/** Process all queued Ethernet frames and refresh button/LED state once. */
void otg_combo_pump_net(otg_combo_t* app);

/** Task entry points. */
void otg_combo_run_hci(otg_combo_t* app);
void otg_combo_run_net(otg_combo_t* app);

#ifdef __cplusplus
}
#endif

#endif
