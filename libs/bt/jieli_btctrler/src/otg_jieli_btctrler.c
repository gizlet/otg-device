#include "app_config.h"
#include "btctrler_task.h"
#include "hci_transport.h"
#include "os/os_api.h"

#include "otg_jieli_btctrler.h"
#include "otg_usb_bth_clamp.h"

#include <string.h>

typedef void (*jieli_hci_rx_handler_t)(int packet_type, const u8* packet,
                                       int size);

static const otg_hci_sink_t* s_sink;
static jieli_hci_rx_handler_t s_rx_handler;
static uint32_t s_started;

static void transport_init(const void* config) { (void)config; }

static int transport_open(void) { return 0; }

static int transport_close(void) { return 0; }

static void transport_register_handler(
    void (*handler)(int packet_type, const u8* packet, int size)) {
  __atomic_store_n(&s_rx_handler, handler, __ATOMIC_RELEASE);
}

static int transport_can_send_now(uint8_t packet_type) {
  (void)packet_type;
  return 1;
}

static void emit_acl_fragment(void* user, const uint8_t* frag, size_t len) {
  const otg_hci_sink_t* sink = (const otg_hci_sink_t*)user;
  sink->receive(sink->user, OTG_HCI_ACL, frag, len);
}

static int transport_send_packet(int packet_type, const u8* packet, int size) {
  if (packet == NULL || size <= 0) return 0;
  const otg_hci_sink_t* sink = __atomic_load_n(&s_sink, __ATOMIC_ACQUIRE);
  if (sink == NULL || sink->receive == NULL) return 0;

  if (packet_type == (int)OTG_HCI_EVENT) {
    if ((size_t)size > OTG_HCI_PACKET_MAX) return 0;
    uint8_t event_copy[OTG_HCI_PACKET_MAX];
    memcpy(event_copy, packet, (size_t)size);
    /* Keep host -> controller BR/EDR and BLE ACL packets within our shared
     * relay ceiling and advertise zero SCO credits so btusb never selects an
     * ISO alt setting. */
    (void)otg_usb_bth_clamp_event(event_copy, (size_t)size,
                                  OTG_HCI_ACL_PAYLOAD_MAX, true);
    sink->receive(sink->user, OTG_HCI_EVENT, event_copy, (size_t)size);
  } else if (packet_type == (int)OTG_HCI_ACL) {
    if ((size_t)size < OTG_HCI_ACL_HEADER_LEN) return 0;
    /* Classic BR/EDR controllers can deliver ACL payloads up to 1021 bytes;
     * fragment oversized controller -> host ACL packets into compliant
     * PB=0b10/0b01 continuations within OTG_HCI_ACL_PAYLOAD_MAX. */
    (void)otg_usb_bth_fragment_acl(packet, (size_t)size,
                                   OTG_HCI_ACL_PAYLOAD_MAX, emit_acl_fragment,
                                   (void*)sink);
  }
  return 0;
}

static const hci_transport_t s_hci_transport = {
    .name = "otg_usb_bth",
    .init = transport_init,
    .open = transport_open,
    .close = transport_close,
    .register_packet_handler = transport_register_handler,
    .can_send_packet_now = transport_can_send_now,
    .send_packet = transport_send_packet,
};

static h2_pal_result_t jieli_btctrler_send(void* user, otg_hci_type_t type,
                                           const uint8_t* data, size_t len) {
  (void)user;
  if (data == NULL || len == 0u) return H2_PAL_ERR_INVALID_ARG;

  jieli_hci_rx_handler_t handler =
      __atomic_load_n(&s_rx_handler, __ATOMIC_ACQUIRE);
  if (handler == NULL) return H2_PAL_ERR_UNAVAILABLE;

  if (type == OTG_HCI_COMMAND) {
    /* WL82 btctrler.a's hci_h4_download_data() asserts (size < 255) for HCI
     * commands; EP0 enforces the same ceiling and this guard protects direct
     * callers from tripping the SDK assertion. */
    if (!otg_usb_bth_cmd_len_valid(len, OTG_JIELI_BTCTRLER_MAX_CMD_LEN)) {
      return H2_PAL_ERR_INVALID_ARG;
    }
    handler((int)OTG_HCI_COMMAND, data, (int)len);
    return H2_PAL_OK;
  }

  if (type == OTG_HCI_ACL) {
    if (len < OTG_HCI_ACL_HEADER_LEN || len > OTG_HCI_PACKET_MAX) {
      return H2_PAL_ERR_INVALID_ARG;
    }
    handler((int)OTG_HCI_ACL, data, (int)len);
    return H2_PAL_OK;
  }

  return H2_PAL_ERR_UNSUPPORTED;
}

static const otg_hci_port_t s_port = {
    .user = NULL,
    .send = jieli_btctrler_send,
};

h2_pal_result_t otg_jieli_btctrler_start(const otg_hci_sink_t* sink,
                                         const otg_hci_port_t** out_port) {
  if (sink == NULL || sink->receive == NULL || out_port == NULL) {
    return H2_PAL_ERR_INVALID_ARG;
  }

  __atomic_store_n(&s_sink, sink, __ATOMIC_RELEASE);

  uint32_t expected = 0u;
  if (__atomic_compare_exchange_n(&s_started, &expected, 1u, 0,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    if (btctrler_task_init(&s_hci_transport, NULL) != 0) {
      __atomic_store_n(&s_started, 0u, __ATOMIC_RELEASE);
      return H2_PAL_ERR_IO;
    }
    /* Wait briefly for btctrler_task to register hci_h4_download_data. */
    for (int i = 0; i < 100; ++i) {
      if (__atomic_load_n(&s_rx_handler, __ATOMIC_ACQUIRE) != NULL &&
          btctrler_task_ready()) {
        break;
      }
      os_time_dly(1);
    }
  }

  *out_port = &s_port;
  return H2_PAL_OK;
}
