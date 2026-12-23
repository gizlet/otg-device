#include "otg_usb_hci_rx.h"

#include <string.h>

static void ring_receive_acl(void* user, otg_hci_type_t type,
                             const uint8_t* data, size_t len) {
  otg_usb_hci_rx_t* rx = (otg_usb_hci_rx_t*)user;
  if (rx == NULL || data == NULL || len == 0u || len > OTG_HCI_PACKET_MAX ||
      rx->count >= OTG_USB_HCI_RX_CAPACITY) {
    return;
  }
  otg_usb_hci_rx_slot_t* slot =
      &rx->slots[(rx->head + rx->count) % OTG_USB_HCI_RX_CAPACITY];
  slot->type = (uint8_t)type;
  slot->len = (uint16_t)len;
  memcpy(slot->data, data, len);
  rx->count++;
}

static size_t acl_declared_total(const uint8_t* hdr) {
  return OTG_HCI_ACL_HEADER_LEN +
         (size_t)((uint16_t)hdr[2] | ((uint16_t)hdr[3] << 8));
}

/* Advance parsing of pending_bulk without ever emitting a complete ACL packet
 * into a full ring. */
static void advance_pending(otg_usb_hci_rx_t* rx) {
  const otg_hci_sink_t sink = {
      .user = rx,
      .receive = ring_receive_acl,
      .writable = NULL,
  };

  while (rx->pending_off < rx->pending_len) {
    const size_t rem = rx->pending_len - rx->pending_off;
    size_t step = 0u;

    if (rx->acl.discarding) {
      step = rem < rx->acl.discard_left ? rem : rx->acl.discard_left;
    } else if (rx->acl.len < OTG_HCI_ACL_HEADER_LEN) {
      const size_t need_hdr = OTG_HCI_ACL_HEADER_LEN - rx->acl.len;
      /* Completing the 4-byte header can emit immediately if payload length is
       * zero; hold off when the ring is already full. */
      if (rx->count >= OTG_USB_HCI_RX_CAPACITY && rem >= need_hdr) {
        otg_usb_hci_rx_mark_bulk_paused(rx);
        break;
      }
      step = rem < need_hdr ? rem : need_hdr;
    } else {
      const size_t total = acl_declared_total(rx->acl.buffer);
      const size_t need = total > rx->acl.len ? (total - rx->acl.len) : 0u;
      if (rx->count >= OTG_USB_HCI_RX_CAPACITY && rem >= need) {
        otg_usb_hci_rx_mark_bulk_paused(rx);
        break;
      }
      step = rem < need ? rem : need;
    }

    if (step == 0u) break;
    otg_hci_acl_feed(&rx->acl, rx->pending_bulk + rx->pending_off, step, &sink);
    rx->pending_off += step;
  }

  if (rx->pending_off >= rx->pending_len) {
    rx->pending_off = 0u;
    rx->pending_len = 0u;
  }

  if (!otg_usb_hci_rx_can_read_bulk(rx)) {
    otg_usb_hci_rx_mark_bulk_paused(rx);
  }
}

void otg_usb_hci_rx_init(otg_usb_hci_rx_t* rx) {
  if (rx == NULL) return;
  memset(rx, 0, sizeof(*rx));
  otg_hci_acl_reset(&rx->acl);
}

void otg_usb_hci_rx_reset(otg_usb_hci_rx_t* rx) {
  if (rx == NULL) return;
  rx->head = 0u;
  rx->count = 0u;
  rx->pending_len = 0u;
  rx->pending_off = 0u;
  rx->bulk_paused = false;
  otg_hci_acl_reset(&rx->acl);
}

size_t otg_usb_hci_rx_count(const otg_usb_hci_rx_t* rx) {
  return rx != NULL ? rx->count : 0u;
}

size_t otg_usb_hci_rx_free(const otg_usb_hci_rx_t* rx) {
  return rx != NULL ? (OTG_USB_HCI_RX_CAPACITY - rx->count) : 0u;
}

bool otg_usb_hci_rx_can_read_bulk(const otg_usb_hci_rx_t* rx) {
  if (rx == NULL) return false;
  return rx->pending_off == rx->pending_len &&
         rx->count < OTG_USB_HCI_RX_CAPACITY;
}

void otg_usb_hci_rx_mark_bulk_paused(otg_usb_hci_rx_t* rx) {
  if (rx == NULL) return;
  if (!rx->bulk_paused) {
    rx->bulk_paused = true;
    rx->pause_events++;
  }
}

bool otg_usb_hci_rx_push_bulk(otg_usb_hci_rx_t* rx, const uint8_t* data,
                              size_t len) {
  if (rx == NULL || len > OTG_USB_HCI_RX_BULK_MAX ||
      (data == NULL && len > 0u)) {
    return false;
  }
  if (!otg_usb_hci_rx_can_read_bulk(rx)) {
    otg_usb_hci_rx_mark_bulk_paused(rx);
    return false;
  }
  if (len == 0u) return true;

  memcpy(rx->pending_bulk, data, len);
  rx->pending_len = len;
  rx->pending_off = 0u;
  advance_pending(rx);
  return true;
}

bool otg_usb_hci_rx_pop(otg_usb_hci_rx_t* rx, otg_usb_hci_rx_slot_t* out,
                        bool* out_resume_bulk) {
  if (out_resume_bulk != NULL) *out_resume_bulk = false;
  if (rx == NULL || out == NULL || rx->count == 0u) return false;

  *out = rx->slots[rx->head];
  rx->head = (rx->head + 1u) % OTG_USB_HCI_RX_CAPACITY;
  rx->count--;

  advance_pending(rx);

  if (rx->bulk_paused && otg_usb_hci_rx_can_read_bulk(rx)) {
    rx->bulk_paused = false;
    rx->resume_events++;
    if (out_resume_bulk != NULL) *out_resume_bulk = true;
  }
  return true;
}
