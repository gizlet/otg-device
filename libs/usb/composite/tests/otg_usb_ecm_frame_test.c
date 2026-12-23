#include "otg_usb_ecm_frame.h"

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

typedef struct capture {
  uint8_t frames[4][OTG_USB_ECM_MAX_FRAME_LEN];
  size_t lens[4];
  size_t count;
} capture_t;

static void on_frame(void* user, const uint8_t* frame, size_t len) {
  capture_t* cap = user;
  if (cap->count < 4u) {
    memcpy(cap->frames[cap->count], frame, len);
    cap->lens[cap->count] = len;
  }
  cap->count++;
}

static void test_reassembly_and_zlp(void) {
  otg_usb_ecm_rx_t rx;
  memset(&rx, 0, sizeof(rx));
  capture_t cap;
  memset(&cap, 0, sizeof(cap));

  /* 1024-byte frame on HS (512B MPS) terminated by ZLP. */
  uint8_t frame[1024];
  for (size_t i = 0; i < sizeof(frame); ++i) frame[i] = (uint8_t)(i & 0xFFu);
  otg_usb_ecm_rx_feed(&rx, frame, 512u, 512u, on_frame, &cap);
  CHECK(cap.count == 0u);
  otg_usb_ecm_rx_feed(&rx, frame + 512u, 512u, 512u, on_frame, &cap);
  CHECK(cap.count == 0u);
  otg_usb_ecm_rx_feed(&rx, NULL, 0u, 512u, on_frame, &cap);
  CHECK(cap.count == 1u);
  CHECK(cap.lens[0] == 1024u && memcmp(cap.frames[0], frame, 1024u) == 0);

  /* 60-byte frame in a single short packet. */
  uint8_t small[60];
  memset(small, 0x5Au, sizeof(small));
  otg_usb_ecm_rx_feed(&rx, small, sizeof(small), 512u, on_frame, &cap);
  CHECK(cap.count == 2u && cap.lens[1] == 60u);
  CHECK(rx.frames_ok == 2u && rx.dropped_oversize == 0u &&
        rx.dropped_short == 0u);
}

static void test_oversize_and_short_rejected(void) {
  otg_usb_ecm_rx_t rx;
  memset(&rx, 0, sizeof(rx));
  capture_t cap;
  memset(&cap, 0, sizeof(cap));

  /* Feed 3 full HS packets (1536 > 1514) followed by a short tail. */
  uint8_t chunk[512];
  memset(chunk, 0xAAu, sizeof(chunk));
  otg_usb_ecm_rx_feed(&rx, chunk, 512u, 512u, on_frame, &cap);
  otg_usb_ecm_rx_feed(&rx, chunk, 512u, 512u, on_frame, &cap);
  otg_usb_ecm_rx_feed(&rx, chunk, 512u, 512u, on_frame, &cap);
  otg_usb_ecm_rx_feed(&rx, chunk, 10u, 512u, on_frame, &cap);
  CHECK(cap.count == 0u && rx.dropped_oversize == 1u);

  /* Short runt (< 14B) is dropped and counted. */
  otg_usb_ecm_rx_feed(&rx, chunk, 10u, 512u, on_frame, &cap);
  CHECK(cap.count == 0u && rx.dropped_short == 1u);

  /* Next valid 1514-byte max-MTU frame succeeds cleanly. */
  uint8_t max_frame[OTG_USB_ECM_MAX_FRAME_LEN];
  memset(max_frame, 0x33u, sizeof(max_frame));
  otg_usb_ecm_rx_feed(&rx, max_frame, 512u, 512u, on_frame, &cap);
  otg_usb_ecm_rx_feed(&rx, max_frame + 512u, 512u, 512u, on_frame, &cap);
  otg_usb_ecm_rx_feed(&rx, max_frame + 1024u, 490u, 512u, on_frame, &cap);
  CHECK(cap.count == 1u && cap.lens[0] == OTG_USB_ECM_MAX_FRAME_LEN);
  CHECK(memcmp(cap.frames[0], max_frame, sizeof(max_frame)) == 0);
}

static void test_tx_zlp_rules(void) {
  CHECK(otg_usb_ecm_tx_needs_zlp(512u, 512u));
  CHECK(otg_usb_ecm_tx_needs_zlp(1024u, 512u));
  CHECK(!otg_usb_ecm_tx_needs_zlp(513u, 512u));
  CHECK(!otg_usb_ecm_tx_needs_zlp(1514u, 512u));
  CHECK(otg_usb_ecm_tx_needs_zlp(64u, 64u));
  CHECK(!otg_usb_ecm_tx_needs_zlp(60u, 64u));
  CHECK(!otg_usb_ecm_tx_needs_zlp(0u, 64u));
}

int main(void) {
  test_reassembly_and_zlp();
  test_oversize_and_short_rejected();
  test_tx_zlp_rules();
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
