#include "otg_usb_ecm_frame.h"

#include <string.h>

void otg_usb_ecm_rx_reset(otg_usb_ecm_rx_t* rx) {
  if (rx == NULL) return;
  rx->len = 0u;
  rx->dropping = false;
}

void otg_usb_ecm_rx_feed(otg_usb_ecm_rx_t* rx, const uint8_t* packet,
                         size_t len, uint16_t max_packet_size,
                         otg_usb_ecm_frame_cb_t on_frame, void* user) {
  if (rx == NULL || max_packet_size == 0u || (packet == NULL && len > 0u)) {
    return;
  }

  /* A packet larger than wMaxPacketSize cannot come from a compliant transfer;
   * treat it as a framing fault and resynchronize on the next short/ZLP. */
  if (len > max_packet_size) {
    rx->len = 0u;
    rx->dropping = false;
    rx->dropped_oversize++;
    return;
  }

  const bool end_of_transfer = (len < max_packet_size);

  if (!rx->dropping) {
    if (len > OTG_USB_ECM_MAX_FRAME_LEN - rx->len) {
      rx->dropping = true;
      rx->len = 0u;
      rx->dropped_oversize++;
    } else if (len > 0u) {
      memcpy(rx->buf + rx->len, packet, len);
      rx->len += len;
    }
  }

  if (end_of_transfer) {
    if (!rx->dropping) {
      if (rx->len >= OTG_USB_ECM_MIN_FRAME_LEN) {
        rx->frames_ok++;
        if (on_frame != NULL) {
          on_frame(user, rx->buf, rx->len);
        }
      } else if (rx->len > 0u) {
        rx->dropped_short++;
      }
    }
    rx->len = 0u;
    rx->dropping = false;
  }
}

bool otg_usb_ecm_tx_needs_zlp(size_t frame_len, uint16_t max_packet_size) {
  if (frame_len == 0u || max_packet_size == 0u) return false;
  /* Per CDC-ECM 1.2 section 3.3, an exact multiple of wMaxPacketSize needs a
   * ZLP unless the frame already reaches wMaxSegmentSize. */
  if (frame_len == OTG_USB_ECM_MAX_FRAME_LEN) return false;
  return (frame_len % max_packet_size) == 0u;
}
