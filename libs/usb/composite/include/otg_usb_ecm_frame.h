#ifndef OTG_USB_ECM_FRAME_H
#define OTG_USB_ECM_FRAME_H

/*
 * CDC-ECM Ethernet frame reassembly over USB bulk transfers.
 *
 * In USB CDC-ECM (v1.2, section 3.3), each Ethernet frame is sent as one or
 * more bulk packets terminated by a short packet (< wMaxPacketSize) or a
 * zero-length packet (ZLP) when the frame length is an exact multiple of
 * wMaxPacketSize (unless it equals wMaxSegmentSize).
 */

#include "otg_usb_combo_desc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTG_USB_ECM_MIN_FRAME_LEN 14u
#define OTG_USB_ECM_MAX_FRAME_LEN OTG_USB_ECM_MAX_SEGMENT_SIZE

typedef void (*otg_usb_ecm_frame_cb_t)(void* user, const uint8_t* frame,
                                       size_t len);

typedef struct otg_usb_ecm_rx {
  uint8_t buf[OTG_USB_ECM_MAX_FRAME_LEN];
  size_t len;
  bool dropping;
  uint32_t frames_ok;
  uint32_t dropped_oversize;
  uint32_t dropped_short;
} otg_usb_ecm_rx_t;

void otg_usb_ecm_rx_reset(otg_usb_ecm_rx_t* rx);

/**
 * Feed one USB bulk OUT packet of @p len bytes (0 <= len <= @p max_packet_size).
 * Emits a completed Ethernet frame through @p on_frame when a short packet or
 * ZLP terminates the transfer. Frames shorter than 14 bytes or longer than
 * OTG_USB_ECM_MAX_FRAME_LEN are discarded safely and counted.
 */
void otg_usb_ecm_rx_feed(otg_usb_ecm_rx_t* rx, const uint8_t* packet,
                         size_t len, uint16_t max_packet_size,
                         otg_usb_ecm_frame_cb_t on_frame, void* user);

/**
 * Return true if transmitting a frame of @p frame_len bytes on a bulk IN
 * endpoint with @p max_packet_size requires a trailing zero-length packet.
 */
bool otg_usb_ecm_tx_needs_zlp(size_t frame_len, uint16_t max_packet_size);

#ifdef __cplusplus
}
#endif

#endif
