#ifndef OTG_JIELI_BTCTRLER_H
#define OTG_JIELI_BTCTRLER_H

/*
 * JieLi WL82 Bluetooth 5.0 (BR/EDR + BLE) controller-only HCI transport.
 *
 * Hooks into btctrler.a via btctrler_task_init(&transport, NULL) with
 * config_btctler_hci_standard = 1, forwarding host HCI commands and ACL
 * packets into hci_h4_download_data and clamping controller buffer-size
 * events to OTG_HCI_ACL_PAYLOAD_MAX with SCO disabled.
 */

#include "otg_hci.h"

#ifdef __cplusplus
extern "C" {
#endif

/* WL82 btctrler.a's hci_h4_download_data() asserts (size < 255) for HCI
 * commands, so 254 bytes is the largest command accepted without tripping the
 * SDK assertion. */
#define OTG_JIELI_BTCTRLER_MAX_CMD_LEN 254u

h2_pal_result_t otg_jieli_btctrler_start(const otg_hci_sink_t* sink,
                                         const otg_hci_port_t** out_port);

#ifdef __cplusplus
}
#endif

#endif
