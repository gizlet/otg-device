#ifndef OTG_USB_HCI_RX_H
#define OTG_USB_HCI_RX_H

/*
 * Backpressured USB Bulk OUT -> HCI ACL packet queue.
 *
 * A USB Bluetooth controller must never consume and silently discard an
 * acknowledged Bulk OUT packet when the deferred consumer task falls behind
 * (for example during a full-credit ACL burst). Callers therefore check
 * otg_usb_hci_rx_can_read_bulk() BEFORE reading from the USB hardware FIFO;
 * when false, the hardware keeps RXCSRP_RxPktRdy set so USB automatically
 * NAKs further OUT tokens until the consumer drains slots.
 *
 * A single High-Speed USB Bulk OUT packet (up to 512 bytes) can also carry
 * multiple small back-to-back HCI ACL packets. If the ring fills midway
 * through parsing one USB transfer, the remaining bytes stay buffered in
 * pending_bulk and resume parsing as slots free up, keeping Bulk OUT paused
 * until both pending_bulk is empty and at least one ring slot is free.
 */

#include "otg_hci.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTG_USB_HCI_RX_CAPACITY 16u
#define OTG_USB_HCI_RX_BULK_MAX 512u

typedef struct otg_usb_hci_rx_slot {
  uint8_t type;
  uint16_t len;
  uint8_t data[OTG_HCI_PACKET_MAX];
} otg_usb_hci_rx_slot_t;

typedef struct otg_usb_hci_rx {
  otg_usb_hci_rx_slot_t slots[OTG_USB_HCI_RX_CAPACITY];
  size_t head;
  size_t count;
  otg_hci_acl_reassembler_t acl;

  uint8_t pending_bulk[OTG_USB_HCI_RX_BULK_MAX];
  size_t pending_len;
  size_t pending_off;
  bool bulk_paused;

  uint32_t pause_events;
  uint32_t resume_events;
} otg_usb_hci_rx_t;

void otg_usb_hci_rx_init(otg_usb_hci_rx_t* rx);
void otg_usb_hci_rx_reset(otg_usb_hci_rx_t* rx);

/** Number of complete HCI packets queued for the consumer. */
size_t otg_usb_hci_rx_count(const otg_usb_hci_rx_t* rx);

/** Free packet slots remaining in the ring. */
size_t otg_usb_hci_rx_free(const otg_usb_hci_rx_t* rx);

/**
 * True when it is safe to consume one new USB Bulk OUT packet from hardware
 * (no unparsed tail remains in pending_bulk and at least one ring slot is free).
 */
bool otg_usb_hci_rx_can_read_bulk(const otg_usb_hci_rx_t* rx);

/** Record that USB Bulk OUT reception has been paused (hardware NAKing). */
void otg_usb_hci_rx_mark_bulk_paused(otg_usb_hci_rx_t* rx);

/**
 * Ingest one USB Bulk OUT transfer read from hardware. Must only be called
 * when otg_usb_hci_rx_can_read_bulk() is true. Returns true if accepted, or
 * false without dropping if capacity is exhausted or arguments are invalid.
 */
bool otg_usb_hci_rx_push_bulk(otg_usb_hci_rx_t* rx, const uint8_t* data,
                              size_t len);

/**
 * Pop the next complete HCI ACL packet for delivery to the HCI sink.
 * Resumes parsing any deferred bytes from pending_bulk. Sets @p out_resume_bulk
 * to true when Bulk OUT had been paused and can now be re-armed in hardware.
 */
bool otg_usb_hci_rx_pop(otg_usb_hci_rx_t* rx, otg_usb_hci_rx_slot_t* out,
                        bool* out_resume_bulk);

#ifdef __cplusplus
}
#endif

#endif
