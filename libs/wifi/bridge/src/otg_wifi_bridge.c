#include "otg_wifi_bridge.h"

#include <stdio.h>
#include <string.h>

#define ETH_HDR_LEN 14u
#define ETH_MIN_REPLY_LEN 60u
#define ETH_TYPE_IPV4 0x0800u
#define ETH_TYPE_ARP 0x0806u
#define ARP_PAYLOAD_LEN 28u
#define IPV4_MIN_HDR_LEN 20u
#define UDP_HDR_LEN 8u
#define IP_PROTO_UDP 17u
#define CTRL_CMD_MAX 256u
#define CTRL_REPLY_MAX OTG_WIFI_CTRL_REPLY_MAX

static const uint8_t kCtrlIp[4] = {
    OTG_WIFI_CTRL_IP_0,
    OTG_WIFI_CTRL_IP_1,
    OTG_WIFI_CTRL_IP_2,
    OTG_WIFI_CTRL_IP_3,
};

static const uint8_t kBroadcastMac[6] = {
    0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
};

static uint16_t read_be16(const uint8_t* p) {
  return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void write_be16(uint8_t* p, uint16_t v) {
  p[0] = (uint8_t)((v >> 8) & 0xFFu);
  p[1] = (uint8_t)(v & 0xFFu);
}

static uint32_t checksum_acc(uint32_t sum, const uint8_t* data, size_t len) {
  for (size_t i = 0u; i + 1u < len; i += 2u) {
    sum += read_be16(data + i);
  }
  if ((len & 1u) != 0u) {
    sum += (uint32_t)data[len - 1u] << 8;
  }
  return sum;
}

static uint16_t checksum_finish(uint32_t sum) {
  while ((sum >> 16) != 0u) {
    sum = (sum & 0xFFFFu) + (sum >> 16);
  }
  return (uint16_t)(~sum & 0xFFFFu);
}

static const char* link_name(otg_wifi_link_state_t state) {
  switch (state) {
    case OTG_WIFI_LINK_UP:
      return "up";
    case OTG_WIFI_LINK_CONNECTING:
      return "connecting";
    default:
      return "down";
  }
}

static const char* led_name(otg_wifi_led_mode_t mode) {
  switch (mode) {
    case OTG_WIFI_LED_ON:
      return "on";
    case OTG_WIFI_LED_OFF:
      return "off";
    default:
      return "auto";
  }
}

static void sanitize_token(char* dst, size_t dst_cap, const char* src) {
  if (dst == NULL || dst_cap == 0u) return;
  size_t out = 0u;
  if (src != NULL) {
    for (size_t i = 0u; src[i] != '\0' && out + 1u < dst_cap; ++i) {
      unsigned char c = (unsigned char)src[i];
      if (c >= 0x20u && c <= 0x7Eu) {
        dst[out++] = (char)c;
      }
    }
  }
  dst[out] = '\0';
}

static void send_host_frame(otg_wifi_bridge_t* bridge, const uint8_t* frame,
                            size_t len) {
  if (bridge->host_tx == NULL || bridge->host_tx->send == NULL) {
    bridge->stats.dropped_tx_err++;
    return;
  }
  if (bridge->host_tx->send(bridge->host_tx->user, frame, len) != H2_PAL_OK) {
    bridge->stats.dropped_tx_err++;
  }
}

static bool handle_arp(otg_wifi_bridge_t* bridge, const uint8_t* frame,
                       size_t len) {
  if (len < ETH_HDR_LEN + ARP_PAYLOAD_LEN) return false;
  const uint8_t* arp = frame + ETH_HDR_LEN;
  /* Ethernet(1), IPv4(0x0800), hlen=6, plen=4, Request(1), target=kCtrlIp. */
  if (read_be16(arp + 0u) != 1u || read_be16(arp + 2u) != ETH_TYPE_IPV4 ||
      arp[4] != 6u || arp[5] != 4u || read_be16(arp + 6u) != 1u) {
    return false;
  }
  if (memcmp(arp + 24u, kCtrlIp, sizeof(kCtrlIp)) != 0) {
    return false;
  }

  uint8_t reply[ETH_MIN_REPLY_LEN];
  memset(reply, 0, sizeof(reply));
  /* Ethernet header: dst = requester SHA, src = ctrl_mac, type = ARP. */
  memcpy(reply + 0u, arp + 8u, 6u);
  memcpy(reply + 6u, bridge->ctrl_mac, 6u);
  write_be16(reply + 12u, ETH_TYPE_ARP);

  uint8_t* rarp = reply + ETH_HDR_LEN;
  write_be16(rarp + 0u, 1u);
  write_be16(rarp + 2u, ETH_TYPE_IPV4);
  rarp[4] = 6u;
  rarp[5] = 4u;
  write_be16(rarp + 6u, 2u); /* ARP Reply */
  memcpy(rarp + 8u, bridge->ctrl_mac, 6u);
  memcpy(rarp + 14u, kCtrlIp, 4u);
  memcpy(rarp + 18u, arp + 8u, 6u);
  memcpy(rarp + 24u, arp + 14u, 4u);

  bridge->stats.ctrl_arp_replies++;
  send_host_frame(bridge, reply, sizeof(reply));
  return true;
}

static size_t fmt_clamp(int n, size_t cap) {
  if (n <= 0 || cap == 0u) return 0u;
  return (size_t)n < cap ? (size_t)n : cap - 1u;
}

static size_t format_ctrl_reply(otg_wifi_bridge_t* bridge, const char* cmd,
                                char* out, size_t cap) {
  otg_wifi_status_t st;
  memset(&st, 0, sizeof(st));
  if (bridge->ctrl != NULL && bridge->ctrl->get_status != NULL) {
    bridge->ctrl->get_status(bridge->ctrl->user, &st);
  }

  if (strcmp(cmd, "STATUS") == 0) {
    char safe_ssid[OTG_WIFI_SSID_MAX + 1u];
    sanitize_token(safe_ssid, sizeof(safe_ssid), st.ssid);
    int n = snprintf(
        out, cap,
        "OK wifi=%s ssid=%s ch=%u rssi=%d mac=%02X:%02X:%02X:%02X:%02X:%02X "
        "led=%s btn=%u presses=%lu\n",
        link_name(st.link), safe_ssid[0] != '\0' ? safe_ssid : "-",
        (unsigned)st.channel, (int)st.rssi, bridge->sta_mac[0],
        bridge->sta_mac[1], bridge->sta_mac[2], bridge->sta_mac[3],
        bridge->sta_mac[4], bridge->sta_mac[5], led_name(st.led_mode),
        st.button_pressed ? 1u : 0u, (unsigned long)st.button_presses);
    return fmt_clamp(n, cap);
  }

  if (strcmp(cmd, "BUTTON") == 0) {
    int n = snprintf(out, cap, "OK pressed=%u presses=%lu\n",
                     st.button_pressed ? 1u : 0u,
                     (unsigned long)st.button_presses);
    return fmt_clamp(n, cap);
  }

  if (strncmp(cmd, "LED ", 4u) == 0) {
    const char* arg = cmd + 4u;
    otg_wifi_led_mode_t mode;
    if (strcmp(arg, "on") == 0) {
      mode = OTG_WIFI_LED_ON;
    } else if (strcmp(arg, "off") == 0) {
      mode = OTG_WIFI_LED_OFF;
    } else if (strcmp(arg, "auto") == 0) {
      mode = OTG_WIFI_LED_AUTO;
    } else {
      return fmt_clamp(snprintf(out, cap, "ERR led_arg\n"), cap);
    }
    h2_pal_result_t rc = H2_PAL_ERR_UNSUPPORTED;
    if (bridge->ctrl != NULL && bridge->ctrl->set_led_mode != NULL) {
      rc = bridge->ctrl->set_led_mode(bridge->ctrl->user, mode);
    }
    int n = (rc == H2_PAL_OK)
                ? snprintf(out, cap, "OK led=%s\n", led_name(mode))
                : snprintf(out, cap, "ERR rc=%d\n", (int)rc);
    return fmt_clamp(n, cap);
  }

  if (strcmp(cmd, "SCAN") == 0) {
    if (bridge->ctrl == NULL || bridge->ctrl->start_scan == NULL) {
      return fmt_clamp(snprintf(out, cap, "ERR unsupported\n"), cap);
    }
    (void)bridge->ctrl->start_scan(bridge->ctrl->user);
    otg_wifi_scan_entry_t entries[OTG_WIFI_SCAN_MAX];
    size_t count = 0u;
    if (bridge->ctrl->get_scan_results != NULL) {
      count = bridge->ctrl->get_scan_results(bridge->ctrl->user, entries,
                                             OTG_WIFI_SCAN_MAX);
      if (count > OTG_WIFI_SCAN_MAX) count = OTG_WIFI_SCAN_MAX;
    }
    size_t pos = fmt_clamp(snprintf(out, cap, "OK count=%u\n", (unsigned)count),
                           cap);
    for (size_t i = 0u; i < count && pos + 1u < cap; ++i) {
      char safe_ssid[OTG_WIFI_SSID_MAX + 1u];
      sanitize_token(safe_ssid, sizeof(safe_ssid), entries[i].ssid);
      int line = snprintf(out + pos, cap - pos, "%d %u %u %s\n",
                          (int)entries[i].rssi, (unsigned)entries[i].channel,
                          (unsigned)entries[i].auth_mode, safe_ssid);
      if (line <= 0) break;
      if ((size_t)line >= cap - pos) {
        pos = cap - 1u;
        break;
      }
      pos += (size_t)line;
    }
    return pos;
  }

  if (strncmp(cmd, "CONNECT ", 8u) == 0) {
    if (bridge->ctrl == NULL || bridge->ctrl->connect == NULL) {
      return fmt_clamp(snprintf(out, cap, "ERR unsupported\n"), cap);
    }
    const char* rest = cmd + 8u;
    /* Split on tab first (allows spaces inside SSID), otherwise first space. */
    const char* sep = strchr(rest, '\t');
    if (sep == NULL) sep = strchr(rest, ' ');
    char ssid[OTG_WIFI_SSID_MAX + 1u];
    char psk[OTG_WIFI_PSK_MAX + 1u];
    size_t ssid_len = sep != NULL ? (size_t)(sep - rest) : strlen(rest);
    if (ssid_len == 0u || ssid_len > OTG_WIFI_SSID_MAX) {
      return fmt_clamp(snprintf(out, cap, "ERR ssid_len\n"), cap);
    }
    memcpy(ssid, rest, ssid_len);
    ssid[ssid_len] = '\0';
    psk[0] = '\0';
    if (sep != NULL) {
      const char* psk_src = sep + 1u;
      size_t psk_len = strlen(psk_src);
      if (psk_len > 0u && (psk_len < 8u || psk_len > OTG_WIFI_PSK_MAX)) {
        return fmt_clamp(snprintf(out, cap, "ERR psk_len\n"), cap);
      }
      memcpy(psk, psk_src, psk_len + 1u);
    }
    h2_pal_result_t rc = bridge->ctrl->connect(bridge->ctrl->user, ssid, psk);
    int n = (rc == H2_PAL_OK) ? snprintf(out, cap, "OK connecting\n")
                              : snprintf(out, cap, "ERR rc=%d\n", (int)rc);
    return fmt_clamp(n, cap);
  }

  if (strcmp(cmd, "DISCONNECT") == 0) {
    if (bridge->ctrl == NULL || bridge->ctrl->disconnect == NULL) {
      return fmt_clamp(snprintf(out, cap, "ERR unsupported\n"), cap);
    }
    h2_pal_result_t rc = bridge->ctrl->disconnect(bridge->ctrl->user);
    int n = (rc == H2_PAL_OK) ? snprintf(out, cap, "OK disconnected\n")
                              : snprintf(out, cap, "ERR rc=%d\n", (int)rc);
    return fmt_clamp(n, cap);
  }

  return fmt_clamp(snprintf(out, cap, "ERR unknown_cmd\n"), cap);
}

static bool handle_udp_ctrl(otg_wifi_bridge_t* bridge, const uint8_t* frame,
                            size_t len) {
  if (len < ETH_HDR_LEN + IPV4_MIN_HDR_LEN + UDP_HDR_LEN) return false;
  const uint8_t* ip = frame + ETH_HDR_LEN;
  if ((ip[0] >> 4) != 4u) return false;
  const size_t ihl = (size_t)(ip[0] & 0x0Fu) * 4u;
  if (ihl < IPV4_MIN_HDR_LEN || ETH_HDR_LEN + ihl + UDP_HDR_LEN > len) {
    return false;
  }
  const size_t ip_total = read_be16(ip + 2u);
  if (ip_total < ihl + UDP_HDR_LEN || ETH_HDR_LEN + ip_total > len) {
    return false;
  }
  /* Ignore fragmented IPv4 packets (MF flag or non-zero fragment offset). */
  if ((read_be16(ip + 6u) & 0x3FFFu) != 0u) return false;
  if (ip[9] != IP_PROTO_UDP) return false;
  if (memcmp(ip + 16u, kCtrlIp, sizeof(kCtrlIp)) != 0) return false;

  const uint8_t* udp = ip + ihl;
  const uint16_t src_port = read_be16(udp + 0u);
  const uint16_t dst_port = read_be16(udp + 2u);
  const size_t udp_len = read_be16(udp + 4u);
  if (dst_port != OTG_WIFI_CTRL_UDP_PORT) return false;
  if (udp_len < UDP_HDR_LEN || ihl + udp_len > ip_total) return true;

  size_t payload_len = udp_len - UDP_HDR_LEN;
  if (payload_len > CTRL_CMD_MAX) payload_len = CTRL_CMD_MAX;
  char cmd[CTRL_CMD_MAX + 1u];
  memcpy(cmd, udp + UDP_HDR_LEN, payload_len);
  cmd[payload_len] = '\0';
  while (payload_len > 0u &&
         (cmd[payload_len - 1u] == '\n' || cmd[payload_len - 1u] == '\r')) {
    cmd[--payload_len] = '\0';
  }

  char* body = bridge->ctrl_reply_body;
  size_t body_len = format_ctrl_reply(bridge, cmd, body, CTRL_REPLY_MAX);
  const size_t frame_len =
      ETH_HDR_LEN + IPV4_MIN_HDR_LEN + UDP_HDR_LEN + body_len;
  const size_t out_len =
      frame_len < ETH_MIN_REPLY_LEN ? ETH_MIN_REPLY_LEN : frame_len;
  if (out_len > OTG_USB_ECM_MAX_FRAME_LEN) return true;

  uint8_t* reply = bridge->ctrl_reply_frame;
  memset(reply, 0, out_len);

  /* Ethernet header */
  memcpy(reply + 0u, frame + 6u, 6u);
  memcpy(reply + 6u, bridge->ctrl_mac, 6u);
  write_be16(reply + 12u, ETH_TYPE_IPV4);

  /* IPv4 header */
  uint8_t* rip = reply + ETH_HDR_LEN;
  const uint16_t rip_total =
      (uint16_t)(IPV4_MIN_HDR_LEN + UDP_HDR_LEN + body_len);
  rip[0] = 0x45u;
  rip[1] = 0x00u;
  write_be16(rip + 2u, rip_total);
  write_be16(rip + 4u, ++bridge->ip_id);
  write_be16(rip + 6u, 0x0000u);
  rip[8] = 64u;
  rip[9] = IP_PROTO_UDP;
  write_be16(rip + 10u, 0u);
  memcpy(rip + 12u, kCtrlIp, 4u);
  memcpy(rip + 16u, ip + 12u, 4u);
  write_be16(rip + 10u, checksum_finish(checksum_acc(0u, rip, IPV4_MIN_HDR_LEN)));

  /* UDP header + payload */
  uint8_t* rudp = rip + IPV4_MIN_HDR_LEN;
  const uint16_t rudp_len = (uint16_t)(UDP_HDR_LEN + body_len);
  write_be16(rudp + 0u, OTG_WIFI_CTRL_UDP_PORT);
  write_be16(rudp + 2u, src_port);
  write_be16(rudp + 4u, rudp_len);
  write_be16(rudp + 6u, 0u);
  memcpy(rudp + UDP_HDR_LEN, body, body_len);

  /* RFC 768 UDP checksum over IPv4 pseudo-header + UDP segment. */
  uint8_t pseudo[12];
  memcpy(pseudo + 0u, rip + 12u, 4u);
  memcpy(pseudo + 4u, rip + 16u, 4u);
  pseudo[8] = 0u;
  pseudo[9] = IP_PROTO_UDP;
  write_be16(pseudo + 10u, rudp_len);
  uint32_t sum = checksum_acc(0u, pseudo, sizeof(pseudo));
  sum = checksum_acc(sum, rudp, rudp_len);
  uint16_t ucsum = checksum_finish(sum);
  write_be16(rudp + 6u, ucsum == 0u ? 0xFFFFu : ucsum);

  bridge->stats.ctrl_udp_replies++;
  send_host_frame(bridge, reply, out_len);
  return true;
}

void otg_wifi_bridge_init(otg_wifi_bridge_t* bridge, const uint8_t sta_mac[6],
                          const otg_net_port_t* host_tx,
                          const otg_net_port_t* wifi_tx,
                          const otg_wifi_ctrl_ops_t* ctrl) {
  if (bridge == NULL) return;
  memset(bridge, 0, sizeof(*bridge));
  if (sta_mac != NULL) {
    memcpy(bridge->sta_mac, sta_mac, 6u);
  }
  /* Derive a unique unicast locally-administered MAC for the local control IP
   * so frames destined for 169.254.79.12 never leak onto the Wi-Fi BSS. */
  memcpy(bridge->ctrl_mac, bridge->sta_mac, 6u);
  bridge->ctrl_mac[0] = (uint8_t)((bridge->ctrl_mac[0] | 0x02u) & ~0x01u);
  bridge->ctrl_mac[5] ^= 0x01u;
  bridge->host_tx = host_tx;
  bridge->wifi_tx = wifi_tx;
  bridge->ctrl = ctrl;
}

void otg_wifi_bridge_on_host_frame(otg_wifi_bridge_t* bridge,
                                   const uint8_t* frame, size_t len) {
  if (bridge == NULL) return;
  if (frame == NULL || len < OTG_USB_ECM_MIN_FRAME_LEN ||
      len > OTG_USB_ECM_MAX_FRAME_LEN) {
    bridge->stats.dropped_bad_frame++;
    return;
  }

  const uint16_t ethertype = read_be16(frame + 12u);
  const bool to_ctrl_mac = (memcmp(frame, bridge->ctrl_mac, 6u) == 0);
  const bool to_bcast = (memcmp(frame, kBroadcastMac, 6u) == 0);

  if (ethertype == ETH_TYPE_ARP && (to_bcast || to_ctrl_mac)) {
    if (handle_arp(bridge, frame, len)) return;
  } else if (ethertype == ETH_TYPE_IPV4 && (to_ctrl_mac || to_bcast)) {
    if (handle_udp_ctrl(bridge, frame, len)) return;
  }

  /* Never forward frames explicitly addressed to the local virtual MAC. */
  if (to_ctrl_mac) return;

  otg_wifi_status_t st;
  memset(&st, 0, sizeof(st));
  if (bridge->ctrl != NULL && bridge->ctrl->get_status != NULL) {
    bridge->ctrl->get_status(bridge->ctrl->user, &st);
  }
  if (st.link != OTG_WIFI_LINK_UP || bridge->wifi_tx == NULL ||
      bridge->wifi_tx->send == NULL) {
    bridge->stats.dropped_no_link++;
    return;
  }

  if (bridge->wifi_tx->send(bridge->wifi_tx->user, frame, len) == H2_PAL_OK) {
    bridge->stats.host_to_wifi++;
  } else {
    bridge->stats.dropped_tx_err++;
  }
}

void otg_wifi_bridge_on_wifi_frame(otg_wifi_bridge_t* bridge,
                                   const uint8_t* frame, size_t len) {
  if (bridge == NULL) return;
  if (frame == NULL || len < OTG_USB_ECM_MIN_FRAME_LEN ||
      len > OTG_USB_ECM_MAX_FRAME_LEN) {
    bridge->stats.dropped_bad_frame++;
    return;
  }
  /* Guard against loopback of control frames. */
  if (memcmp(frame + 6u, bridge->ctrl_mac, 6u) == 0) return;

  if (bridge->host_tx == NULL || bridge->host_tx->send == NULL) {
    bridge->stats.dropped_tx_err++;
    return;
  }
  if (bridge->host_tx->send(bridge->host_tx->user, frame, len) == H2_PAL_OK) {
    bridge->stats.wifi_to_host++;
  } else {
    bridge->stats.dropped_tx_err++;
  }
}
