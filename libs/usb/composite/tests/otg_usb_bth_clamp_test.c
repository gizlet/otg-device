#include "otg_usb_bth_clamp.h"

#include "otg_hci.h"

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

static uint16_t le16(const uint8_t* p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void test_read_buffer_size_clamp(void) {
  /* HCI_Read_Buffer_Size (0x1005): ACL=1021, SCO=64, ACL_cnt=8, SCO_cnt=4. */
  uint8_t evt[13] = {
      0x0Eu, 11u,   1u,    0x05u, 0x10u, 0x00u,
      0xFDu, 0x03u, 64u,   8u,    0u,    4u,    0u,
  };
  CHECK(otg_usb_bth_clamp_event(evt, sizeof(evt), OTG_HCI_ACL_PAYLOAD_MAX,
                                true));
  CHECK(le16(evt + 6) == OTG_HCI_ACL_PAYLOAD_MAX);
  CHECK(evt[8] == 0u);
  CHECK(le16(evt + 9) == 8u);
  CHECK(le16(evt + 11) == 0u);

  /* Already clamped -> no modification. */
  CHECK(!otg_usb_bth_clamp_event(evt, sizeof(evt), OTG_HCI_ACL_PAYLOAD_MAX,
                                 true));
}

static void test_le_read_buffer_size_and_passthrough(void) {
  /* HCI_LE_Read_Buffer_Size (0x2002): LE ACL=512, cnt=6. */
  uint8_t le_evt[9] = {
      0x0Eu, 7u, 1u, 0x02u, 0x20u, 0x00u, 0x00u, 0x02u, 6u,
  };
  CHECK(otg_usb_bth_clamp_event(le_evt, sizeof(le_evt), 251u, true));
  CHECK(le16(le_evt + 6) == 251u);
  CHECK(le_evt[8] == 6u);

  /* Error status or unrelated event is untouched. */
  uint8_t err_evt[13] = {
      0x0Eu, 11u, 1u, 0x05u, 0x10u, 0x01u, 0xFDu, 0x03u, 64u, 8u, 0u, 4u, 0u,
  };
  CHECK(!otg_usb_bth_clamp_event(err_evt, sizeof(err_evt), 251u, true));
  CHECK(le16(err_evt + 6) == 1021u);

  uint8_t other[6] = {0x0Eu, 4u, 1u, 0x03u, 0x0Cu, 0x00u};
  CHECK(!otg_usb_bth_clamp_event(other, sizeof(other), 251u, true));
}

typedef struct frag_cap {
  uint8_t pkts[8][OTG_HCI_PACKET_MAX];
  size_t lens[8];
  size_t count;
} frag_cap_t;

static void capture_frag(void* user, const uint8_t* pkt, size_t len) {
  frag_cap_t* c = (frag_cap_t*)user;
  if (c->count < 8u && len <= OTG_HCI_PACKET_MAX) {
    memcpy(c->pkts[c->count], pkt, len);
    c->lens[c->count] = len;
  }
  c->count++;
}

static void test_classic_acl_fragmentation(void) {
  /* Classic BR/EDR 3-DH5 ACL packet: 1021-byte payload, Handle=0x0042,
   * PB=0b10 (first auto-flushable from controller), BC=0b00. */
  uint8_t big[OTG_HCI_ACL_HEADER_LEN + 1021u];
  const uint16_t first_hdr = (uint16_t)(0x0042u | 0x2000u);
  big[0] = (uint8_t)(first_hdr & 0xFFu);
  big[1] = (uint8_t)(first_hdr >> 8);
  big[2] = (uint8_t)(1021u & 0xFFu);
  big[3] = (uint8_t)(1021u >> 8);
  for (size_t i = 0u; i < 1021u; ++i) {
    big[4u + i] = (uint8_t)((i * 37u + 13u) & 0xFFu);
  }

  frag_cap_t cap;
  memset(&cap, 0, sizeof(cap));
  CHECK(otg_usb_bth_fragment_acl(big, sizeof(big), OTG_HCI_ACL_PAYLOAD_MAX,
                                 capture_frag, &cap));
  /* 1021 = 4 * 254 + 5 -> 5 compliant HCI ACL fragments. */
  CHECK(cap.count == 5u);
  uint8_t reassembled[1021u];
  size_t pos = 0u;
  for (size_t i = 0u; i < cap.count; ++i) {
    CHECK(cap.lens[i] >= OTG_HCI_ACL_HEADER_LEN &&
          cap.lens[i] <= OTG_HCI_PACKET_MAX);
    const uint16_t hdr = le16(cap.pkts[i]);
    const uint16_t plen = le16(cap.pkts[i] + 2u);
    CHECK(cap.lens[i] == OTG_HCI_ACL_HEADER_LEN + plen);
    CHECK((hdr & 0x0FFFu) == 0x0042u);  /* Handle preserved */
    CHECK((hdr & 0xC000u) == 0x0000u);  /* BC preserved */
    if (i == 0u) {
      CHECK((hdr & 0x3000u) == 0x2000u); /* First keeps PB=0b10 */
    } else {
      CHECK((hdr & 0x3000u) == 0x1000u); /* Continuations set PB=0b01 */
    }
    memcpy(reassembled + pos, cap.pkts[i] + OTG_HCI_ACL_HEADER_LEN, plen);
    pos += plen;
  }
  CHECK(pos == 1021u);
  CHECK(memcmp(reassembled, big + 4u, 1021u) == 0);

  /* Continuing packet from controller (PB=0b01) with broadcast BC=0b01, exact
   * multiple 2 * 254 = 508 bytes -> 2 fragments, both keep PB=0b01 & BC=0b01. */
  uint8_t cont[OTG_HCI_ACL_HEADER_LEN + 508u];
  const uint16_t cont_hdr = (uint16_t)(0x0015u | 0x1000u | 0x4000u);
  cont[0] = (uint8_t)(cont_hdr & 0xFFu);
  cont[1] = (uint8_t)(cont_hdr >> 8);
  cont[2] = (uint8_t)(508u & 0xFFu);
  cont[3] = (uint8_t)(508u >> 8);
  memset(cont + 4u, 0x5Au, 508u);
  memset(&cap, 0, sizeof(cap));
  CHECK(otg_usb_bth_fragment_acl(cont, sizeof(cont), OTG_HCI_ACL_PAYLOAD_MAX,
                                 capture_frag, &cap));
  CHECK(cap.count == 2u);
  CHECK(cap.lens[0] == OTG_HCI_PACKET_MAX && cap.lens[1] == OTG_HCI_PACKET_MAX);
  CHECK(le16(cap.pkts[0]) == cont_hdr && le16(cap.pkts[1]) == cont_hdr);

  /* Small & zero-length packets pass through unmodified in 1 call. */
  uint8_t zero[4] = {0x42u, 0x20u, 0x00u, 0x00u};
  memset(&cap, 0, sizeof(cap));
  CHECK(otg_usb_bth_fragment_acl(zero, sizeof(zero), OTG_HCI_ACL_PAYLOAD_MAX,
                                 capture_frag, &cap));
  CHECK(cap.count == 1u && cap.lens[0] == 4u);

  /* Length mismatch / truncated packets are rejected cleanly. */
  memset(&cap, 0, sizeof(cap));
  CHECK(!otg_usb_bth_fragment_acl(big, sizeof(big) - 1u,
                                  OTG_HCI_ACL_PAYLOAD_MAX, capture_frag, &cap));
  CHECK(cap.count == 0u);
}

static void test_cmd_len_boundary(void) {
  /* WL82 btctrler.a asserts command length < 255 (max 254 bytes). */
  CHECK(!otg_usb_bth_cmd_len_valid(0u, 254u));
  CHECK(!otg_usb_bth_cmd_len_valid(2u, 254u));
  CHECK(otg_usb_bth_cmd_len_valid(3u, 254u));
  CHECK(otg_usb_bth_cmd_len_valid(254u, 254u));
  CHECK(!otg_usb_bth_cmd_len_valid(255u, 254u));
  CHECK(!otg_usb_bth_cmd_len_valid(258u, 254u));

  /* Default (0) permits full HCI command ceiling (3 + 255 = 258 bytes). */
  CHECK(otg_usb_bth_cmd_len_valid(255u, 0u));
  CHECK(otg_usb_bth_cmd_len_valid(258u, 0u));
  CHECK(!otg_usb_bth_cmd_len_valid(259u, 0u));
}

int main(void) {
  test_read_buffer_size_clamp();
  test_le_read_buffer_size_and_passthrough();
  test_classic_acl_fragmentation();
  test_cmd_len_boundary();
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
