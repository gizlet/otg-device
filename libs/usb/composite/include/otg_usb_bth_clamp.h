#ifndef OTG_USB_BTH_CLAMP_H
#define OTG_USB_BTH_CLAMP_H

/*
 * Clamps controller-reported HCI ACL/SCO buffer sizes in Command Complete
 * events so dual-mode (BR/EDR + BLE) hosts keep every ACL packet within
 * OTG_HCI_ACL_PAYLOAD_MAX and never attempt SCO over the zero-bandwidth
 * placeholder interface.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Inspect a controller -> host HCI Event packet in-place.
 *
 * - HCI_Read_Buffer_Size (0x1005): clamps HC_ACL_Data_Packet_Length to
 *   @p max_acl_payload and zeroes SCO packet length/count when
 *   @p disable_sco is true.
 * - HCI_LE_Read_Buffer_Size [v1] (0x2002) and [v2] (0x2060): clamps
 *   LE_ACL_Data_Packet_Length to @p max_acl_payload when non-zero.
 *
 * Returns true if the event payload was modified.
 */
bool otg_usb_bth_clamp_event(uint8_t* event, size_t len,
                             uint16_t max_acl_payload, bool disable_sco);

#ifdef __cplusplus
}
#endif

#endif
