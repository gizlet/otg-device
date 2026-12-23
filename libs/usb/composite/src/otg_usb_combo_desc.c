#include "otg_usb_combo_desc.h"

#include <string.h>

#define LO(v) ((uint8_t)((v) & 0xFFu))
#define HI(v) ((uint8_t)(((v) >> 8) & 0xFFu))
#define B0(v) ((uint8_t)((v) & 0xFFu))
#define B1(v) ((uint8_t)(((v) >> 8) & 0xFFu))
#define B2(v) ((uint8_t)(((v) >> 16) & 0xFFu))

#define USB_DT_DEVICE_VAL 0x01u
#define USB_DT_CONFIG_VAL 0x02u
#define USB_DT_STRING_VAL 0x03u
#define USB_DT_INTERFACE_VAL 0x04u
#define USB_DT_ENDPOINT_VAL 0x05u
#define USB_DT_QUALIFIER_VAL 0x06u
#define USB_DT_OTHER_SPEED_CONFIG_VAL 0x07u
#define USB_DT_IAD_VAL 0x0Bu
#define USB_DT_CS_INTERFACE_VAL 0x24u
#define USB_DT_CS_ENDPOINT_VAL 0x25u

uint16_t otg_usb_combo_bulk_mps(otg_usb_speed_t speed) {
  return speed == OTG_USB_SPEED_HIGH ? 512u : 64u;
}

uint16_t otg_usb_combo_bth_evt_mps(otg_usb_speed_t speed) {
  return speed == OTG_USB_SPEED_HIGH ? 64u : 16u;
}

size_t otg_usb_combo_write_device_desc(uint8_t* out, size_t cap,
                                       uint16_t vid, uint16_t pid) {
  if (out == NULL || cap < OTG_USB_DEVICE_DESC_LEN) return 0u;
  const uint8_t desc[OTG_USB_DEVICE_DESC_LEN] = {
      OTG_USB_DEVICE_DESC_LEN,
      USB_DT_DEVICE_VAL,
      0x00u,
      0x02u, /* bcdUSB 2.00 */
      0xEFu, /* Miscellaneous Device Class (IAD composite) */
      0x02u, /* Common Class */
      0x01u, /* Interface Association Descriptor */
      64u,   /* bMaxPacketSize0 */
      LO(vid),
      HI(vid),
      LO(pid),
      HI(pid),
      LO(OTG_USB_COMBO_BCD_DEVICE),
      HI(OTG_USB_COMBO_BCD_DEVICE),
      OTG_USB_STR_MANUFACTURER,
      OTG_USB_STR_PRODUCT,
      OTG_USB_STR_SERIAL,
      1u, /* bNumConfigurations */
  };
  memcpy(out, desc, sizeof(desc));
  return sizeof(desc);
}

size_t otg_usb_combo_write_qualifier_desc(uint8_t* out, size_t cap) {
  if (out == NULL || cap < OTG_USB_DEVICE_QUALIFIER_DESC_LEN) return 0u;
  const uint8_t desc[OTG_USB_DEVICE_QUALIFIER_DESC_LEN] = {
      OTG_USB_DEVICE_QUALIFIER_DESC_LEN,
      USB_DT_QUALIFIER_VAL,
      0x00u,
      0x02u, /* bcdUSB 2.00 */
      0xEFu,
      0x02u,
      0x01u,
      64u,
      1u,
      0u,
  };
  memcpy(out, desc, sizeof(desc));
  return sizeof(desc);
}

size_t otg_usb_combo_write_config_desc(uint8_t* out, size_t cap,
                                       otg_usb_speed_t speed,
                                       bool other_speed) {
  if (out == NULL || cap < OTG_USB_COMBO_CONFIG_DESC_LEN) return 0u;

  const uint16_t bulk_mps = otg_usb_combo_bulk_mps(speed);
  const uint16_t evt_mps = otg_usb_combo_bth_evt_mps(speed);
  /* 1 ms polling in both speeds: 2^(4-1) * 125 us in HS, 1 * 1 ms in FS. */
  const uint8_t one_ms_interval = (speed == OTG_USB_SPEED_HIGH) ? 4u : 1u;
  const uint8_t config_type =
      other_speed ? USB_DT_OTHER_SPEED_CONFIG_VAL : USB_DT_CONFIG_VAL;
  /* UAC AC header (9) + IT (12) + FU (9) + OT (9) = 39 bytes. */
  const uint16_t uac_ac_total = 39u;

  const uint8_t desc[OTG_USB_COMBO_CONFIG_DESC_LEN] = {
      /* ---- Configuration Descriptor (9) ---- */
      9u, config_type,
      LO(OTG_USB_COMBO_CONFIG_DESC_LEN), HI(OTG_USB_COMBO_CONFIG_DESC_LEN),
      OTG_USB_COMBO_ITF_COUNT, 1u, 0u,
      0x80u, /* Bus-powered */
      250u,  /* 500 mA max (Wi-Fi + BT + MCU) */

      /* ---- Function 0: Bluetooth / BLE Primary Controller (61) ---- */
      /* IAD: Interfaces 0..1 */
      8u, USB_DT_IAD_VAL, OTG_USB_ITF_BTH_PRIMARY, 2u,
      0xE0u, 0x01u, 0x01u, 0u,
      /* Interface 0, Alt 0: HCI Event + ACL */
      9u, USB_DT_INTERFACE_VAL, OTG_USB_ITF_BTH_PRIMARY, 0u, 3u,
      0xE0u, 0x01u, 0x01u, 0u,
      /* EP 0x82: HCI Event Interrupt IN */
      7u, USB_DT_ENDPOINT_VAL, OTG_USB_EP_BTH_EVT_IN, 0x03u,
      LO(evt_mps), HI(evt_mps), one_ms_interval,
      /* EP 0x02: HCI ACL Bulk OUT */
      7u, USB_DT_ENDPOINT_VAL, OTG_USB_EP_BTH_ACL_OUT, 0x02u,
      LO(bulk_mps), HI(bulk_mps), 0u,
      /* EP 0x84: HCI ACL Bulk IN */
      7u, USB_DT_ENDPOINT_VAL, OTG_USB_EP_BTH_ACL_IN, 0x02u,
      LO(bulk_mps), HI(bulk_mps), 0u,
      /* Interface 1, Alt 0 only: Zero-bandwidth SCO ISO placeholder */
      9u, USB_DT_INTERFACE_VAL, OTG_USB_ITF_BTH_ISO, 0u, 2u,
      0xE0u, 0x01u, 0x01u, 0u,
      /* EP 0x05: SCO ISO OUT (zero bandwidth) */
      7u, USB_DT_ENDPOINT_VAL, OTG_USB_EP_BTH_SCO_OUT, 0x01u,
      0x00u, 0x00u, one_ms_interval,
      /* EP 0x85: SCO ISO IN (zero bandwidth) */
      7u, USB_DT_ENDPOINT_VAL, OTG_USB_EP_BTH_SCO_IN, 0x01u,
      0x00u, 0x00u, one_ms_interval,

      /* ---- Function 1: Wi-Fi Ethernet via CDC-ECM (72) ---- */
      /* IAD: Interfaces 2..3 */
      8u, USB_DT_IAD_VAL, OTG_USB_ITF_ECM_CTRL, 2u,
      0x02u, 0x06u, 0x00u, 0u,
      /* Interface 2, Alt 0: CDC-ECM Control (notification EP omitted) */
      9u, USB_DT_INTERFACE_VAL, OTG_USB_ITF_ECM_CTRL, 0u, 0u,
      0x02u, 0x06u, 0x00u, 0u,
      /* CDC Header Functional Descriptor (bcdCDC 1.10) */
      5u, USB_DT_CS_INTERFACE_VAL, 0x00u, 0x10u, 0x01u,
      /* CDC Union Functional Descriptor (Control=2, Data=3) */
      5u, USB_DT_CS_INTERFACE_VAL, 0x06u,
      OTG_USB_ITF_ECM_CTRL, OTG_USB_ITF_ECM_DATA,
      /* CDC Ethernet Networking Functional Descriptor */
      13u, USB_DT_CS_INTERFACE_VAL, 0x0Fu,
      OTG_USB_STR_ECM_MAC,
      0x00u, 0x00u, 0x00u, 0x00u, /* bmEthernetStatistics */
      LO(OTG_USB_ECM_MAX_SEGMENT_SIZE), HI(OTG_USB_ECM_MAX_SEGMENT_SIZE),
      0x00u, 0x00u, /* wNumberMCFilters */
      0x00u,        /* bNumberPowerFilters */
      /* Interface 3, Alt 0: CDC Data (idle, zero endpoints) */
      9u, USB_DT_INTERFACE_VAL, OTG_USB_ITF_ECM_DATA, 0u, 0u,
      0x0Au, 0x00u, 0x00u, 0u,
      /* Interface 3, Alt 1: CDC Data (active, Bulk OUT/IN) */
      9u, USB_DT_INTERFACE_VAL, OTG_USB_ITF_ECM_DATA, 1u, 2u,
      0x0Au, 0x00u, 0x00u, 0u,
      /* EP 0x01: CDC-ECM Bulk OUT */
      7u, USB_DT_ENDPOINT_VAL, OTG_USB_EP_ECM_OUT, 0x02u,
      LO(bulk_mps), HI(bulk_mps), 0u,
      /* EP 0x81: CDC-ECM Bulk IN */
      7u, USB_DT_ENDPOINT_VAL, OTG_USB_EP_ECM_IN, 0x02u,
      LO(bulk_mps), HI(bulk_mps), 0u,

      /* ---- Function 2: Microphone via UAC 1.0 (108) ---- */
      /* IAD: Interfaces 4..5 */
      8u, USB_DT_IAD_VAL, OTG_USB_ITF_UAC_AC, 2u,
      0x01u, 0x01u, 0x00u, OTG_USB_STR_UAC_MIC,
      /* Interface 4, Alt 0: AudioControl */
      9u, USB_DT_INTERFACE_VAL, OTG_USB_ITF_UAC_AC, 0u, 0u,
      0x01u, 0x01u, 0x00u, OTG_USB_STR_UAC_MIC,
      /* CS AC Interface Header (bcdADC 1.00, 1 streaming interface = 5) */
      9u, USB_DT_CS_INTERFACE_VAL, 0x01u, 0x00u, 0x01u,
      LO(uac_ac_total), HI(uac_ac_total), 1u, OTG_USB_ITF_UAC_MIC_AS,
      /* CS Input Terminal: Microphone (0x0201), 1 channel */
      12u, USB_DT_CS_INTERFACE_VAL, 0x02u, OTG_USB_UAC_IT_MIC_ID,
      0x01u, 0x02u, 0x00u, OTG_USB_UAC_CHANNELS,
      0x00u, 0x00u, 0x00u, 0x00u,
      /* CS Feature Unit: Master Mute (bit 0) + Volume (bit 1) */
      9u, USB_DT_CS_INTERFACE_VAL, 0x06u, OTG_USB_UAC_FU_MIC_ID,
      OTG_USB_UAC_IT_MIC_ID, 1u, 0x03u, 0x00u, 0x00u,
      /* CS Output Terminal: USB Streaming (0x0101) */
      9u, USB_DT_CS_INTERFACE_VAL, 0x03u, OTG_USB_UAC_OT_MIC_ID,
      0x01u, 0x01u, 0x00u, OTG_USB_UAC_FU_MIC_ID, 0x00u,
      /* Interface 5, Alt 0: AudioStreaming (idle, zero bandwidth) */
      9u, USB_DT_INTERFACE_VAL, OTG_USB_ITF_UAC_MIC_AS, 0u, 0u,
      0x01u, 0x02u, 0x00u, 0u,
      /* Interface 5, Alt 1: AudioStreaming (active, 16 kHz S16LE mono) */
      9u, USB_DT_INTERFACE_VAL, OTG_USB_ITF_UAC_MIC_AS, 1u, 1u,
      0x01u, 0x02u, 0x00u, 0u,
      /* CS AS General: TerminalLink=3, Delay=1, PCM=0x0001 */
      7u, USB_DT_CS_INTERFACE_VAL, 0x01u, OTG_USB_UAC_OT_MIC_ID,
      1u, 0x01u, 0x00u,
      /* CS Format Type I: 1 ch, 2B subframe, 16-bit, 16000 Hz */
      11u, USB_DT_CS_INTERFACE_VAL, 0x02u, 0x01u,
      OTG_USB_UAC_CHANNELS,
      (uint8_t)(OTG_USB_UAC_BITS_PER_SAMPLE / 8u),
      OTG_USB_UAC_BITS_PER_SAMPLE,
      1u,
      B0(OTG_USB_UAC_SAMPLE_RATE_HZ),
      B1(OTG_USB_UAC_SAMPLE_RATE_HZ),
      B2(OTG_USB_UAC_SAMPLE_RATE_HZ),
      /* Standard Audio ISO IN Endpoint (0x83, Async) */
      9u, USB_DT_ENDPOINT_VAL, OTG_USB_EP_UAC_MIC_IN, 0x05u,
      LO(OTG_USB_UAC_MAX_PACKET_SIZE), HI(OTG_USB_UAC_MAX_PACKET_SIZE),
      one_ms_interval, 0x00u, 0x00u,
      /* CS Audio Data Endpoint General */
      7u, USB_DT_CS_ENDPOINT_VAL, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u,
  };

  _Static_assert(sizeof(desc) == OTG_USB_COMBO_CONFIG_DESC_LEN,
                 "config descriptor length mismatch");
  memcpy(out, desc, sizeof(desc));
  return sizeof(desc);
}

size_t otg_usb_combo_write_lang_desc(uint8_t* out, size_t cap) {
  if (out == NULL || cap < 4u) return 0u;
  out[0] = 4u;
  out[1] = USB_DT_STRING_VAL;
  out[2] = 0x09u; /* English (US) 0x0409 */
  out[3] = 0x04u;
  return 4u;
}

size_t otg_usb_combo_write_string_desc(uint8_t* out, size_t cap,
                                       const char* ascii) {
  if (out == NULL || ascii == NULL || cap < 2u) return 0u;
  size_t chars = strlen(ascii);
  /* USB string descriptor bLength is one byte, so at most 126 UTF-16 chars. */
  if (chars > 126u) chars = 126u;
  size_t total = 2u + chars * 2u;
  if (cap < total) return 0u;
  out[0] = (uint8_t)total;
  out[1] = USB_DT_STRING_VAL;
  for (size_t i = 0u; i < chars; ++i) {
    out[2u + i * 2u] = (uint8_t)ascii[i];
    out[2u + i * 2u + 1u] = 0u;
  }
  return total;
}

void otg_usb_combo_format_mac_hex(const uint8_t mac[6], char out[13]) {
  static const char kHex[] = "0123456789ABCDEF";
  if (out == NULL) return;
  if (mac == NULL) {
    memset(out, '0', 12u);
    out[12] = '\0';
    return;
  }
  for (size_t i = 0u; i < 6u; ++i) {
    out[i * 2u] = kHex[(mac[i] >> 4) & 0x0Fu];
    out[i * 2u + 1u] = kHex[mac[i] & 0x0Fu];
  }
  out[12] = '\0';
}
