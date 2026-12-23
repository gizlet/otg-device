#ifndef OTG_WIFI_BRIDGE_H
#define OTG_WIFI_BRIDGE_H

/*
 * Portable Layer-2 Ethernet bridge between a USB CDC-ECM host interface and
 * a board's Wi-Fi station (STA) radio, with an in-band link-local control
 * responder at 169.254.79.12 (UDP port 7912).
 *
 * The USB Ethernet interface advertises the same MAC address as the Wi-Fi STA,
 * so the host runs its own DHCP/IPv4/IPv6 stack over 802.11 3-address mode
 * with no NAT or custom host kernel driver. A derived locally-administered
 * virtual MAC answers ARP and UDP/7912 control commands for 169.254.79.12 so
 * the host can scan/join/disconnect Wi-Fi and query/drive the board LED and
 * button over standard sockets.
 */

#include "core/h2_pal_errors.h"
#include "otg_usb_ecm_frame.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTG_WIFI_CTRL_IP_0 169u
#define OTG_WIFI_CTRL_IP_1 254u
#define OTG_WIFI_CTRL_IP_2 79u
#define OTG_WIFI_CTRL_IP_3 12u
#define OTG_WIFI_CTRL_UDP_PORT 7912u

#define OTG_WIFI_SSID_MAX 32u
#define OTG_WIFI_PSK_MAX 63u
#define OTG_WIFI_SCAN_MAX 12u
#define OTG_WIFI_CTRL_REPLY_MAX 1024u

typedef enum otg_wifi_link_state {
  OTG_WIFI_LINK_DOWN = 0,
  OTG_WIFI_LINK_CONNECTING = 1,
  OTG_WIFI_LINK_UP = 2,
} otg_wifi_link_state_t;

typedef enum otg_wifi_led_mode {
  OTG_WIFI_LED_AUTO = 0,
  OTG_WIFI_LED_ON = 1,
  OTG_WIFI_LED_OFF = 2,
} otg_wifi_led_mode_t;

typedef struct otg_wifi_scan_entry {
  char ssid[OTG_WIFI_SSID_MAX + 1u];
  int8_t rssi;
  uint8_t channel;
  uint8_t auth_mode;
} otg_wifi_scan_entry_t;

typedef struct otg_wifi_status {
  otg_wifi_link_state_t link;
  char ssid[OTG_WIFI_SSID_MAX + 1u];
  int8_t rssi;
  uint8_t channel;
  otg_wifi_led_mode_t led_mode;
  bool button_pressed;
  uint32_t button_presses;
} otg_wifi_status_t;

/** Outgoing Ethernet frame port (implemented by USB CDC-ECM and Wi-Fi L2). */
typedef struct otg_net_port {
  void* user;
  h2_pal_result_t (*send)(void* user, const uint8_t* frame, size_t len);
} otg_net_port_t;

/** Incoming Ethernet frame callback. */
typedef struct otg_net_sink {
  void* user;
  void (*receive)(void* user, const uint8_t* frame, size_t len);
  void (*writable)(void* user);
} otg_net_sink_t;

/** Board/driver Wi-Fi + LED + Button control callbacks. */
typedef struct otg_wifi_ctrl_ops {
  void* user;
  h2_pal_result_t (*connect)(void* user, const char* ssid, const char* psk);
  h2_pal_result_t (*disconnect)(void* user);
  h2_pal_result_t (*start_scan)(void* user);
  size_t (*get_scan_results)(void* user, otg_wifi_scan_entry_t* out,
                             size_t max_entries);
  void (*get_status)(void* user, otg_wifi_status_t* out);
  h2_pal_result_t (*set_led_mode)(void* user, otg_wifi_led_mode_t mode);
} otg_wifi_ctrl_ops_t;

typedef struct otg_wifi_bridge_stats {
  uint32_t host_to_wifi;
  uint32_t wifi_to_host;
  uint32_t ctrl_arp_replies;
  uint32_t ctrl_udp_replies;
  uint32_t dropped_no_link;
  uint32_t dropped_bad_frame;
  uint32_t dropped_tx_err;
} otg_wifi_bridge_stats_t;

typedef struct otg_wifi_bridge {
  uint8_t sta_mac[6];
  uint8_t ctrl_mac[6];
  const otg_net_port_t* host_tx;
  const otg_net_port_t* wifi_tx;
  const otg_wifi_ctrl_ops_t* ctrl;
  uint16_t ip_id;
  otg_wifi_bridge_stats_t stats;
  char ctrl_reply_body[OTG_WIFI_CTRL_REPLY_MAX];
  uint8_t ctrl_reply_frame[OTG_USB_ECM_MAX_FRAME_LEN];
} otg_wifi_bridge_t;

/**
 * Initialize the bridge with the board's 6-byte Wi-Fi STA MAC address.
 * Derives a distinct locally-administered virtual MAC for 169.254.79.12.
 */
void otg_wifi_bridge_init(otg_wifi_bridge_t* bridge, const uint8_t sta_mac[6],
                          const otg_net_port_t* host_tx,
                          const otg_net_port_t* wifi_tx,
                          const otg_wifi_ctrl_ops_t* ctrl);

/** Handle one complete Ethernet frame received from the USB CDC-ECM host. */
void otg_wifi_bridge_on_host_frame(otg_wifi_bridge_t* bridge,
                                   const uint8_t* frame, size_t len);

/** Handle one complete Ethernet frame received from the Wi-Fi STA radio. */
void otg_wifi_bridge_on_wifi_frame(otg_wifi_bridge_t* bridge,
                                   const uint8_t* frame, size_t len);

#ifdef __cplusplus
}
#endif

#endif
