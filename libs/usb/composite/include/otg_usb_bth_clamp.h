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

typedef void (*otg_usb_bth_acl_frag_cb_t)(void* user, const uint8_t* packet,
                                          size_t len);

/**
 * Forward one controller -> host HCI ACL data packet, fragmenting payloads
 * larger than @p max_payload (such as BR/EDR 1021-byte Classic L2CAP packets)
 * into spec-compliant HCI ACL continuations (Bluetooth Core Vol 4, Part E,
 * Section 5.4.2).
 *
 * The first emitted fragment preserves the incoming Connection Handle, PB flag
 * (0b10 first or 0b01 continuation), and BC flag. Every subsequent fragment
 * keeps the same Connection Handle and BC flag with PB set to 0b01
 * (continuing fragment).
 *
 * Returns true if @p packet was well-formed and emitted (in 1 or more
 * fragments), or false if malformed or invalid.
 */
bool otg_usb_bth_fragment_acl(const uint8_t* packet, size_t len,
                              uint16_t max_payload,
                              otg_usb_bth_acl_frag_cb_t emit, void* user);

/**
 * Validate an HCI Command transfer length against the HCI header minimum (3)
 * and a controller-specific maximum @p max_cmd_len (clamped to
 * OTG_HCI_PACKET_MAX). Rejecting oversized commands at USB EP0 prevents the
 * host from acknowledging a command that the controller transport must drop.
 */
bool otg_usb_bth_cmd_len_valid(size_t len, size_t max_cmd_len);

#ifdef __cplusplus
}
#endif

#endif
