#include "app_config.h"
#include "system/includes.h"
#include "lwip.h"
#include "lwip/netif.h"
#include "os/os_api.h"
#include "system/spinlock.h"
#include "wifi/wifi_connect.h"

#include "otg_jieli_wifi_l2.h"

#include <stdlib.h>
#include <string.h>

/* SDK private netdev TX helpers verified in lwip_2_2_0.a (wireless_ethernetif). */
extern struct netif* net_get_netif_handle(u8_t lwip_netif);
extern void* netdev_alloc_output_buf(u8** pos, u32 len);
extern int netdev_send_data(void* priv, void* buf);

enum {
  ETH_TYPE_EAPOL = 0x888Eu,
  ETH_TYPE_RSN_PREAUTH = 0x88C7u,
};

enum {
  SCAN_STATE_IDLE = 0u,
  SCAN_STATE_RUNNING = 1u,
  SCAN_STATE_READY = 2u,
};

static uint8_t s_sta_mac[6];
static const otg_net_sink_t* s_rx_sink;
static uint32_t s_bridge_active;
static uint32_t s_wifi_started;
static uint32_t s_link_state; /* otg_wifi_link_state_t */
static uint32_t s_scan_state;

static DEFINE_SPINLOCK(s_meta_lock);
static char s_cur_ssid[OTG_WIFI_SSID_MAX + 1u];
static int8_t s_cur_rssi;
static uint8_t s_cur_channel;

static otg_wifi_scan_entry_t s_scan_cache[OTG_WIFI_SCAN_MAX];
static size_t s_scan_cache_count;

/* Link-time wrapper (--wrap=lwip_low_level_inputput_filter) overriding
 * wifi_conf.c's RX filter so non-EAPOL Ethernet frames are bridged directly
 * to USB CDC-ECM ahead of lwIP. Return 0 to pass EAPOL/RSN or unbridged frames
 * to lwIP/wpa_supplicant. Exact SDK spelling is "inputput". */
__attribute__((used)) int __wrap_lwip_low_level_inputput_filter(u8* pkg,
                                                                u32 len) {
  if (pkg == NULL || len < OTG_USB_ECM_MIN_FRAME_LEN ||
      len > OTG_USB_ECM_MAX_FRAME_LEN) {
    return 0;
  }

  /* Keep WPA/WPA2/WPA3 handshake frames inside the SDK supplicant path. */
  uint16_t ethertype = ((uint16_t)pkg[12] << 8) | pkg[13];
  if (ethertype == ETH_TYPE_EAPOL || ethertype == ETH_TYPE_RSN_PREAUTH) {
    return 0;
  }

  if (__atomic_load_n(&s_bridge_active, __ATOMIC_ACQUIRE) == 0u) {
    return 0;
  }

  const otg_net_sink_t* sink = __atomic_load_n(&s_rx_sink, __ATOMIC_ACQUIRE);
  if (sink != NULL && sink->receive != NULL) {
    sink->receive(sink->user, pkg, (size_t)len);
    return 1;
  }
  return 0;
}

static int jieli_wifi_event_cb(void* ctx, enum WIFI_EVENT event) {
  (void)ctx;
  switch (event) {
    case WIFI_EVENT_STA_START:
      wifi_rxfilter_cfg(0);
      lwip_dhcp_release_and_stop(WIFI_NETIF);
      break;
    case WIFI_EVENT_STA_CONNECT_SUCC: {
      /* Host owns DHCP/IP over CDC-ECM; stop WL82's internal DHCP client. */
      lwip_dhcp_release_and_stop(WIFI_NETIF);
      int rssi = wifi_get_rssi();
      u32 ch = wifi_get_channel();
      unsigned flags;
      local_irq_save(flags);
      spin_acquire(&s_meta_lock);
      s_cur_rssi = (int8_t)rssi;
      s_cur_channel = (uint8_t)ch;
      spin_release(&s_meta_lock);
      local_irq_restore(flags);
      __atomic_store_n(&s_link_state, (uint32_t)OTG_WIFI_LINK_UP,
                       __ATOMIC_RELEASE);
      break;
    }
    case WIFI_EVENT_STA_DISCONNECT:
    case WIFI_EVENT_STA_STOP:
    case WIFI_EVENT_STA_CONNECT_TIMEOUT_NOT_FOUND_SSID:
    case WIFI_EVENT_STA_CONNECT_ASSOCIAT_FAIL:
    case WIFI_EVENT_STA_CONNECT_ASSOCIAT_TIMEOUT:
      __atomic_store_n(&s_link_state, (uint32_t)OTG_WIFI_LINK_DOWN,
                       __ATOMIC_RELEASE);
      break;
    case WIFI_EVENT_STA_SCAN_COMPLETED: {
      uint32_t expected = SCAN_STATE_RUNNING;
      (void)__atomic_compare_exchange_n(&s_scan_state, &expected,
                                        SCAN_STATE_READY, 0, __ATOMIC_RELEASE,
                                        __ATOMIC_RELAXED);
      break;
    }
    default:
      break;
  }
  return 0;
}

static h2_pal_result_t ensure_wifi_on_with_default(enum WIFI_MODE mode,
                                                   const char* ssid,
                                                   const char* psk) {
  if (__atomic_load_n(&s_wifi_started, __ATOMIC_ACQUIRE) != 0u &&
      wifi_is_on()) {
    return H2_PAL_OK;
  }

  wifi_set_event_callback(jieli_wifi_event_cb);
  (void)wifi_set_mac((char*)s_sta_mac);

  struct wifi_store_info parm;
  memset(&parm, 0, sizeof(parm));
  parm.mode = mode;
  if (ssid != NULL && ssid[0] != '\0') {
    strncpy((char*)parm.ssid[0], ssid, sizeof(parm.ssid[0]) - 1u);
  }
  if (psk != NULL && psk[0] != '\0') {
    strncpy((char*)parm.pwd[0], psk, sizeof(parm.pwd[0]) - 1u);
  }
  parm.connect_best_network = 0;
  wifi_set_sta_connect_timeout(30);
  if (wifi_set_default_mode(&parm, 1, 0) != 0) {
    memset(&parm, 0, sizeof(parm));
    return H2_PAL_ERR_IO;
  }
  memset(&parm, 0, sizeof(parm));

  if (!wifi_is_on() && wifi_on() != 0) {
    return H2_PAL_ERR_IO;
  }
  (void)wifi_set_mac((char*)s_sta_mac);
  __atomic_store_n(&s_wifi_started, 1u, __ATOMIC_RELEASE);
  return H2_PAL_OK;
}

/* ---- otg_net_port_t (Host CDC-ECM -> Wi-Fi STA L2 TX) ------------------- */

static h2_pal_result_t jieli_wifi_l2_send(void* user, const uint8_t* frame,
                                          size_t len) {
  (void)user;
  if (frame == NULL || len < OTG_USB_ECM_MIN_FRAME_LEN ||
      len > OTG_USB_ECM_MAX_FRAME_LEN) {
    return H2_PAL_ERR_INVALID_ARG;
  }
  if (__atomic_load_n(&s_link_state, __ATOMIC_ACQUIRE) !=
      (uint32_t)OTG_WIFI_LINK_UP) {
    return H2_PAL_ERR_UNAVAILABLE;
  }

  struct netif* nif = net_get_netif_handle(WIFI_NETIF);
  if (nif == NULL || nif->state == NULL) {
    return H2_PAL_ERR_UNAVAILABLE;
  }

  u8* payload_pos = NULL;
  void* tx_buf = netdev_alloc_output_buf(&payload_pos, (u32)len);
  if (tx_buf == NULL || payload_pos == NULL) {
    return H2_PAL_ERR_WOULD_BLOCK;
  }
  memcpy(payload_pos, frame, len);
  if (netdev_send_data(nif->state, tx_buf) != 0) {
    return H2_PAL_ERR_IO;
  }
  return H2_PAL_OK;
}

static const otg_net_port_t s_wifi_tx_port = {
    .user = NULL,
    .send = jieli_wifi_l2_send,
};

/* ---- otg_wifi_ctrl_ops_t (UDP/7912 control commands) -------------------- */

static h2_pal_result_t wifi_ctrl_connect(void* user, const char* ssid,
                                         const char* psk) {
  (void)user;
  if (ssid == NULL || ssid[0] == '\0') return H2_PAL_ERR_INVALID_ARG;
  size_t ssid_len = strlen(ssid);
  size_t psk_len = psk != NULL ? strlen(psk) : 0u;
  if (ssid_len > OTG_WIFI_SSID_MAX || psk_len > OTG_WIFI_PSK_MAX) {
    return H2_PAL_ERR_INVALID_ARG;
  }

  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_meta_lock);
  memcpy(s_cur_ssid, ssid, ssid_len);
  s_cur_ssid[ssid_len] = '\0';
  s_cur_rssi = 0;
  s_cur_channel = 0u;
  spin_release(&s_meta_lock);
  local_irq_restore(flags);

  __atomic_store_n(&s_link_state, (uint32_t)OTG_WIFI_LINK_CONNECTING,
                   __ATOMIC_RELEASE);

  if (__atomic_load_n(&s_wifi_started, __ATOMIC_ACQUIRE) == 0u ||
      !wifi_is_on()) {
    /* On WL82, install target STA credentials before the first wifi_on() so
     * the HSM does not stall on a placeholder STA entry. */
    h2_pal_result_t rc =
        ensure_wifi_on_with_default(STA_MODE, ssid, psk != NULL ? psk : "");
    if (rc != H2_PAL_OK) {
      __atomic_store_n(&s_link_state, (uint32_t)OTG_WIFI_LINK_DOWN,
                       __ATOMIC_RELEASE);
    }
    return rc;
  }

  wifi_set_sta_connect_timeout(30);
  (void)wifi_enter_sta_mode((char*)ssid, (char*)(psk != NULL ? psk : ""));
  return H2_PAL_OK;
}

static h2_pal_result_t wifi_ctrl_disconnect(void* user) {
  (void)user;
  __atomic_store_n(&s_link_state, (uint32_t)OTG_WIFI_LINK_DOWN,
                   __ATOMIC_RELEASE);
  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_meta_lock);
  s_cur_ssid[0] = '\0';
  s_cur_rssi = 0;
  s_cur_channel = 0u;
  spin_release(&s_meta_lock);
  local_irq_restore(flags);
  if (__atomic_load_n(&s_wifi_started, __ATOMIC_ACQUIRE) != 0u &&
      wifi_is_on()) {
    /* Leave STA via SMP_CFG_MODE instead of wifi_off(), which is irreversible
     * for lwIP netif re-registration on WL82. */
    (void)wifi_enter_smp_cfg_mode();
  }
  return H2_PAL_OK;
}

static void harvest_scan_results_if_ready(void) {
  uint32_t expected = SCAN_STATE_READY;
  if (!__atomic_compare_exchange_n(&s_scan_state, &expected, SCAN_STATE_IDLE, 0,
                                   __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
    return;
  }

  u32 count = 0u;
  struct wifi_scan_ssid_info* entries = wifi_get_scan_result(&count);
  size_t kept = 0u;
  if (entries != NULL) {
    for (u32 i = 0u; i < count && kept < OTG_WIFI_SCAN_MAX; ++i) {
      otg_wifi_scan_entry_t* dst = &s_scan_cache[kept++];
      memset(dst, 0, sizeof(*dst));
      size_t slen = entries[i].ssid_len;
      if (slen > OTG_WIFI_SSID_MAX) slen = OTG_WIFI_SSID_MAX;
      memcpy(dst->ssid, entries[i].ssid, slen);
      dst->ssid[slen] = '\0';
      dst->rssi = (int8_t)entries[i].rssi;
      dst->channel = (uint8_t)entries[i].channel_number;
      dst->auth_mode = (uint8_t)entries[i].auth_mode;
    }
    free(entries);
  }
  wifi_clear_scan_result();
  s_scan_cache_count = kept;
}

static h2_pal_result_t wifi_ctrl_start_scan(void* user) {
  (void)user;
  harvest_scan_results_if_ready();

  if (__atomic_load_n(&s_wifi_started, __ATOMIC_ACQUIRE) == 0u ||
      !wifi_is_on()) {
    h2_pal_result_t rc = ensure_wifi_on_with_default(STA_MODE, "", "");
    if (rc != H2_PAL_OK) return rc;
  }

  uint32_t expected = SCAN_STATE_IDLE;
  if (!__atomic_compare_exchange_n(&s_scan_state, &expected, SCAN_STATE_RUNNING,
                                   0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
    return H2_PAL_OK;
  }

  if (wifi_scan_req() != 0) {
    __atomic_store_n(&s_scan_state, SCAN_STATE_IDLE, __ATOMIC_RELEASE);
    return H2_PAL_ERR_BUSY;
  }
  return H2_PAL_OK;
}

static size_t wifi_ctrl_get_scan_results(void* user, otg_wifi_scan_entry_t* out,
                                         size_t max_entries) {
  (void)user;
  if (out == NULL || max_entries == 0u) return 0u;
  harvest_scan_results_if_ready();
  size_t count = s_scan_cache_count;
  if (count > max_entries) count = max_entries;
  memcpy(out, s_scan_cache, count * sizeof(*out));
  return count;
}

static void wifi_ctrl_get_status(void* user, otg_wifi_status_t* out) {
  (void)user;
  if (out == NULL) return;
  memset(out, 0, sizeof(*out));
  uint32_t link = __atomic_load_n(&s_link_state, __ATOMIC_ACQUIRE);
  out->link = (otg_wifi_link_state_t)link;

  int live_rssi = 0;
  u32 live_ch = 0u;
  if (link == (uint32_t)OTG_WIFI_LINK_UP && wifi_is_on()) {
    live_rssi = wifi_get_rssi();
    live_ch = wifi_get_channel();
  }

  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_meta_lock);
  memcpy(out->ssid, s_cur_ssid, sizeof(out->ssid));
  out->rssi =
      link == (uint32_t)OTG_WIFI_LINK_UP ? (int8_t)live_rssi : s_cur_rssi;
  out->channel =
      link == (uint32_t)OTG_WIFI_LINK_UP ? (uint8_t)live_ch : s_cur_channel;
  spin_release(&s_meta_lock);
  local_irq_restore(flags);
}

static const otg_wifi_ctrl_ops_t s_wifi_ctrl_ops = {
    .user = NULL,
    .connect = wifi_ctrl_connect,
    .disconnect = wifi_ctrl_disconnect,
    .start_scan = wifi_ctrl_start_scan,
    .get_scan_results = wifi_ctrl_get_scan_results,
    .get_status = wifi_ctrl_get_status,
    .set_led_mode = NULL,
};

h2_pal_result_t otg_jieli_wifi_l2_start(const uint8_t sta_mac[6],
                                        const otg_net_sink_t* rx_sink,
                                        const otg_net_port_t** out_tx_port,
                                        const otg_wifi_ctrl_ops_t** out_ctrl) {
  if (sta_mac == NULL || rx_sink == NULL || out_tx_port == NULL ||
      out_ctrl == NULL) {
    return H2_PAL_ERR_INVALID_ARG;
  }

  memcpy(s_sta_mac, sta_mac, sizeof(s_sta_mac));
  __atomic_store_n(&s_rx_sink, rx_sink, __ATOMIC_RELEASE);
  __atomic_store_n(&s_bridge_active, 1u, __ATOMIC_RELEASE);

  *out_tx_port = &s_wifi_tx_port;
  *out_ctrl = &s_wifi_ctrl_ops;
  return H2_PAL_OK;
}
