#ifndef OTG_JIELI_HUSB_COMBO_H
#define OTG_JIELI_HUSB_COMBO_H

/*
 * JieLi WL82 High-Speed USB (HUSB / USB1) standard composite device driver:
 *   - Interfaces 0..1: Bluetooth / BLE Controller (E0/01/01) -> EP2/EP4
 *   - Interfaces 2..3: CDC-ECM Ethernet (02/06/00 + 0A/00/00) -> EP1
 *   - Interfaces 4..5: UAC 1.0 Microphone (01/01/00 + 01/02/00) -> EP3 ISO IN
 *
 * Uses static 64-byte aligned DMA buffers in .usb_fifo and defers all mutex-
 * acquiring sink callbacks to a dedicated task ("otg_usb_rx") so USB ISRs
 * remain strictly lock-free and non-blocking.
 */

#include "core/h2_pal_errors.h"
#include "otg_hci.h"
#include "otg_uac_mic.h"
#include "otg_wifi_bridge.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct otg_jieli_husb_combo_config {
  uint8_t usb_id; /* Hardware USB controller (1 = HUSB on AC7912 dongle). */
  uint8_t ecm_mac[6];
  const char* serial;
  /* Maximum HCI Command length accepted on EP0 (0 = OTG_HCI_PACKET_MAX).
   * Transfers exceeding this limit are STALLed on EP0 before acknowledgement. */
  uint16_t max_hci_cmd_len;
  const otg_hci_sink_t* hci_sink;
  /* Optional task-context backpressure probe: when non-NULL and returning
   * false, otg_usb_rx holds packets and leaves EP2 Bulk OUT NAKing until
   * downstream HCI queue space opens. */
  bool (*hci_can_accept)(void* user, otg_hci_type_t type);
  const otg_net_sink_t* net_sink;
  otg_uac_mic_t* mic;
  /* Called from USB EP0 ISR when UAC Alt 1 / Alt 0 changes; MUST be ISR-safe. */
  void (*on_mic_streaming)(void* user, bool active);
  void* user;
} otg_jieli_husb_combo_config_t;

h2_pal_result_t otg_jieli_husb_combo_start(
    const otg_jieli_husb_combo_config_t* cfg,
    const otg_hci_port_t** out_hci_port,
    const otg_net_port_t** out_net_port);

bool otg_jieli_husb_combo_is_configured(void);

#ifdef __cplusplus
}
#endif

#endif
