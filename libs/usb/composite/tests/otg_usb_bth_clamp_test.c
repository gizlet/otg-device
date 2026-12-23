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

int main(void) {
  test_read_buffer_size_clamp();
  test_le_read_buffer_size_and_passthrough();
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
