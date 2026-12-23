#include "otg_wifi_bridge.h"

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

static uint16_t be16(const uint8_t* p) {
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

typedef struct sink_cap {
  uint8_t last[OTG_USB_ECM_MAX_FRAME_LEN];
  size_t last_len;
  int count;
} sink_cap_t;

static h2_pal_result_t cap_send(void* user, const uint8_t* frame, size_t len) {
  sink_cap_t* cap = user;
  if (len <= sizeof(cap->last)) {
    memcpy(cap->last, frame, len);
    cap->last_len = len;
  }
  cap->count++;
  return H2_PAL_OK;
}

typedef struct fake_ctrl {
  otg_wifi_status_t status;
  char last_ssid[OTG_WIFI_SSID_MAX + 1u];
  char last_psk[OTG_WIFI_PSK_MAX + 1u];
  int scans;
  int disconnects;
} fake_ctrl_t;

static h2_pal_result_t fake_connect(void* user, const char* ssid,
                                    const char* psk) {
  fake_ctrl_t* c = user;
  snprintf(c->last_ssid, sizeof(c->last_ssid), "%s", ssid);
  snprintf(c->last_psk, sizeof(c->last_psk), "%s", psk);
  c->status.link = OTG_WIFI_LINK_CONNECTING;
  snprintf(c->status.ssid, sizeof(c->status.ssid), "%s", ssid);
  return H2_PAL_OK;
}

static h2_pal_result_t fake_disconnect(void* user) {
  fake_ctrl_t* c = user;
  c->disconnects++;
  c->status.link = OTG_WIFI_LINK_DOWN;
  c->status.ssid[0] = '\0';
  return H2_PAL_OK;
}

static h2_pal_result_t fake_start_scan(void* user) {
  fake_ctrl_t* c = user;
  c->scans++;
  return H2_PAL_OK;
}

static size_t fake_get_scan(void* user, otg_wifi_scan_entry_t* out,
                            size_t max_entries) {
  (void)user;
  if (max_entries == 0u) return 0u;
  snprintf(out[0].ssid, sizeof(out[0].ssid), "TestAP");
  out[0].rssi = -48;
  out[0].channel = 6u;
  out[0].auth_mode = 3u;
  return 1u;
}

static void fake_get_status(void* user, otg_wifi_status_t* out) {
  fake_ctrl_t* c = user;
  *out = c->status;
}

static h2_pal_result_t fake_set_led(void* user, otg_wifi_led_mode_t mode) {
  fake_ctrl_t* c = user;
  c->status.led_mode = mode;
  return H2_PAL_OK;
}

static size_t build_udp_ctrl_frame(uint8_t* out, const uint8_t dst_mac[6],
                                   const uint8_t src_mac[6], const char* text) {
  size_t plen = strlen(text);
  size_t udp_len = 8u + plen;
  size_t ip_len = 20u + udp_len;
  memset(out, 0, 14u + ip_len);
  memcpy(out + 0u, dst_mac, 6u);
  memcpy(out + 6u, src_mac, 6u);
  out[12] = 0x08u;
  out[13] = 0x00u;
  uint8_t* ip = out + 14u;
  ip[0] = 0x45u;
  ip[2] = (uint8_t)(ip_len >> 8);
  ip[3] = (uint8_t)(ip_len & 0xFFu);
  ip[8] = 64u;
  ip[9] = 17u;
  ip[12] = 169u;
  ip[13] = 254u;
  ip[14] = 79u;
  ip[15] = 1u;
  ip[16] = OTG_WIFI_CTRL_IP_0;
  ip[17] = OTG_WIFI_CTRL_IP_1;
  ip[18] = OTG_WIFI_CTRL_IP_2;
  ip[19] = OTG_WIFI_CTRL_IP_3;
  uint8_t* udp = ip + 20u;
  udp[0] = 0x30u;
  udp[1] = 0x39u; /* src port 12345 */
  udp[2] = (uint8_t)(OTG_WIFI_CTRL_UDP_PORT >> 8);
  udp[3] = (uint8_t)(OTG_WIFI_CTRL_UDP_PORT & 0xFFu);
  udp[4] = (uint8_t)(udp_len >> 8);
  udp[5] = (uint8_t)(udp_len & 0xFFu);
  memcpy(udp + 8u, text, plen);
  return 14u + ip_len;
}

static void test_arp_and_udp_control(void) {
  const uint8_t sta_mac[6] = {0x10u, 0x20u, 0x30u, 0x40u, 0x50u, 0x60u};
  const uint8_t host_mac[6] = {0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xEEu, 0xFFu};
  sink_cap_t host_cap = {0};
  sink_cap_t wifi_cap = {0};
  fake_ctrl_t ctrl_state = {
      .status = {.link = OTG_WIFI_LINK_DOWN,
                 .led_mode = OTG_WIFI_LED_AUTO,
                 .button_pressed = true,
                 .button_presses = 3u},
  };
  const otg_net_port_t host_port = {.user = &host_cap, .send = cap_send};
  const otg_net_port_t wifi_port = {.user = &wifi_cap, .send = cap_send};
  const otg_wifi_ctrl_ops_t ops = {
      .user = &ctrl_state,
      .connect = fake_connect,
      .disconnect = fake_disconnect,
      .start_scan = fake_start_scan,
      .get_scan_results = fake_get_scan,
      .get_status = fake_get_status,
      .set_led_mode = fake_set_led,
  };

  otg_wifi_bridge_t bridge;
  otg_wifi_bridge_init(&bridge, sta_mac, &host_port, &wifi_port, &ops);
  CHECK(memcmp(bridge.ctrl_mac, sta_mac, 6u) != 0);
  CHECK((bridge.ctrl_mac[0] & 0x03u) == 0x02u); /* locally admin unicast */

  /* ARP request for 169.254.79.12 gets answered locally. */
  uint8_t arp[42] = {0};
  memset(arp, 0xFF, 6u);
  memcpy(arp + 6u, host_mac, 6u);
  arp[12] = 0x08u;
  arp[13] = 0x06u;
  arp[15] = 1u;
  arp[16] = 0x08u;
  arp[18] = 6u;
  arp[19] = 4u;
  arp[21] = 1u;
  memcpy(arp + 22u, host_mac, 6u);
  arp[28] = 169u;
  arp[29] = 254u;
  arp[30] = 79u;
  arp[31] = 1u;
  arp[38] = OTG_WIFI_CTRL_IP_0;
  arp[39] = OTG_WIFI_CTRL_IP_1;
  arp[40] = OTG_WIFI_CTRL_IP_2;
  arp[41] = OTG_WIFI_CTRL_IP_3;
  otg_wifi_bridge_on_host_frame(&bridge, arp, sizeof(arp));
  CHECK(host_cap.count == 1 && wifi_cap.count == 0);
  CHECK(bridge.stats.ctrl_arp_replies == 1u);
  CHECK(memcmp(host_cap.last + 6u, bridge.ctrl_mac, 6u) == 0);
  CHECK(be16(host_cap.last + 20u) == 2u); /* ARP Reply */

  /* UDP CONNECT with tab-separated SSID containing space + valid PSK. */
  uint8_t udp_req[256];
  size_t ulen = build_udp_ctrl_frame(udp_req, bridge.ctrl_mac, host_mac,
                                     "CONNECT My Home\tsecretpass123\n");
  otg_wifi_bridge_on_host_frame(&bridge, udp_req, ulen);
  CHECK(strcmp(ctrl_state.last_ssid, "My Home") == 0);
  CHECK(strcmp(ctrl_state.last_psk, "secretpass123") == 0);
  CHECK(host_cap.count == 2 && bridge.stats.ctrl_udp_replies == 1u);
  CHECK(strncmp((const char*)(host_cap.last + 42u), "OK connecting\n", 14u) ==
        0);

  /* Reject short WPA PSK (< 8 chars). */
  ulen = build_udp_ctrl_frame(udp_req, bridge.ctrl_mac, host_mac,
                              "CONNECT Net 1234");
  otg_wifi_bridge_on_host_frame(&bridge, udp_req, ulen);
  CHECK(strncmp((const char*)(host_cap.last + 42u), "ERR psk_len\n", 12u) == 0);

  /* LED & BUTTON & SCAN & STATUS & DISCONNECT. */
  ulen = build_udp_ctrl_frame(udp_req, bridge.ctrl_mac, host_mac, "LED on");
  otg_wifi_bridge_on_host_frame(&bridge, udp_req, ulen);
  CHECK(ctrl_state.status.led_mode == OTG_WIFI_LED_ON);
  CHECK(strncmp((const char*)(host_cap.last + 42u), "OK led=on\n", 10u) == 0);

  ulen = build_udp_ctrl_frame(udp_req, bridge.ctrl_mac, host_mac, "BUTTON");
  otg_wifi_bridge_on_host_frame(&bridge, udp_req, ulen);
  CHECK(strstr((const char*)(host_cap.last + 42u), "pressed=1 presses=3") !=
        NULL);

  ulen = build_udp_ctrl_frame(udp_req, bridge.ctrl_mac, host_mac, "SCAN");
  otg_wifi_bridge_on_host_frame(&bridge, udp_req, ulen);
  CHECK(ctrl_state.scans == 1);
  CHECK(strstr((const char*)(host_cap.last + 42u), "TestAP") != NULL);

  ulen = build_udp_ctrl_frame(udp_req, bridge.ctrl_mac, host_mac, "DISCONNECT");
  otg_wifi_bridge_on_host_frame(&bridge, udp_req, ulen);
  CHECK(ctrl_state.disconnects == 1 &&
        ctrl_state.status.link == OTG_WIFI_LINK_DOWN);
}

static void test_l2_forwarding_and_bounds(void) {
  const uint8_t sta_mac[6] = {0x10u, 0x20u, 0x30u, 0x40u, 0x50u, 0x60u};
  sink_cap_t host_cap = {0};
  sink_cap_t wifi_cap = {0};
  fake_ctrl_t ctrl_state = {.status = {.link = OTG_WIFI_LINK_DOWN}};
  const otg_net_port_t host_port = {.user = &host_cap, .send = cap_send};
  const otg_net_port_t wifi_port = {.user = &wifi_cap, .send = cap_send};
  const otg_wifi_ctrl_ops_t ops = {.user = &ctrl_state,
                                   .get_status = fake_get_status};
  otg_wifi_bridge_t bridge;
  otg_wifi_bridge_init(&bridge, sta_mac, &host_port, &wifi_port, &ops);

  /* Normal Ethernet frame dropped while Wi-Fi link is down. */
  uint8_t eth[64];
  memset(eth, 0x22u, sizeof(eth));
  eth[12] = 0x08u;
  eth[13] = 0x00u;
  otg_wifi_bridge_on_host_frame(&bridge, eth, sizeof(eth));
  CHECK(wifi_cap.count == 0 && bridge.stats.dropped_no_link == 1u);

  /* Once link is UP, frames flow bidirectionally. */
  ctrl_state.status.link = OTG_WIFI_LINK_UP;
  otg_wifi_bridge_on_host_frame(&bridge, eth, sizeof(eth));
  CHECK(wifi_cap.count == 1 && bridge.stats.host_to_wifi == 1u);

  otg_wifi_bridge_on_wifi_frame(&bridge, eth, sizeof(eth));
  CHECK(host_cap.count == 1 && bridge.stats.wifi_to_host == 1u);

  /* Malformed short/oversize frames are rejected. */
  otg_wifi_bridge_on_host_frame(&bridge, eth, 10u);
  otg_wifi_bridge_on_wifi_frame(&bridge, eth, OTG_USB_ECM_MAX_FRAME_LEN + 1u);
  CHECK(bridge.stats.dropped_bad_frame == 2u);
}

int main(void) {
  test_arp_and_udp_control();
  test_l2_forwarding_and_bounds();
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
