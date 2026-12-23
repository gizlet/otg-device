#ifndef OTG_AC7912_DONGLE_APP_CONFIG_H
#define OTG_AC7912_DONGLE_APP_CONFIG_H

/* ============================================================================
 * JieLi AC7912AB OTG Dongle (WL82, QFN68) standalone firmware configuration.
 *
 * Hardware facts verified against AC7912-dongle-1217.pdf:
 *   - 8 MB SiP SDRAM
 *   - 8 MB SPI NOR flash (P25Q64SH) with WPN/HOLDN tied to V33 -> 2-line SPI
 *     only (CONFIG_FLASH_FOUR_WIDTH_ENABLE MUST remain undefined).
 *   - 24 MHz crystal (OSC0)
 *   - HUSB (USB1) routed to Type-C D+/D- (High-Speed device, FUSB_MODE = 0)
 *   - FUSB (USB0) routed to Type-C SBU1/SBU2 + TP6/TP7 (flashing adapter)
 *   - MIC3 analog MEMS mic on PH9 (MIC1P) / PH8 (MIC1N)
 *   - LED2 blue LED on PC10 (active-HIGH)
 *   - K2 user button / 8s reset on PB1 (active-LOW)
 *   - Debug UART2 TX on PB3 (CON4 pin 2, 1 Mbps)
 * ============================================================================
 */

#define __SDRAM_SIZE__ (8 * 1024 * 1024)
#define __FLASH_SIZE__ (8 * 1024 * 1024)

/* Standalone single-bank NOR flash layout (no H2Loader). */
#define CONFIG_DOUBLE_BANK_ENABLE 0

/* TIMER5 exclusively backs the GizOS PAL 64-bit monotonic clock. */
#define H2_JIELI_CLOCK_TIMER5 1

/* Keep crystal oscillator and RF awake continuously for USB + BT + Wi-Fi. */
#define TCFG_LOWPOWER_BTOSC_DISABLE 0
#define TCFG_LOWPOWER_LOWPOWER_SEL 0
#define TCFG_LOWPOWER_VDDIOM_LEVEL VDDIOM_VOL_32V
#define TCFG_LOWPOWER_VDDIOW_LEVEL VDDIOW_VOL_21V
#define VDC14_VOL_SEL_LEVEL VDC14_VOL_SEL_140V
#define SYSVDD_VOL_SEL_LEVEL SYSVDD_VOL_SEL_126V

#define CONFIG_RF_TRIM_CODE_AT_RAM
#define CONFIG_DEBUG_ENABLE

#if !defined(CONFIG_DEBUG_ENABLE) || defined(CONFIG_LIB_DEBUG_DISABLE)
#define LIB_DEBUG 0
#else
#define LIB_DEBUG 1
#endif
#define CONFIG_DEBUG_LIB(value) ((value) & LIB_DEBUG)

/* ---- Networking & Wi-Fi ------------------------------------------------- */
#define CONFIG_NET_ENABLE 1
#define CONFIG_WIFI_ENABLE 1

/* ---- Bluetooth 5.0 (Classic BR/EDR + BLE, standard HCI controller) ------ */
#define CONFIG_BT_ENABLE 1
#define CONFIG_BT_MODE BT_NORMAL
#define TCFG_USER_BLE_ENABLE 1
#define TCFG_USER_BT_CLASSIC_ENABLE 1
#define TCFG_USER_EMITTER_ENABLE 1
#define CONFIG_BT_RX_BUFF_SIZE 0
#define CONFIG_BT_TX_BUFF_SIZE 0
#define TRANS_DATA_EN 0
#define TRANS_MULTI_BLE_EN 0
#define TRANS_MULTI_BLE_SLAVE_NUMS 0
#define TRANS_MULTI_BLE_MASTER_NUMS 0
#define BT_NET_CENTRAL_EN 0
#define BT_NET_HID_EN 0
#define CONFIG_BLE_MESH_ENABLE 0
#define APP_NONCONN_24G 0
#define TCFG_BLE_SECURITY_EN 0
#define RCSP_MODE 0

/* ---- Audio (analog MEMS microphone on MIC1P/MIC1N -> PCM encoder) ------- */
#define CONFIG_AUDIO_ENABLE 1
#define CONFIG_PCM_ENC_ENABLE 1
#define AUDIO_ENC_SAMPLE_SOURCE_MIC 0
#define CONFIG_AUDIO_ENC_SAMPLE_SOURCE AUDIO_ENC_SAMPLE_SOURCE_MIC
#define CONFIG_AUDIO_ADC_CHANNEL_L 1
#define CONFIG_AUDIO_ADC_GAIN 100

/* ---- USB High-Speed composite device (custom HUSB stack on USB1) -------- */
#define CONFIG_USB_ENABLE 1
#define TCFG_PC_ENABLE 1
#define USB_PC_NO_APP_MODE 0
#define USB_MALLOC_ENABLE 1
#define USB_DEVICE_CLASS_CONFIG 0
#define USB_DEVICE_CLASS_CONFIG_2_0 0
#define TCFG_HOST_AUDIO_ENABLE 0
#define TCFG_HOST_UVC_ENABLE 0
#define TCFG_HID_HOST_ENABLE 0
#define TCFG_UDISK_ENABLE 0

#include "usb_std_class_def.h"
#include "usb_common_def.h"

#endif
