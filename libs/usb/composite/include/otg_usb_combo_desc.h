#ifndef OTG_USB_COMBO_DESC_H
#define OTG_USB_COMBO_DESC_H

/*
 * Standard USB 2.0 composite descriptors for the combo accessory:
 *
 *   IAD 0 (Interfaces 0..1): Bluetooth / BLE primary controller (E0/01/01)
 *     - Interface 0: Event INT IN (0x82), ACL BULK OUT (0x02), ACL BULK IN (0x84)
 *     - Interface 1: Zero-bandwidth SCO ISO placeholder (0x05 / 0x85, wMaxPacketSize=0)
 *       so Linux btusb claims interfaces 0..1 without colliding with other classes.
 *   IAD 1 (Interfaces 2..3): Wi-Fi Ethernet adapter via CDC-ECM (02/06/00 + 0A/00/00)
 *     - Interface 2: CDC Control (no optional interrupt notification endpoint)
 *     - Interface 3: Alt 0 idle, Alt 1 Data BULK OUT (0x01) + BULK IN (0x81)
 *   IAD 2 (Interfaces 4..5): Microphone via UAC 1.0 (01/01/00 + 01/02/00)
 *     - Interface 4: AudioControl (Mic IT -> Mute/Vol FU -> USB Streaming OT)
 *     - Interface 5: Alt 0 idle, Alt 1 AudioStreaming ISO IN (0x83, 16 kHz S16LE mono)
 *
 * Active endpoints fit inside 4 hardware endpoint numbers (EP1..EP4), matching
 * controllers such as JieLi WL82 HUSB whose SDK exposes EP1..EP4.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* USB identifiers (Zhuhai Jieli Technology VID; host binds strictly by class). */
#define OTG_USB_COMBO_VID 0x3654u
#define OTG_USB_COMBO_PID 0x40E1u
#define OTG_USB_COMBO_BCD_DEVICE 0x0100u

/* Interface numbers. Bluetooth primary MUST stay on interface 0 for btusb. */
enum otg_usb_combo_itf {
  OTG_USB_ITF_BTH_PRIMARY = 0,
  OTG_USB_ITF_BTH_ISO = 1,
  OTG_USB_ITF_ECM_CTRL = 2,
  OTG_USB_ITF_ECM_DATA = 3,
  OTG_USB_ITF_UAC_AC = 4,
  OTG_USB_ITF_UAC_MIC_AS = 5,
  OTG_USB_COMBO_ITF_COUNT = 6,
};

/* Active endpoint addresses (hardware EP1..EP4) plus zero-BW SCO placeholder. */
#define OTG_USB_EP_ECM_OUT 0x01u
#define OTG_USB_EP_ECM_IN 0x81u
#define OTG_USB_EP_BTH_ACL_OUT 0x02u
#define OTG_USB_EP_BTH_EVT_IN 0x82u
#define OTG_USB_EP_UAC_MIC_IN 0x83u
#define OTG_USB_EP_BTH_ACL_IN 0x84u
/* Zero-bandwidth placeholder in Interface 1 Alt 0 only; never armed in HW. */
#define OTG_USB_EP_BTH_SCO_OUT 0x05u
#define OTG_USB_EP_BTH_SCO_IN 0x85u

/* UAC 1.0 audio entity IDs and PCM format. */
#define OTG_USB_UAC_IT_MIC_ID 1u
#define OTG_USB_UAC_FU_MIC_ID 2u
#define OTG_USB_UAC_OT_MIC_ID 3u
#define OTG_USB_UAC_SAMPLE_RATE_HZ 16000u
#define OTG_USB_UAC_CHANNELS 1u
#define OTG_USB_UAC_BITS_PER_SAMPLE 16u
#define OTG_USB_UAC_NOMINAL_FRAME_BYTES \
  ((OTG_USB_UAC_SAMPLE_RATE_HZ / 1000u) * OTG_USB_UAC_CHANNELS * \
   (OTG_USB_UAC_BITS_PER_SAMPLE / 8u))
#define OTG_USB_UAC_MAX_PACKET_SIZE (OTG_USB_UAC_NOMINAL_FRAME_BYTES + 4u)

/* CDC-ECM maximum Ethernet frame length (14B header + 1500B payload, no FCS). */
#define OTG_USB_ECM_MAX_SEGMENT_SIZE 1514u

/* String descriptor indices. */
enum otg_usb_combo_str {
  OTG_USB_STR_LANG = 0,
  OTG_USB_STR_MANUFACTURER = 1,
  OTG_USB_STR_PRODUCT = 2,
  OTG_USB_STR_SERIAL = 3,
  OTG_USB_STR_ECM_MAC = 4,
  OTG_USB_STR_UAC_MIC = 5,
  OTG_USB_STR_COUNT = 6,
};

#define OTG_USB_DEVICE_DESC_LEN 18u
#define OTG_USB_DEVICE_QUALIFIER_DESC_LEN 10u
#define OTG_USB_COMBO_CONFIG_DESC_LEN 250u

typedef enum otg_usb_speed {
  OTG_USB_SPEED_FULL = 0,
  OTG_USB_SPEED_HIGH = 1,
} otg_usb_speed_t;

/** Bulk max packet size for the negotiated bus speed (512 HS, 64 FS). */
uint16_t otg_usb_combo_bulk_mps(otg_usb_speed_t speed);

/** Bluetooth interrupt event max packet size (64 HS, 16 FS). */
uint16_t otg_usb_combo_bth_evt_mps(otg_usb_speed_t speed);

/** Write the 18-byte USB 2.0 device descriptor. */
size_t otg_usb_combo_write_device_desc(uint8_t* out, size_t cap,
                                       uint16_t vid, uint16_t pid);

/** Write the 10-byte USB 2.0 device qualifier descriptor. */
size_t otg_usb_combo_write_qualifier_desc(uint8_t* out, size_t cap);

/**
 * Write the complete 250-byte configuration (or other-speed configuration when
 * @p other_speed is true) descriptor for @p speed.
 */
size_t otg_usb_combo_write_config_desc(uint8_t* out, size_t cap,
                                       otg_usb_speed_t speed,
                                       bool other_speed);

/**
 * Write a UTF-16LE USB string descriptor for an ASCII string.
 * Returns the byte length written, or 0 if @p out is too small or invalid.
 */
size_t otg_usb_combo_write_string_desc(uint8_t* out, size_t cap,
                                       const char* ascii);

/** Format a 6-byte MAC address as 12 uppercase hex characters + NUL. */
void otg_usb_combo_format_mac_hex(const uint8_t mac[6], char out[13]);

/** Write the 4-byte English (US) language ID string descriptor (index 0). */
size_t otg_usb_combo_write_lang_desc(uint8_t* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
