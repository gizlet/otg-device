#include "otg_usb_combo_desc.h"

#include <stdbool.h>
#include <stdint.h>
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

static void verify_config(otg_usb_speed_t speed, bool other_speed) {
  uint8_t buf[OTG_USB_COMBO_CONFIG_DESC_LEN];
  size_t len =
      otg_usb_combo_write_config_desc(buf, sizeof(buf), speed, other_speed);
  CHECK(len == OTG_USB_COMBO_CONFIG_DESC_LEN);
  CHECK(buf[0] == 9u);
  CHECK(buf[1] == (other_speed ? 0x07u : 0x02u));
  CHECK(le16(buf + 2) == len);
  CHECK(buf[4] == OTG_USB_COMBO_ITF_COUNT);
  CHECK(buf[5] == 1u);

  const uint16_t expected_bulk = otg_usb_combo_bulk_mps(speed);
  const uint16_t expected_evt = otg_usb_combo_bth_evt_mps(speed);
  const uint8_t expected_interval = (speed == OTG_USB_SPEED_HIGH) ? 4u : 1u;

  bool seen_ep_in[16] = {0};
  bool seen_ep_out[16] = {0};
  bool seen_itf[OTG_USB_COMBO_ITF_COUNT] = {0};
  int iad_count = 0;
  int current_itf = -1;
  int current_alt = -1;
  int expected_eps = 0;
  int actual_eps = 0;
  bool seen_cdc_union = false;
  bool seen_cdc_eth = false;
  bool seen_uac_hdr = false;
  bool seen_uac_fmt = false;

  size_t off = 9u;
  while (off < len) {
    uint8_t blen = buf[off];
    CHECK(blen >= 2u);
    CHECK(off + blen <= len);
    uint8_t btype = buf[off + 1u];

    if (btype == 0x0Bu) { /* IAD */
      CHECK(blen == 8u);
      CHECK(buf[off + 2u] == (uint8_t)(iad_count * 2));
      CHECK(buf[off + 3u] == 2u);
      iad_count++;
    } else if (btype == 0x04u) { /* Interface */
      CHECK(blen == 9u);
      if (current_itf >= 0) {
        CHECK(actual_eps == expected_eps);
      }
      current_itf = buf[off + 2u];
      current_alt = buf[off + 3u];
      expected_eps = buf[off + 4u];
      actual_eps = 0;
      CHECK(current_itf < OTG_USB_COMBO_ITF_COUNT);
      seen_itf[current_itf] = true;

      if (current_itf == OTG_USB_ITF_BTH_PRIMARY) {
        /* Linux btusb generic match requires E0/01/01 on interface 0. */
        CHECK(buf[off + 5u] == 0xE0u && buf[off + 6u] == 0x01u &&
              buf[off + 7u] == 0x01u);
      } else if (current_itf == OTG_USB_ITF_BTH_ISO) {
        CHECK(current_alt == 0);
        CHECK(buf[off + 5u] == 0xE0u && buf[off + 6u] == 0x01u &&
              buf[off + 7u] == 0x01u);
      } else if (current_itf == OTG_USB_ITF_ECM_CTRL) {
        CHECK(buf[off + 5u] == 0x02u && buf[off + 6u] == 0x06u &&
              buf[off + 7u] == 0x00u);
        CHECK(expected_eps == 0);
      } else if (current_itf == OTG_USB_ITF_ECM_DATA) {
        CHECK(buf[off + 5u] == 0x0Au && buf[off + 6u] == 0x00u &&
              buf[off + 7u] == 0x00u);
      } else if (current_itf == OTG_USB_ITF_UAC_AC) {
        CHECK(buf[off + 5u] == 0x01u && buf[off + 6u] == 0x01u);
      } else if (current_itf == OTG_USB_ITF_UAC_MIC_AS) {
        CHECK(buf[off + 5u] == 0x01u && buf[off + 6u] == 0x02u);
      }
    } else if (btype == 0x05u) { /* Endpoint */
      CHECK(blen == 7u || blen == 9u);
      actual_eps++;
      uint8_t addr = buf[off + 2u];
      uint8_t ep_num = (uint8_t)(addr & 0x0Fu);
      uint8_t xfer = (uint8_t)(buf[off + 3u] & 0x03u);
      uint16_t mps = le16(buf + off + 4u);
      uint8_t interval = buf[off + 6u];
      CHECK(ep_num >= 1u && ep_num <= 15u);
      if (addr & 0x80u) {
        CHECK(!seen_ep_in[ep_num]);
        seen_ep_in[ep_num] = true;
      } else {
        CHECK(!seen_ep_out[ep_num]);
        seen_ep_out[ep_num] = true;
      }

      if (current_itf == OTG_USB_ITF_BTH_ISO) {
        /* Placeholder SCO endpoints must be zero-bandwidth. */
        CHECK(xfer == 0x01u && mps == 0u && interval == expected_interval);
      } else {
        /* Every active endpoint must fit within WL82 HUSB EP1..EP4. */
        CHECK(ep_num <= 4u);
        if (xfer == 0x02u) {
          CHECK(mps == expected_bulk);
        } else if (xfer == 0x03u) {
          CHECK(mps == expected_evt && interval == expected_interval);
        } else if (xfer == 0x01u) {
          CHECK(mps == OTG_USB_UAC_MAX_PACKET_SIZE &&
                interval == expected_interval);
        }
      }
    } else if (btype == 0x24u) { /* CS_INTERFACE */
      uint8_t sub = buf[off + 2u];
      if (current_itf == OTG_USB_ITF_ECM_CTRL && sub == 0x06u) {
        CHECK(blen == 5u);
        CHECK(buf[off + 3u] == OTG_USB_ITF_ECM_CTRL);
        CHECK(buf[off + 4u] == OTG_USB_ITF_ECM_DATA);
        seen_cdc_union = true;
      } else if (current_itf == OTG_USB_ITF_ECM_CTRL && sub == 0x0Fu) {
        CHECK(blen == 13u);
        CHECK(buf[off + 3u] == OTG_USB_STR_ECM_MAC);
        CHECK(le16(buf + off + 8u) == OTG_USB_ECM_MAX_SEGMENT_SIZE);
        seen_cdc_eth = true;
      } else if (current_itf == OTG_USB_ITF_UAC_AC && sub == 0x01u) {
        CHECK(blen == 9u);
        CHECK(le16(buf + off + 5u) == 39u);
        CHECK(buf[off + 7u] == 1u && buf[off + 8u] == OTG_USB_ITF_UAC_MIC_AS);
        seen_uac_hdr = true;
      } else if (current_itf == OTG_USB_ITF_UAC_MIC_AS && sub == 0x02u) {
        CHECK(blen == 11u);
        uint32_t rate = (uint32_t)buf[off + 8u] |
                        ((uint32_t)buf[off + 9u] << 8) |
                        ((uint32_t)buf[off + 10u] << 16);
        CHECK(buf[off + 4u] == OTG_USB_UAC_CHANNELS);
        CHECK(buf[off + 6u] == OTG_USB_UAC_BITS_PER_SAMPLE);
        CHECK(rate == OTG_USB_UAC_SAMPLE_RATE_HZ);
        seen_uac_fmt = true;
      }
    }
    off += blen;
  }

  CHECK(off == len);
  CHECK(actual_eps == expected_eps);
  CHECK(iad_count == 3);
  CHECK(seen_cdc_union && seen_cdc_eth);
  CHECK(seen_uac_hdr && seen_uac_fmt);
  for (int i = 0; i < OTG_USB_COMBO_ITF_COUNT; ++i) {
    CHECK(seen_itf[i]);
  }
}

static void test_device_and_strings(void) {
  uint8_t dev[OTG_USB_DEVICE_DESC_LEN];
  CHECK(otg_usb_combo_write_device_desc(dev, sizeof(dev) - 1u, 0x3654u,
                                        0x40E1u) == 0u);
  CHECK(otg_usb_combo_write_device_desc(dev, sizeof(dev), OTG_USB_COMBO_VID,
                                        OTG_USB_COMBO_PID) == sizeof(dev));
  CHECK(dev[0] == 18u && dev[1] == 0x01u);
  CHECK(le16(dev + 2) == 0x0200u);
  CHECK(dev[4] == 0xEFu && dev[5] == 0x02u && dev[6] == 0x01u);
  CHECK(dev[7] == 64u);
  CHECK(le16(dev + 8) == OTG_USB_COMBO_VID);
  CHECK(le16(dev + 10) == OTG_USB_COMBO_PID);

  uint8_t qual[OTG_USB_DEVICE_QUALIFIER_DESC_LEN];
  CHECK(otg_usb_combo_write_qualifier_desc(qual, sizeof(qual)) == sizeof(qual));
  CHECK(qual[0] == 10u && qual[1] == 0x06u && qual[7] == 64u);

  uint8_t lang[4];
  CHECK(otg_usb_combo_write_lang_desc(lang, sizeof(lang)) == 4u);
  CHECK(lang[0] == 4u && lang[1] == 3u && lang[2] == 0x09u && lang[3] == 0x04u);

  const uint8_t mac[6] = {0x02u, 0xABu, 0xCDu, 0x00u, 0x79u, 0x12u};
  char hex[13];
  otg_usb_combo_format_mac_hex(mac, hex);
  CHECK(strcmp(hex, "02ABCD007912") == 0);

  uint8_t str_desc[64];
  size_t slen = otg_usb_combo_write_string_desc(str_desc, sizeof(str_desc), hex);
  CHECK(slen == 26u);
  CHECK(str_desc[0] == 26u && str_desc[1] == 3u);
  CHECK(str_desc[2] == '0' && str_desc[3] == 0u);
  CHECK(str_desc[24] == '2' && str_desc[25] == 0u);
  CHECK(otg_usb_combo_write_string_desc(str_desc, 10u, hex) == 0u);
}

int main(void) {
  test_device_and_strings();
  verify_config(OTG_USB_SPEED_HIGH, false);
  verify_config(OTG_USB_SPEED_FULL, false);
  verify_config(OTG_USB_SPEED_FULL, true);
  verify_config(OTG_USB_SPEED_HIGH, true);
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
