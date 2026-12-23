#include "otg_combo.h"
#include "otg_usb_bth_clamp.h"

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

/* ---- fake PAL sync ------------------------------------------------------ */

static int g_mutex_token;
static int g_sem_token;

static h2_pal_result_t fake_create_mutex(void* user,
                                         const h2_pal_mutex_config_t* cfg,
                                         h2_pal_mutex_t** out) {
  (void)user;
  (void)cfg;
  *out = (h2_pal_mutex_t*)&g_mutex_token;
  return H2_PAL_OK;
}
static h2_pal_result_t fake_destroy_mutex(void* user, h2_pal_mutex_t* m) {
  (void)user;
  (void)m;
  return H2_PAL_OK;
}
static h2_pal_result_t fake_lock_mutex(void* user, h2_pal_mutex_t* m) {
  (void)user;
  (void)m;
  return H2_PAL_OK;
}
static h2_pal_result_t fake_unlock_mutex(void* user, h2_pal_mutex_t* m) {
  (void)user;
  (void)m;
  return H2_PAL_OK;
}
static h2_pal_result_t fake_create_sem(void* user,
                                       const h2_pal_semaphore_config_t* cfg,
                                       h2_pal_semaphore_t** out) {
  (void)user;
  (void)cfg;
  *out = (h2_pal_semaphore_t*)&g_sem_token;
  return H2_PAL_OK;
}
static h2_pal_result_t fake_destroy_sem(void* user, h2_pal_semaphore_t* s) {
  (void)user;
  (void)s;
  return H2_PAL_OK;
}
static h2_pal_result_t fake_give_sem(void* user, h2_pal_semaphore_t* s) {
  (void)user;
  (void)s;
  return H2_PAL_OK;
}
static h2_pal_result_t fake_take_sem(void* user, h2_pal_semaphore_t* s,
                                     uint32_t ms) {
  (void)user;
  (void)s;
  (void)ms;
  return H2_PAL_OK;
}

static const h2_pal_sync_vtable_t kSyncVtable = {
    .create_mutex = fake_create_mutex,
    .destroy_mutex = fake_destroy_mutex,
    .lock_mutex = fake_lock_mutex,
    .unlock_mutex = fake_unlock_mutex,
    .create_semaphore = fake_create_sem,
    .destroy_semaphore = fake_destroy_sem,
    .give_semaphore = fake_give_sem,
    .take_semaphore = fake_take_sem,
};
static const h2_pal_sync_api_t kSync = {.vtable = &kSyncVtable};

/* ---- fake ports & board IO --------------------------------------------- */

typedef struct net_cap {
  int count;
  size_t last_len;
  uint8_t last[OTG_USB_ECM_MAX_FRAME_LEN];
} net_cap_t;

static h2_pal_result_t net_send(void* user, const uint8_t* frame, size_t len) {
  net_cap_t* c = user;
  if (len <= sizeof(c->last)) {
    memcpy(c->last, frame, len);
    c->last_len = len;
  }
  c->count++;
  return H2_PAL_OK;
}

typedef struct hci_cap {
  int count;
  otg_hci_type_t last_type;
  size_t total_payload_bytes;
} hci_cap_t;

static h2_pal_result_t hci_send(void* user, otg_hci_type_t type,
                                const uint8_t* data, size_t len) {
  hci_cap_t* c = user;
  c->last_type = type;
  c->count++;
  if (type == OTG_HCI_ACL && len >= OTG_HCI_ACL_HEADER_LEN) {
    c->total_payload_bytes += len - OTG_HCI_ACL_HEADER_LEN;
  }
  (void)data;
  return H2_PAL_OK;
}

static void emit_to_controller_sink(void* user, const uint8_t* pkt,
                                    size_t len) {
  const otg_hci_sink_t* sink = (const otg_hci_sink_t*)user;
  sink->receive(sink->user, OTG_HCI_ACL, pkt, len);
}

typedef struct board_sim {
  bool led;
  bool button;
  otg_wifi_link_state_t link;
} board_sim_t;

static void sim_set_led(void* user, bool on) {
  ((board_sim_t*)user)->led = on;
}
static bool sim_read_btn(void* user) { return ((board_sim_t*)user)->button; }
static void sim_get_status(void* user, otg_wifi_status_t* out) {
  out->link = ((board_sim_t*)user)->link;
}

static otg_combo_t g_app;
static h2_runtime_t g_rt;

int main(void) {
  g_rt.sync = &kSync;
  const uint8_t mac[6] = {0x02u, 0x79u, 0x12u, 0x00u, 0x00u, 0x01u};
  CHECK(otg_combo_init(&g_app, &g_rt, mac) == H2_PAL_OK);

  hci_cap_t bt_ctrl = {0};
  hci_cap_t bt_host = {0};
  const otg_hci_port_t bt_ctrl_port = {.user = &bt_ctrl, .send = hci_send};
  const otg_hci_port_t bt_host_port = {.user = &bt_host, .send = hci_send};
  otg_combo_attach_hci(&g_app, &bt_ctrl_port, &bt_host_port);

  net_cap_t net_host = {0};
  net_cap_t net_wifi = {0};
  board_sim_t board = {.link = OTG_WIFI_LINK_UP};
  const otg_net_port_t host_net_port = {.user = &net_host, .send = net_send};
  const otg_net_port_t wifi_net_port = {.user = &net_wifi, .send = net_send};
  const otg_wifi_ctrl_ops_t radio_ctrl = {.user = &board,
                                          .get_status = sim_get_status};
  const otg_combo_board_ops_t board_ops = {
      .user = &board,
      .set_led = sim_set_led,
      .read_button = sim_read_btn,
  };
  otg_combo_attach_net(&g_app, &host_net_port, &wifi_net_port, &radio_ctrl,
                       &board_ops);

  /* 1. BT/BLE HCI command + Classic 1021-byte ACL fragmentation round-trip. */
  const uint8_t hci_reset[3] = {0x03u, 0x0Cu, 0x00u};
  const otg_hci_sink_t* to_bt = otg_combo_bt_host_sink(&g_app);
  CHECK(otg_ble_to_controller_free(&g_app.ble) == OTG_BLE_TO_CONTROLLER_DEPTH);
  to_bt->receive(to_bt->user, OTG_HCI_COMMAND, hci_reset, sizeof(hci_reset));
  CHECK(otg_ble_to_controller_free(&g_app.ble) ==
        OTG_BLE_TO_CONTROLLER_DEPTH - 1u);
  otg_ble_pump(&g_app.ble);
  CHECK(bt_ctrl.count == 1 && bt_ctrl.last_type == OTG_HCI_COMMAND);

  uint8_t classic_acl[OTG_HCI_ACL_HEADER_LEN + 1021u];
  classic_acl[0] = 0x40u;
  classic_acl[1] = 0x20u; /* Handle 0x0040, PB=0b10 */
  classic_acl[2] = (uint8_t)(1021u & 0xFFu);
  classic_acl[3] = (uint8_t)(1021u >> 8);
  memset(classic_acl + 4u, 0xCCu, 1021u);
  const otg_hci_sink_t* from_bt = otg_combo_bt_controller_sink(&g_app);
  CHECK(otg_usb_bth_fragment_acl(classic_acl, sizeof(classic_acl),
                                 OTG_HCI_ACL_PAYLOAD_MAX,
                                 emit_to_controller_sink, (void*)from_bt));
  otg_ble_pump(&g_app.ble);
  CHECK(bt_host.count == 5 && bt_host.last_type == OTG_HCI_ACL &&
        bt_host.total_payload_bytes == 1021u);

  /* 2. Wi-Fi Ethernet frame forwarding + button edge counting + auto LED. */
  uint8_t eth[64];
  memset(eth, 0x44u, sizeof(eth));
  eth[12] = 0x08u;
  eth[13] = 0x00u;
  const otg_net_sink_t* host_in = otg_combo_net_host_sink(&g_app);
  const otg_net_sink_t* wifi_in = otg_combo_net_wifi_sink(&g_app);
  host_in->receive(host_in->user, eth, sizeof(eth));
  wifi_in->receive(wifi_in->user, eth, sizeof(eth));
  board.button = true;
  otg_combo_pump_net(&g_app);
  CHECK(net_wifi.count == 1 && net_host.count == 1);
  CHECK(board.led == true); /* auto LED lights up when Wi-Fi is UP */
  CHECK(g_app.button_presses == 1u);

  /* Holding button does not double-count; releasing + pressing counts 2. */
  otg_combo_pump_net(&g_app);
  CHECK(g_app.button_presses == 1u);
  board.button = false;
  otg_combo_pump_net(&g_app);
  board.button = true;
  otg_combo_pump_net(&g_app);
  CHECK(g_app.button_presses == 2u);

  /* 3. UAC Mic PCM path. */
  otg_uac_mic_t* mic = otg_combo_mic(&g_app);
  otg_uac_mic_set_active(mic, true);
  int16_t pcm[16] = {100, 200, 300, 400, 500, 600, 700, 800,
                     -100, -200, -300, -400, -500, -600, -700, -800};
  CHECK(otg_uac_mic_push_pcm(mic, pcm, sizeof(pcm)) == 16u);
  uint8_t iso[32];
  CHECK(otg_uac_mic_pull_frame(mic, iso, 16u) == 32u);
  CHECK(memcmp(iso, pcm, sizeof(pcm)) == 0);

  otg_combo_deinit(&g_app);
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
