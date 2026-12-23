#include "otg_usb_hci_rx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                               \
  do {                                                            \
    if (!(cond)) {                                                \
      fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
      failures++;                                                 \
    }                                                             \
  } while (0)

static size_t make_acl(uint8_t* out, uint16_t handle, uint8_t seq,
                       size_t payload) {
  out[0] = (uint8_t)(handle & 0xFFu);
  out[1] = (uint8_t)(handle >> 8);
  out[2] = (uint8_t)(payload & 0xFFu);
  out[3] = (uint8_t)(payload >> 8);
  for (size_t i = 0u; i < payload; ++i) {
    out[4u + i] = (uint8_t)((seq + i) & 0xFFu);
  }
  return 4u + payload;
}

/* Simulate a full-credit ACL burst (10 LE + 10 Classic = 20 packets, exceeding
 * the 16-slot ring) over USB Bulk OUT while the deferred consumer is delayed.
 * Hardware NAKs whenever otg_usb_hci_rx_can_read_bulk() is false, so zero
 * packets are dropped and every credit is preserved in order. */
static void test_full_credit_burst_with_delayed_consumer(void) {
  enum { kTotalPkts = 20u, kPayload = 251u };
  uint8_t host_pkts[kTotalPkts][OTG_HCI_ACL_HEADER_LEN + kPayload];
  size_t host_lens[kTotalPkts];
  for (unsigned i = 0u; i < kTotalPkts; ++i) {
    host_lens[i] = make_acl(host_pkts[i], (uint16_t)(0x0040u + (i & 1u)),
                            (uint8_t)i, kPayload);
  }

  otg_usb_hci_rx_t rx;
  otg_usb_hci_rx_init(&rx);

  unsigned next_send = 0u;
  size_t send_off = 0u;
  unsigned received = 0u;
  unsigned nak_count = 0u;

  /* Phase 1: Consumer is completely delayed; host bursts 64-byte FS chunks
   * until USB backpressure pauses Bulk OUT. */
  while (next_send < kTotalPkts) {
    if (!otg_usb_hci_rx_can_read_bulk(&rx)) {
      otg_usb_hci_rx_mark_bulk_paused(&rx);
      nak_count++;
      break;
    }
    size_t rem = host_lens[next_send] - send_off;
    size_t chunk = rem > 64u ? 64u : rem;
    CHECK(otg_usb_hci_rx_push_bulk(&rx, host_pkts[next_send] + send_off,
                                   chunk));
    send_off += chunk;
    if (send_off == host_lens[next_send]) {
      next_send++;
      send_off = 0u;
    }
  }

  /* All 16 slots filled, remaining 4 packets held back by USB NAK. */
  CHECK(otg_usb_hci_rx_count(&rx) == OTG_USB_HCI_RX_CAPACITY);
  CHECK(next_send == OTG_USB_HCI_RX_CAPACITY);
  CHECK(nak_count == 1u);
  CHECK(rx.bulk_paused);

  /* Attempting to push while full is rejected without dropping queued data. */
  CHECK(!otg_usb_hci_rx_push_bulk(&rx, host_pkts[next_send], 64u));
  CHECK(otg_usb_hci_rx_count(&rx) == OTG_USB_HCI_RX_CAPACITY);

  /* Phase 2: Consumer slowly wakes up, draining 1 packet at a time while host
   * retries its NAKed transfers whenever resume_bulk fires. */
  while (received < kTotalPkts) {
    otg_usb_hci_rx_slot_t slot;
    bool resume = false;
    if (otg_usb_hci_rx_pop(&rx, &slot, &resume)) {
      CHECK(slot.type == OTG_HCI_ACL);
      CHECK(slot.len == host_lens[received]);
      CHECK(memcmp(slot.data, host_pkts[received], slot.len) == 0);
      received++;
    }
    while (next_send < kTotalPkts && otg_usb_hci_rx_can_read_bulk(&rx)) {
      size_t rem = host_lens[next_send] - send_off;
      size_t chunk = rem > 64u ? 64u : rem;
      CHECK(otg_usb_hci_rx_push_bulk(&rx, host_pkts[next_send] + send_off,
                                     chunk));
      send_off += chunk;
      if (send_off == host_lens[next_send]) {
        next_send++;
        send_off = 0u;
      }
    }
  }

  CHECK(next_send == kTotalPkts);
  CHECK(received == kTotalPkts);
  CHECK(otg_usb_hci_rx_count(&rx) == 0u);
  CHECK(rx.pause_events >= 1u);
  CHECK(rx.resume_events >= 1u);
  CHECK(!rx.bulk_paused);
}

/* A single 512-byte HS Bulk OUT transfer carrying 32 back-to-back 16-byte ACL
 * packets (exceeding the 16-slot ring) pauses mid-transfer and delivers all 32
 * packets without loss as the consumer drains. */
static void test_packed_hs_bulk_mid_packet_backpressure(void) {
  enum { kPacked = 32u, kPayload = 12u };
  uint8_t bulk[512];
  size_t pos = 0u;
  for (unsigned i = 0u; i < kPacked; ++i) {
    pos += make_acl(bulk + pos, 0x0050u, (uint8_t)(0xA0u + i), kPayload);
  }
  CHECK(pos == 512u);

  otg_usb_hci_rx_t rx;
  otg_usb_hci_rx_init(&rx);
  CHECK(otg_usb_hci_rx_push_bulk(&rx, bulk, pos));
  CHECK(otg_usb_hci_rx_count(&rx) == OTG_USB_HCI_RX_CAPACITY);
  CHECK(!otg_usb_hci_rx_can_read_bulk(&rx));
  CHECK(rx.bulk_paused);

  unsigned got = 0u;
  bool ever_resumed = false;
  otg_usb_hci_rx_slot_t slot;
  bool resume = false;
  while (otg_usb_hci_rx_pop(&rx, &slot, &resume)) {
    uint8_t expected[16];
    make_acl(expected, 0x0050u, (uint8_t)(0xA0u + got), kPayload);
    CHECK(slot.len == sizeof(expected));
    CHECK(memcmp(slot.data, expected, sizeof(expected)) == 0);
    if (resume) ever_resumed = true;
    got++;
  }

  CHECK(got == kPacked);
  CHECK(ever_resumed);
  CHECK(otg_usb_hci_rx_can_read_bulk(&rx));

  /* Bus reset clears paused state and partial buffers cleanly. */
  CHECK(otg_usb_hci_rx_push_bulk(&rx, bulk, pos));
  CHECK(rx.bulk_paused);
  otg_usb_hci_rx_reset(&rx);
  CHECK(!rx.bulk_paused);
  CHECK(otg_usb_hci_rx_count(&rx) == 0u);
  CHECK(otg_usb_hci_rx_can_read_bulk(&rx));
}

int main(void) {
  test_full_credit_burst_with_delayed_consumer();
  test_packed_hs_bulk_mid_packet_backpressure();
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
