#include "app_config.h"
#include "system/includes.h"
#include "asm/usb.h"
#include "os/os_api.h"
#include "system/spinlock.h"
#include "usb/ch9.h"
#include "usb/device/usb_stack.h"
#include "usb/usb_phy.h"
#include "usb_config.h"

#include "otg_jieli_husb_combo.h"
#include "otg_usb_combo_desc.h"
#include "otg_usb_ecm_frame.h"
#include "otg_usb_hci_rx.h"

#include <string.h>

/* CDC-ECM class-specific requests (USB CDC ECM 1.2). */
#define USB_CDC_SET_ETHERNET_MULTICAST_FILTERS 0x40u
#define USB_CDC_SET_ETHERNET_PACKET_FILTER 0x43u

/* UAC 1.0 class-specific requests and Feature Unit selectors. */
#define UAC_SET_CUR 0x01u
#define UAC_GET_CUR 0x81u
#define UAC_GET_MIN 0x82u
#define UAC_GET_MAX 0x83u
#define UAC_GET_RES 0x84u
#define UAC_FU_MUTE_CONTROL 0x01u
#define UAC_FU_VOLUME_CONTROL 0x02u

/* Hardware endpoint numbers (EP1..EP4; EP0 is control). */
#define EP_ECM 1u
#define EP_BTH_EVT_ACLOUT 2u
#define EP_UAC_MIC 3u
#define EP_BTH_ACLIN 4u

/* IRQ-to-task deferred RX ring capacities (powers of two). */
#define USB_CMD_RX_RING_DEPTH 4u
#define USB_ECM_RX_RING_DEPTH 8u

typedef struct usb_cmd_rx_slot {
  uint32_t gen;
  uint16_t len;
  uint8_t data[OTG_HCI_PACKET_MAX];
} usb_cmd_rx_slot_t;

typedef struct usb_ecm_rx_slot {
  uint16_t len;
  uint8_t data[OTG_USB_ECM_MAX_FRAME_LEN];
} usb_ecm_rx_slot_t;

typedef struct usb_tx_state {
  uint8_t* staging;
  u8* dma_buf;
  uint16_t capacity;
  uint16_t dma_cap;
  uint16_t len;
  uint16_t offset;
  uint16_t mps;
  uint8_t need_zlp;
  uint8_t busy;
  OS_MUTEX lock;
  OS_SEM done;
} usb_tx_state_t;

typedef enum ep0_rx_kind {
  EP0_RX_NONE = 0,
  EP0_RX_BTH_CMD = 1,
  EP0_RX_UAC_MUTE = 2,
  EP0_RX_UAC_VOL = 3,
  EP0_RX_DISCARD = 4,
} ep0_rx_kind_t;

/* 64-byte aligned DMA buffers in .usb_fifo SRAM for HUSB EP0..EP4. */
static u8 s_ep0_dma[64] SEC(.usb_fifo) __attribute__((aligned(64)));
static u8 s_ep1_tx_dma[512] SEC(.usb_fifo) __attribute__((aligned(64)));
static u8 s_ep1_rx_dma[512] SEC(.usb_fifo) __attribute__((aligned(64)));
static u8 s_ep2_tx_dma[64] SEC(.usb_fifo) __attribute__((aligned(64)));
static u8 s_ep2_rx_dma[512] SEC(.usb_fifo) __attribute__((aligned(64)));
static u8 s_ep3_tx_dma[64] SEC(.usb_fifo) __attribute__((aligned(64)));
static u8 s_ep4_tx_dma[512] SEC(.usb_fifo) __attribute__((aligned(64)));

/* TX staging buffers (owned by the USB driver so callers can reuse buffers). */
static uint8_t s_ep1_tx_stage[OTG_USB_ECM_MAX_FRAME_LEN];
static uint8_t s_ep2_tx_stage[OTG_HCI_PACKET_MAX];
static uint8_t s_ep4_tx_stage[OTG_HCI_PACKET_MAX];

static usb_tx_state_t s_ep1_tx;
static usb_tx_state_t s_ep2_tx;
static usb_tx_state_t s_ep4_tx;

static DEFINE_SPINLOCK(s_usb_lock);

static otg_jieli_husb_combo_config_t s_cfg;
static usb_dev s_usb_id = USB1;
static char s_serial_str[32];
static char s_ecm_mac_str[13];
static uint32_t s_started;
static uint32_t s_configured;
static uint32_t s_ecm_alt;
static uint32_t s_uac_alt;
static uint32_t s_notify_hci_writable;
static uint32_t s_notify_net_writable;
static uint32_t s_fire_hci_writable;
static uint32_t s_fire_net_writable;

/* EP0 multi-packet OUT staging (ISR-only). */
static uint8_t s_ep0_rx_buf[OTG_HCI_PACKET_MAX];
static uint16_t s_ep0_rx_expected;
static uint16_t s_ep0_rx_got;
static ep0_rx_kind_t s_ep0_rx_kind;

/* ISR-only USB CDC-ECM bulk OUT reassembler. */
static otg_usb_ecm_rx_t s_ecm_rx;

/* Backpressured HCI Bulk OUT RX state (owned exclusively by usb_rx_task). */
static otg_usb_hci_rx_t s_hci_rx;
static u8 s_ep2_task_buf[OTG_USB_HCI_RX_BULK_MAX];
static uint32_t s_ep2_rx_pending;
static uint32_t s_hci_reset_gen;

/* Lock-free SPSC rings from USB ISR (single producer) -> usb_rx_task (consumer). */
static usb_cmd_rx_slot_t s_cmd_rx_ring[USB_CMD_RX_RING_DEPTH];
static uint32_t s_cmd_rx_w;
static uint32_t s_cmd_rx_r;

static usb_ecm_rx_slot_t s_ecm_rx_ring[USB_ECM_RX_RING_DEPTH];
static uint32_t s_ecm_rx_w;
static uint32_t s_ecm_rx_r;

static OS_SEM s_usb_rx_sem;

/* ---- helpers ------------------------------------------------------------ */

static otg_usb_speed_t current_bus_speed(const usb_dev id) {
  return (usb_read_power(id) & BIT(4)) ? OTG_USB_SPEED_HIGH
                                       : OTG_USB_SPEED_FULL;
}

static bool cmd_rx_ring_has_space_isr(void) {
  uint32_t w = __atomic_load_n(&s_cmd_rx_w, __ATOMIC_RELAXED);
  uint32_t r = __atomic_load_n(&s_cmd_rx_r, __ATOMIC_ACQUIRE);
  return (w - r) < USB_CMD_RX_RING_DEPTH;
}

static void cmd_rx_ring_push_isr(const uint8_t* data, size_t len) {
  if (data == NULL || len == 0u || len > OTG_HCI_PACKET_MAX) return;
  uint32_t w = __atomic_load_n(&s_cmd_rx_w, __ATOMIC_RELAXED);
  uint32_t r = __atomic_load_n(&s_cmd_rx_r, __ATOMIC_ACQUIRE);
  if (w - r >= USB_CMD_RX_RING_DEPTH) return;
  usb_cmd_rx_slot_t* slot = &s_cmd_rx_ring[w & (USB_CMD_RX_RING_DEPTH - 1u)];
  slot->gen = __atomic_load_n(&s_hci_reset_gen, __ATOMIC_ACQUIRE);
  slot->len = (uint16_t)len;
  memcpy(slot->data, data, len);
  __atomic_store_n(&s_cmd_rx_w, w + 1u, __ATOMIC_RELEASE);
  (void)os_sem_post(&s_usb_rx_sem);
}

static void ecm_rx_ring_push_isr(void* user, const uint8_t* frame, size_t len) {
  (void)user;
  if (frame == NULL || len < OTG_USB_ECM_MIN_FRAME_LEN ||
      len > OTG_USB_ECM_MAX_FRAME_LEN) {
    return;
  }
  uint32_t w = __atomic_load_n(&s_ecm_rx_w, __ATOMIC_RELAXED);
  uint32_t r = __atomic_load_n(&s_ecm_rx_r, __ATOMIC_ACQUIRE);
  if (w - r >= USB_ECM_RX_RING_DEPTH) return;
  usb_ecm_rx_slot_t* slot = &s_ecm_rx_ring[w & (USB_ECM_RX_RING_DEPTH - 1u)];
  slot->len = (uint16_t)len;
  memcpy(slot->data, frame, len);
  __atomic_store_n(&s_ecm_rx_w, w + 1u, __ATOMIC_RELEASE);
  (void)os_sem_post(&s_usb_rx_sem);
}

/* ---- TX engine (non-blocking chunked DMA via TX-done ISR) --------------- */

static void tx_state_reset_locked(usb_tx_state_t* tx) {
  uint8_t was_busy = tx->busy;
  tx->len = 0u;
  tx->offset = 0u;
  tx->need_zlp = 0u;
  tx->busy = 0u;
  if (was_busy) {
    (void)os_sem_post(&tx->done);
  }
}

/* Caller holds s_usb_lock with local IRQs disabled. */
static void tx_kick_next_locked(usb_tx_state_t* tx, u32 ep, bool is_intr) {
  if (!tx->busy) return;
  if (tx->offset < tx->len) {
    uint16_t rem = (uint16_t)(tx->len - tx->offset);
    uint16_t limit = tx->mps;
    if (limit == 0u || limit > tx->dma_cap) limit = tx->dma_cap;
    uint16_t chunk = rem > limit ? limit : rem;
    memcpy(tx->dma_buf, tx->staging + tx->offset, chunk);
    tx->offset = (uint16_t)(tx->offset + chunk);
    __asm__ volatile("csync" ::: "memory");
    if (is_intr) {
      (void)usb_g_intr_write(s_usb_id, ep, NULL, chunk);
    } else {
      (void)usb_g_bulk_write(s_usb_id, ep, NULL, chunk);
    }
    return;
  }
  if (tx->need_zlp) {
    tx->need_zlp = 0u;
    if (is_intr) {
      (void)usb_g_intr_write(s_usb_id, ep, NULL, 0);
    } else {
      (void)usb_g_bulk_write(s_usb_id, ep, NULL, 0);
    }
    return;
  }
  tx->busy = 0u;
  (void)os_sem_post(&tx->done);
}

static void ep1_tx_isr(struct usb_device_t* usb_device, u32 ep) {
  (void)usb_device;
  (void)ep;
  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_usb_lock);
  uint8_t before = s_ep1_tx.busy;
  tx_kick_next_locked(&s_ep1_tx, EP_ECM, false);
  uint8_t finished = before && !s_ep1_tx.busy;
  spin_release(&s_usb_lock);
  local_irq_restore(flags);
  if (finished &&
      __atomic_exchange_n(&s_notify_net_writable, 0u, __ATOMIC_ACQ_REL) != 0u) {
    __atomic_store_n(&s_fire_net_writable, 1u, __ATOMIC_RELEASE);
    (void)os_sem_post(&s_usb_rx_sem);
  }
}

static void ep2_tx_isr(struct usb_device_t* usb_device, u32 ep) {
  (void)usb_device;
  (void)ep;
  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_usb_lock);
  uint8_t before = s_ep2_tx.busy;
  tx_kick_next_locked(&s_ep2_tx, EP_BTH_EVT_ACLOUT, true);
  uint8_t finished = before && !s_ep2_tx.busy;
  spin_release(&s_usb_lock);
  local_irq_restore(flags);
  if (finished &&
      __atomic_exchange_n(&s_notify_hci_writable, 0u, __ATOMIC_ACQ_REL) != 0u) {
    __atomic_store_n(&s_fire_hci_writable, 1u, __ATOMIC_RELEASE);
    (void)os_sem_post(&s_usb_rx_sem);
  }
}

static void ep4_tx_isr(struct usb_device_t* usb_device, u32 ep) {
  (void)usb_device;
  (void)ep;
  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_usb_lock);
  uint8_t before = s_ep4_tx.busy;
  tx_kick_next_locked(&s_ep4_tx, EP_BTH_ACLIN, false);
  uint8_t finished = before && !s_ep4_tx.busy;
  spin_release(&s_usb_lock);
  local_irq_restore(flags);
  if (finished &&
      __atomic_exchange_n(&s_notify_hci_writable, 0u, __ATOMIC_ACQ_REL) != 0u) {
    __atomic_store_n(&s_fire_hci_writable, 1u, __ATOMIC_RELEASE);
    (void)os_sem_post(&s_usb_rx_sem);
  }
}

static h2_pal_result_t tx_submit_task(usb_tx_state_t* tx, u32 ep, bool is_intr,
                                      bool use_ecm_zlp,
                                      uint32_t* notify_flag,
                                      const uint8_t* data, size_t len) {
  if (data == NULL || len == 0u || len > tx->capacity) {
    return H2_PAL_ERR_INVALID_ARG;
  }

  (void)os_mutex_pend(&tx->lock, 0);
  if (os_sem_pend(&tx->done, 5) != OS_NO_ERR) {
    if (notify_flag != NULL) {
      __atomic_store_n(notify_flag, 1u, __ATOMIC_RELEASE);
    }
    (void)os_mutex_post(&tx->lock);
    return H2_PAL_ERR_WOULD_BLOCK;
  }

  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_usb_lock);
  if (__atomic_load_n(&s_configured, __ATOMIC_ACQUIRE) == 0u ||
      (ep == EP_ECM && __atomic_load_n(&s_ecm_alt, __ATOMIC_ACQUIRE) == 0u)) {
    (void)os_sem_post(&tx->done);
    spin_release(&s_usb_lock);
    local_irq_restore(flags);
    (void)os_mutex_post(&tx->lock);
    return H2_PAL_ERR_UNAVAILABLE;
  }

  /* Verify TX hardware FIFO is idle before arming DMA so usb_g_*_write never
   * spins inside the critical section. */
  if ((usb_read_txcsr(s_usb_id, ep) & TXCSRP_TxPktRdy) != 0u) {
    (void)os_sem_post(&tx->done);
    spin_release(&s_usb_lock);
    local_irq_restore(flags);
    if (notify_flag != NULL) {
      __atomic_store_n(notify_flag, 1u, __ATOMIC_RELEASE);
    }
    (void)os_mutex_post(&tx->lock);
    return H2_PAL_ERR_WOULD_BLOCK;
  }

  memcpy(tx->staging, data, len);
  tx->len = (uint16_t)len;
  tx->offset = 0u;
  if (use_ecm_zlp) {
    tx->need_zlp = otg_usb_ecm_tx_needs_zlp(len, tx->mps) ? 1u : 0u;
  } else {
    tx->need_zlp = (tx->mps > 0u && (len % tx->mps) == 0u) ? 1u : 0u;
  }
  tx->busy = 1u;
  tx_kick_next_locked(tx, ep, is_intr);
  spin_release(&s_usb_lock);
  local_irq_restore(flags);

  (void)os_mutex_post(&tx->lock);
  return H2_PAL_OK;
}

/* ---- RX ISRs (EP1 OUT CDC-ECM, EP2 OUT BT ACL) -------------------------- */

static void ep1_rx_isr(struct usb_device_t* usb_device, u32 ep) {
  (void)ep;
  const usb_dev id = usb_device2id(usb_device);
  uint16_t mps = otg_usb_combo_bulk_mps(current_bus_speed(id));
  u8 pkt[512];
  u32 n = usb_g_bulk_read(id, EP_ECM, pkt, mps, 0);
  if (n > mps) n = mps;
  otg_usb_ecm_rx_feed(&s_ecm_rx, pkt, (size_t)n, mps, ecm_rx_ring_push_isr,
                      NULL);
}

static void ep2_rx_isr(struct usb_device_t* usb_device, u32 ep) {
  (void)ep;
  const usb_dev id = usb_device2id(usb_device);
  if ((usb_read_rxcsr(id, EP_BTH_EVT_ACLOUT) & RXCSRP_RxPktRdy) == 0u) {
    return;
  }
  /* Leave the packet inside the MUSB RX FIFO and mask EP2 RX interrupts so
   * hardware NAKs further Bulk OUT tokens until usb_rx_task has space and
   * consumes the transfer without dropping acknowledged HCI ACL packets. */
  usb_clr_intr_rxe(id, EP_BTH_EVT_ACLOUT);
  __atomic_store_n(&s_ep2_rx_pending, 1u, __ATOMIC_RELEASE);
  (void)os_sem_post(&s_usb_rx_sem);
}

/* ---- UAC 1.0 Mic ISO IN ISR (EP3 IN) ------------------------------------ */

static void ep3_mic_iso_tx_isr(struct usb_device_t* usb_device, u32 ep) {
  (void)ep;
  const usb_dev id = usb_device2id(usb_device);
  if (__atomic_load_n(&s_uac_alt, __ATOMIC_ACQUIRE) == 0u) return;

  const size_t nominal = OTG_USB_UAC_SAMPLE_RATE_HZ / 1000u;
  const size_t max_samples =
      OTG_USB_UAC_MAX_PACKET_SIZE / (OTG_USB_UAC_BITS_PER_SAMPLE / 8u);
  const size_t min_samples = nominal > 1u ? (nominal - 1u) : nominal;
  const size_t high_samples =
      (nominal + 1u) <= max_samples ? (nominal + 1u) : max_samples;

  size_t bytes = OTG_USB_UAC_NOMINAL_FRAME_BYTES;
  if (s_cfg.mic != NULL) {
    bytes = otg_uac_mic_pull_async_frame(s_cfg.mic, s_ep3_tx_dma, nominal,
                                         min_samples, high_samples);
  } else {
    memset(s_ep3_tx_dma, 0, bytes);
  }
  __asm__ volatile("csync" ::: "memory");
  (void)usb_g_iso_write(id, EP_UAC_MIC, NULL, (u32)bytes);
}

/* ---- Endpoint configuration / teardown ---------------------------------- */

static void configure_bth_endpoints(const usb_dev id, otg_usb_speed_t speed) {
  uint16_t bulk_mps = otg_usb_combo_bulk_mps(speed);
  uint16_t evt_mps = otg_usb_combo_bth_evt_mps(speed);

  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_usb_lock);
  s_ep2_tx.mps = evt_mps;
  s_ep4_tx.mps = bulk_mps;
  tx_state_reset_locked(&s_ep2_tx);
  tx_state_reset_locked(&s_ep4_tx);
  __atomic_fetch_add(&s_hci_reset_gen, 1u, __ATOMIC_ACQ_REL);
  __atomic_store_n(&s_ep2_rx_pending, 0u, __ATOMIC_RELEASE);
  spin_release(&s_usb_lock);
  local_irq_restore(flags);

  usb_g_set_intr_hander(id, EP_BTH_EVT_ACLOUT | USB_DIR_IN, ep2_tx_isr);
  usb_g_ep_config(id, EP_BTH_EVT_ACLOUT | USB_DIR_IN, USB_ENDPOINT_XFER_INT, 1,
                  s_ep2_tx_dma, evt_mps);
  usb_enable_ep(id, EP_BTH_EVT_ACLOUT);

  usb_g_set_intr_hander(id, EP_BTH_EVT_ACLOUT | USB_DIR_OUT, ep2_rx_isr);
  usb_g_ep_config(id, EP_BTH_EVT_ACLOUT | USB_DIR_OUT, USB_ENDPOINT_XFER_BULK,
                  1, s_ep2_rx_dma, bulk_mps);

  usb_g_set_intr_hander(id, EP_BTH_ACLIN | USB_DIR_IN, ep4_tx_isr);
  usb_g_ep_config(id, EP_BTH_ACLIN | USB_DIR_IN, USB_ENDPOINT_XFER_BULK, 1,
                  s_ep4_tx_dma, bulk_mps);
  usb_enable_ep(id, EP_BTH_ACLIN);
  (void)os_sem_post(&s_usb_rx_sem);
}

static void set_ecm_alt(const usb_dev id, uint8_t alt) {
  /* Mask EP1 interrupts before reconfiguring or tearing down. */
  usb_clr_intr_txe(id, EP_ECM);
  usb_clr_intr_rxe(id, EP_ECM);

  if (alt == 1u) {
    uint16_t bulk_mps = otg_usb_combo_bulk_mps(current_bus_speed(id));
    unsigned flags;
    local_irq_save(flags);
    spin_acquire(&s_usb_lock);
    s_ep1_tx.mps = bulk_mps;
    tx_state_reset_locked(&s_ep1_tx);
    otg_usb_ecm_rx_reset(&s_ecm_rx);
    __atomic_store_n(&s_ecm_alt, 1u, __ATOMIC_RELEASE);
    spin_release(&s_usb_lock);
    local_irq_restore(flags);

    usb_g_set_intr_hander(id, EP_ECM | USB_DIR_IN, ep1_tx_isr);
    usb_g_ep_config(id, EP_ECM | USB_DIR_IN, USB_ENDPOINT_XFER_BULK, 1,
                    s_ep1_tx_dma, bulk_mps);
    usb_enable_ep(id, EP_ECM);

    usb_g_set_intr_hander(id, EP_ECM | USB_DIR_OUT, ep1_rx_isr);
    usb_g_ep_config(id, EP_ECM | USB_DIR_OUT, USB_ENDPOINT_XFER_BULK, 1,
                    s_ep1_rx_dma, bulk_mps);
  } else {
    unsigned flags;
    local_irq_save(flags);
    spin_acquire(&s_usb_lock);
    __atomic_store_n(&s_ecm_alt, 0u, __ATOMIC_RELEASE);
    tx_state_reset_locked(&s_ep1_tx);
    otg_usb_ecm_rx_reset(&s_ecm_rx);
    spin_release(&s_usb_lock);
    local_irq_restore(flags);

    usb_g_set_intr_hander(id, EP_ECM | USB_DIR_IN, NULL);
    usb_g_set_intr_hander(id, EP_ECM | USB_DIR_OUT, NULL);
    usb_disable_ep(id, EP_ECM);
  }
}

static void set_uac_alt(struct usb_device_t* usb_device, uint8_t alt) {
  const usb_dev id = usb_device2id(usb_device);
  usb_clr_intr_txe(id, EP_UAC_MIC);

  if (alt == 1u) {
    if (s_cfg.mic != NULL) {
      otg_uac_mic_flush(s_cfg.mic);
      otg_uac_mic_set_active(s_cfg.mic, true);
    }
    __atomic_store_n(&s_uac_alt, 1u, __ATOMIC_RELEASE);
    if (s_cfg.on_mic_streaming != NULL) {
      s_cfg.on_mic_streaming(s_cfg.user, true);
    }
    usb_enable_ep(id, EP_UAC_MIC);
    usb_g_set_intr_hander(id, EP_UAC_MIC | USB_DIR_IN, ep3_mic_iso_tx_isr);
    usb_g_ep_config(id, EP_UAC_MIC | USB_DIR_IN, USB_ENDPOINT_XFER_ISOC, 1,
                    s_ep3_tx_dma, OTG_USB_UAC_MAX_PACKET_SIZE);
    ep3_mic_iso_tx_isr(usb_device, EP_UAC_MIC);
  } else {
    __atomic_store_n(&s_uac_alt, 0u, __ATOMIC_RELEASE);
    usb_g_set_intr_hander(id, EP_UAC_MIC | USB_DIR_IN, NULL);
    usb_disable_ep(id, EP_UAC_MIC);
    if (s_cfg.mic != NULL) {
      otg_uac_mic_set_active(s_cfg.mic, false);
    }
    if (s_cfg.on_mic_streaming != NULL) {
      s_cfg.on_mic_streaming(s_cfg.user, false);
    }
  }
}

static void teardown_all_endpoints(struct usb_device_t* usb_device) {
  const usb_dev id = usb_device2id(usb_device);
  set_uac_alt(usb_device, 0u);
  set_ecm_alt(id, 0u);

  usb_clr_intr_txe(id, EP_BTH_EVT_ACLOUT);
  usb_clr_intr_rxe(id, EP_BTH_EVT_ACLOUT);
  usb_clr_intr_txe(id, EP_BTH_ACLIN);

  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&s_usb_lock);
  __atomic_store_n(&s_configured, 0u, __ATOMIC_RELEASE);
  tx_state_reset_locked(&s_ep2_tx);
  tx_state_reset_locked(&s_ep4_tx);
  __atomic_fetch_add(&s_hci_reset_gen, 1u, __ATOMIC_ACQ_REL);
  __atomic_store_n(&s_ep2_rx_pending, 0u, __ATOMIC_RELEASE);
  spin_release(&s_usb_lock);
  local_irq_restore(flags);

  usb_g_set_intr_hander(id, EP_BTH_EVT_ACLOUT | USB_DIR_IN, NULL);
  usb_g_set_intr_hander(id, EP_BTH_EVT_ACLOUT | USB_DIR_OUT, NULL);
  usb_g_set_intr_hander(id, EP_BTH_ACLIN | USB_DIR_IN, NULL);
  usb_disable_ep(id, EP_BTH_EVT_ACLOUT);
  usb_disable_ep(id, EP_BTH_ACLIN);
  (void)os_sem_post(&s_usb_rx_sem);
}

static void combo_bus_reset(struct usb_device_t* usb_device, u32 itf) {
  (void)itf;
  s_ep0_rx_kind = EP0_RX_NONE;
  s_ep0_rx_expected = 0u;
  s_ep0_rx_got = 0u;
  teardown_all_endpoints(usb_device);
}

/* ---- EP0 SETUP & OUT Data Stage ----------------------------------------- */

static u32 combo_setup_rx(struct usb_device_t* usb_device,
                          struct usb_ctrlrequest* req) {
  (void)req;
  const usb_dev id = usb_device2id(usb_device);
  u32 cnt = usb_read_count0(id);
  u8 chunk[EP0_SETUP_LEN];
  if (cnt > sizeof(chunk)) cnt = sizeof(chunk);
  if (cnt > 0u) {
    usb_read_ep0(id, chunk, cnt);
  }

  if (s_ep0_rx_kind != EP0_RX_DISCARD && s_ep0_rx_got < s_ep0_rx_expected) {
    uint16_t space = (uint16_t)(s_ep0_rx_expected - s_ep0_rx_got);
    uint16_t take = cnt < space ? (uint16_t)cnt : space;
    if (s_ep0_rx_got + take <= sizeof(s_ep0_rx_buf)) {
      memcpy(s_ep0_rx_buf + s_ep0_rx_got, chunk, take);
    }
    s_ep0_rx_got = (uint16_t)(s_ep0_rx_got + take);
  } else if (s_ep0_rx_kind == EP0_RX_DISCARD) {
    uint16_t space = (uint16_t)(s_ep0_rx_expected - s_ep0_rx_got);
    uint16_t take = cnt < space ? (uint16_t)cnt : space;
    s_ep0_rx_got = (uint16_t)(s_ep0_rx_got + take);
  }

  if (s_ep0_rx_got < s_ep0_rx_expected && cnt == EP0_SETUP_LEN) {
    return USB_EP0_STAGE_OUT;
  }

  ep0_rx_kind_t kind = s_ep0_rx_kind;
  uint16_t total = s_ep0_rx_got;
  s_ep0_rx_kind = EP0_RX_NONE;
  s_ep0_rx_expected = 0u;
  s_ep0_rx_got = 0u;

  if (kind == EP0_RX_BTH_CMD) {
    if (total >= OTG_HCI_COMMAND_HEADER_LEN &&
        total == (uint16_t)(OTG_HCI_COMMAND_HEADER_LEN + s_ep0_rx_buf[2]) &&
        total <= OTG_HCI_PACKET_MAX) {
      cmd_rx_ring_push_isr(s_ep0_rx_buf, total);
    }
  } else if (kind == EP0_RX_UAC_MUTE) {
    if (total >= 1u && s_cfg.mic != NULL) {
      otg_uac_mic_set_mute(s_cfg.mic, s_ep0_rx_buf[0] != 0u);
    }
  } else if (kind == EP0_RX_UAC_VOL) {
    if (total >= 2u && s_cfg.mic != NULL) {
      int16_t vol = (int16_t)((uint16_t)s_ep0_rx_buf[0] |
                              ((uint16_t)s_ep0_rx_buf[1] << 8));
      otg_uac_mic_set_volume_q8(s_cfg.mic, vol);
    }
  }
  return USB_EP0_STAGE_SETUP;
}

static size_t write_string_by_index(uint8_t index, uint8_t* out, size_t cap) {
  switch (index) {
    case OTG_USB_STR_LANG:
      return otg_usb_combo_write_lang_desc(out, cap);
    case OTG_USB_STR_MANUFACTURER:
      return otg_usb_combo_write_string_desc(out, cap, "Gizlet");
    case OTG_USB_STR_PRODUCT:
      return otg_usb_combo_write_string_desc(out, cap,
                                             "OTG Device AC7912 Combo");
    case OTG_USB_STR_SERIAL:
      return otg_usb_combo_write_string_desc(
          out, cap, s_serial_str[0] != '\0' ? s_serial_str : "AC7912000001");
    case OTG_USB_STR_ECM_MAC:
      return otg_usb_combo_write_string_desc(out, cap, s_ecm_mac_str);
    case OTG_USB_STR_UAC_MIC:
      return otg_usb_combo_write_string_desc(out, cap, "OTG AC7912 Mic");
    default:
      return 0u;
  }
}

static u32 handle_get_descriptor(struct usb_device_t* usb_device,
                                 struct usb_ctrlrequest* req) {
  const usb_dev id = usb_device2id(usb_device);
  u8* buf = usb_get_setup_buffer(usb_device);
  uint8_t desc_type = HIBYTE(req->wValue);
  uint8_t desc_index = LOBYTE(req->wValue);
  size_t len = 0u;
  otg_usb_speed_t speed = current_bus_speed(id);

  switch (desc_type) {
    case USB_DT_DEVICE:
      len = otg_usb_combo_write_device_desc(buf, USB_SETUP_SIZE,
                                            OTG_USB_COMBO_VID,
                                            OTG_USB_COMBO_PID);
      break;
    case USB_DT_CONFIG:
      len = otg_usb_combo_write_config_desc(buf, USB_SETUP_SIZE, speed, false);
      break;
    case USB_DT_DEVICE_QUALIFIER:
      len = otg_usb_combo_write_qualifier_desc(buf, USB_SETUP_SIZE);
      break;
    case USB_DT_OTHER_SPEED_CONFIG: {
      otg_usb_speed_t other = (speed == OTG_USB_SPEED_HIGH)
                                  ? OTG_USB_SPEED_FULL
                                  : OTG_USB_SPEED_HIGH;
      len = otg_usb_combo_write_config_desc(buf, USB_SETUP_SIZE, other, true);
      break;
    }
    case USB_DT_STRING:
      len = write_string_by_index(desc_index, buf, USB_SETUP_SIZE);
      break;
    default:
      break;
  }

  if (len == 0u) {
    usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
  } else {
    usb_set_data_payload(usb_device, req, buf, (u32)len);
  }
  return 1u;
}

static u32 handle_uac_ac_class_req(struct usb_device_t* usb_device,
                                   struct usb_ctrlrequest* req) {
  const bool is_in = (req->bRequestType & USB_DIR_IN) != 0u;
  uint8_t unit_id = HIBYTE(req->wIndex);
  uint8_t cs = HIBYTE(req->wValue);
  u8* buf = usb_get_setup_buffer(usb_device);

  if (unit_id != OTG_USB_UAC_FU_MIC_ID) {
    usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
    return 1u;
  }

  if (cs == UAC_FU_MUTE_CONTROL) {
    if (is_in && req->bRequest == UAC_GET_CUR && req->wLength >= 1u) {
      buf[0] = (s_cfg.mic != NULL && otg_uac_mic_get_mute(s_cfg.mic)) ? 1u : 0u;
      usb_set_data_payload(usb_device, req, buf, 1u);
      return 1u;
    }
    if (!is_in && req->bRequest == UAC_SET_CUR && req->wLength == 1u) {
      s_ep0_rx_kind = EP0_RX_UAC_MUTE;
      s_ep0_rx_expected = 1u;
      s_ep0_rx_got = 0u;
      usb_set_setup_recv(usb_device, combo_setup_rx);
      return 1u;
    }
  } else if (cs == UAC_FU_VOLUME_CONTROL) {
    if (!is_in && req->bRequest == UAC_SET_CUR && req->wLength == 2u) {
      s_ep0_rx_kind = EP0_RX_UAC_VOL;
      s_ep0_rx_expected = 2u;
      s_ep0_rx_got = 0u;
      usb_set_setup_recv(usb_device, combo_setup_rx);
      return 1u;
    }
    if (is_in && req->wLength >= 2u) {
      int16_t val = 0;
      bool ok = true;
      switch (req->bRequest) {
        case UAC_GET_CUR:
          val = s_cfg.mic != NULL ? otg_uac_mic_get_volume_q8(s_cfg.mic) : 0;
          break;
        case UAC_GET_MIN:
          val = (int16_t)OTG_UAC_MIC_VOL_MIN_Q8;
          break;
        case UAC_GET_MAX:
          val = (int16_t)OTG_UAC_MIC_VOL_MAX_Q8;
          break;
        case UAC_GET_RES:
          val = (int16_t)OTG_UAC_MIC_VOL_RES_Q8;
          break;
        default:
          ok = false;
          break;
      }
      if (ok) {
        buf[0] = (u8)((uint16_t)val & 0xffu);
        buf[1] = (u8)(((uint16_t)val >> 8) & 0xffu);
        usb_set_data_payload(usb_device, req, buf, 2u);
        return 1u;
      }
    }
  }

  usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
  return 1u;
}

static u32 combo_setup_hook(struct usb_device_t* usb_device,
                            struct usb_ctrlrequest* req) {
  const usb_dev id = usb_device2id(usb_device);
  const bool is_in = (req->bRequestType & USB_DIR_IN) != 0u;
  uint8_t req_type = req->bRequestType & USB_TYPE_MASK;
  uint8_t recip = req->bRequestType & USB_RECIP_MASK;

  /* Bluetooth HCI Command on EP0: Linux btusb sends bmRequestType=0x20
   * (Class | Device); also accept 0x21 (Class | Interface 0). */
  if (req_type == USB_TYPE_CLASS && req->bRequest == 0x00u &&
      req->wValue == 0x0000u &&
      ((req->bRequestType == 0x20u && req->wIndex == 0x0000u) ||
       (req->bRequestType == 0x21u &&
        LOBYTE(req->wIndex) == OTG_USB_ITF_BTH_PRIMARY))) {
    if (req->wLength < OTG_HCI_COMMAND_HEADER_LEN ||
        req->wLength > OTG_HCI_COMMAND_HEADER_LEN + 255u ||
        !cmd_rx_ring_has_space_isr()) {
      usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
      return 1u;
    }
    s_ep0_rx_kind = EP0_RX_BTH_CMD;
    s_ep0_rx_expected = req->wLength;
    s_ep0_rx_got = 0u;
    usb_set_setup_recv(usb_device, combo_setup_rx);
    return 1u;
  }

  if (recip == USB_RECIP_DEVICE) {
    if (is_in && req_type == USB_TYPE_STANDARD &&
        req->bRequest == USB_REQ_GET_DESCRIPTOR) {
      return handle_get_descriptor(usb_device, req);
    }
    if (!is_in && req_type == USB_TYPE_STANDARD &&
        req->bRequest == USB_REQ_SET_CONFIGURATION) {
      if (usb_device->bDeviceStates == USB_DEFAULT) {
        usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        return 1u;
      }
      uint8_t cfg = LOBYTE(req->wValue);
      if (cfg == 1u) {
        otg_usb_speed_t speed = current_bus_speed(id);
        set_uac_alt(usb_device, 0u);
        set_ecm_alt(id, 0u);
        configure_bth_endpoints(id, speed);
        __atomic_store_n(&s_configured, 1u, __ATOMIC_RELEASE);
        usb_device->bDeviceStates = USB_CONFIGURED;
        usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
        return 1u;
      }
      if (cfg == 0u) {
        teardown_all_endpoints(usb_device);
        usb_device->bDeviceStates = USB_ADDRESS;
        usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
        return 1u;
      }
      usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
      return 1u;
    }
    return 0u;
  }

  if (recip == USB_RECIP_INTERFACE) {
    uint8_t itf = LOBYTE(req->wIndex);
    if (itf >= OTG_USB_COMBO_ITF_COUNT) {
      usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
      return 1u;
    }
    if (req_type == USB_TYPE_STANDARD) {
      if (is_in && req->bRequest == USB_REQ_GET_INTERFACE) {
        u8 alt = 0u;
        if (itf == OTG_USB_ITF_ECM_DATA) {
          alt = (u8)__atomic_load_n(&s_ecm_alt, __ATOMIC_ACQUIRE);
        } else if (itf == OTG_USB_ITF_UAC_MIC_AS) {
          alt = (u8)__atomic_load_n(&s_uac_alt, __ATOMIC_ACQUIRE);
        }
        u8* buf = usb_get_setup_buffer(usb_device);
        buf[0] = alt;
        usb_set_data_payload(usb_device, req, buf, 1u);
        return 1u;
      }
      if (!is_in && req->bRequest == USB_REQ_SET_INTERFACE) {
        if (usb_device->bDeviceStates != USB_CONFIGURED) {
          usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
          return 1u;
        }
        uint16_t alt = req->wValue;
        if (itf == OTG_USB_ITF_ECM_DATA && alt <= 1u) {
          set_ecm_alt(id, (uint8_t)alt);
          usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
          return 1u;
        }
        if (itf == OTG_USB_ITF_UAC_MIC_AS && alt <= 1u) {
          set_uac_alt(usb_device, (uint8_t)alt);
          usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
          return 1u;
        }
        if (alt == 0u) {
          usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
          return 1u;
        }
        usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
        return 1u;
      }
      if (is_in && req->bRequest == USB_REQ_GET_STATUS) {
        u8* buf = usb_get_setup_buffer(usb_device);
        buf[0] = 0u;
        buf[1] = 0u;
        usb_set_data_payload(usb_device, req, buf, 2u);
        return 1u;
      }
      usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
      return 1u;
    }

    if (req_type == USB_TYPE_CLASS) {
      if (itf == OTG_USB_ITF_ECM_CTRL) {
        if (!is_in && req->bRequest == USB_CDC_SET_ETHERNET_PACKET_FILTER) {
          usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
          return 1u;
        }
        if (!is_in && req->bRequest == USB_CDC_SET_ETHERNET_MULTICAST_FILTERS) {
          if (req->wLength > 0u) {
            s_ep0_rx_kind = EP0_RX_DISCARD;
            s_ep0_rx_expected = req->wLength;
            s_ep0_rx_got = 0u;
            usb_set_setup_recv(usb_device, combo_setup_rx);
          } else {
            usb_set_setup_phase(usb_device, USB_EP0_STAGE_SETUP);
          }
          return 1u;
        }
      } else if (itf == OTG_USB_ITF_UAC_AC) {
        return handle_uac_ac_class_req(usb_device, req);
      }
    }

    usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
    return 1u;
  }

  if (recip == USB_RECIP_ENDPOINT) {
    u32 ep = LOBYTE(req->wIndex) & 0x0fu;
    if (ep > 4u) {
      usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
      return 1u;
    }
    return 0u;
  }

  usb_set_setup_phase(usb_device, USB_EP0_SET_STALL);
  return 1u;
}

/* ---- Deferred task draining USB RX rings into PAL-locked sinks ---------- */

static bool hci_sink_can_accept(otg_hci_type_t type) {
  return s_cfg.hci_can_accept == NULL || s_cfg.hci_can_accept(s_cfg.user, type);
}

static bool drain_hci_acl_to_sink(void) {
  bool resumed = false;
  otg_usb_hci_rx_slot_t slot;
  while (otg_usb_hci_rx_count(&s_hci_rx) > 0u) {
    if (!hci_sink_can_accept(OTG_HCI_ACL)) break;
    bool step_resume = false;
    if (!otg_usb_hci_rx_pop(&s_hci_rx, &slot, &step_resume)) break;
    if (step_resume) resumed = true;
    if (s_cfg.hci_sink != NULL && s_cfg.hci_sink->receive != NULL) {
      s_cfg.hci_sink->receive(s_cfg.hci_sink->user, (otg_hci_type_t)slot.type,
                              slot.data, slot.len);
    }
  }
  return resumed;
}

static void usb_rx_task(void* arg) {
  (void)arg;
  uint32_t seen_hci_gen = __atomic_load_n(&s_hci_reset_gen, __ATOMIC_ACQUIRE);

  for (;;) {
    bool backpressured =
        otg_usb_hci_rx_count(&s_hci_rx) > 0u || s_hci_rx.bulk_paused ||
        (__atomic_load_n(&s_cmd_rx_r, __ATOMIC_RELAXED) !=
         __atomic_load_n(&s_cmd_rx_w, __ATOMIC_ACQUIRE));
    (void)os_sem_pend(&s_usb_rx_sem, backpressured ? 1 : 10);

    uint32_t cur_gen = __atomic_load_n(&s_hci_reset_gen, __ATOMIC_ACQUIRE);
    if (cur_gen != seen_hci_gen) {
      otg_usb_hci_rx_reset(&s_hci_rx);
      seen_hci_gen = cur_gen;
    }

    /* 1. Deliver EP0 HCI commands first so HCI_Reset can always recover. */
    for (;;) {
      uint32_t r = __atomic_load_n(&s_cmd_rx_r, __ATOMIC_RELAXED);
      uint32_t w = __atomic_load_n(&s_cmd_rx_w, __ATOMIC_ACQUIRE);
      if (r == w) break;
      const usb_cmd_rx_slot_t* slot =
          &s_cmd_rx_ring[r & (USB_CMD_RX_RING_DEPTH - 1u)];
      if (slot->gen == cur_gen) {
        if (!hci_sink_can_accept(OTG_HCI_COMMAND)) break;
        if (s_cfg.hci_sink != NULL && s_cfg.hci_sink->receive != NULL) {
          s_cfg.hci_sink->receive(s_cfg.hci_sink->user, OTG_HCI_COMMAND,
                                  slot->data, slot->len);
        }
      }
      __atomic_store_n(&s_cmd_rx_r, r + 1u, __ATOMIC_RELEASE);
    }

    /* 2. Deliver queued HCI ACL packets and pull from EP2 Bulk OUT only while
     * otg_usb_hci_rx has capacity; otherwise keep EP2 masked so MUSB hardware
     * NAKs the host instead of dropping acknowledged packets. */
    bool resume_bulk = drain_hci_acl_to_sink();

    if (__atomic_load_n(&s_configured, __ATOMIC_ACQUIRE) != 0u &&
        (__atomic_load_n(&s_ep2_rx_pending, __ATOMIC_ACQUIRE) != 0u ||
         resume_bulk)) {
      while (otg_usb_hci_rx_can_read_bulk(&s_hci_rx)) {
        u32 n = 0u;
        uint16_t mps = 64u;
        bool got_pkt = false;

        unsigned flags;
        local_irq_save(flags);
        spin_acquire(&s_usb_lock);
        if (__atomic_load_n(&s_configured, __ATOMIC_ACQUIRE) != 0u &&
            __atomic_load_n(&s_hci_reset_gen, __ATOMIC_ACQUIRE) == cur_gen) {
          if ((usb_read_rxcsr(s_usb_id, EP_BTH_EVT_ACLOUT) &
               RXCSRP_RxPktRdy) == 0u) {
            __atomic_store_n(&s_ep2_rx_pending, 0u, __ATOMIC_RELEASE);
            usb_set_intr_rxe(s_usb_id, EP_BTH_EVT_ACLOUT);
            if ((usb_read_rxcsr(s_usb_id, EP_BTH_EVT_ACLOUT) &
                 RXCSRP_RxPktRdy) != 0u) {
              usb_clr_intr_rxe(s_usb_id, EP_BTH_EVT_ACLOUT);
              __atomic_store_n(&s_ep2_rx_pending, 1u, __ATOMIC_RELEASE);
              mps = otg_usb_combo_bulk_mps(current_bus_speed(s_usb_id));
              n = usb_g_bulk_read(s_usb_id, EP_BTH_EVT_ACLOUT, s_ep2_task_buf,
                                  mps, 0);
              got_pkt = true;
            }
          } else {
            mps = otg_usb_combo_bulk_mps(current_bus_speed(s_usb_id));
            n = usb_g_bulk_read(s_usb_id, EP_BTH_EVT_ACLOUT, s_ep2_task_buf,
                                mps, 0);
            got_pkt = true;
          }
        }
        spin_release(&s_usb_lock);
        local_irq_restore(flags);

        if (!got_pkt) break;
        if (__atomic_load_n(&s_hci_reset_gen, __ATOMIC_ACQUIRE) != cur_gen) {
          break;
        }
        if (n > mps) n = mps;
        if (n > 0u) {
          (void)otg_usb_hci_rx_push_bulk(&s_hci_rx, s_ep2_task_buf, (size_t)n);
          (void)drain_hci_acl_to_sink();
        }
      }
      if (!otg_usb_hci_rx_can_read_bulk(&s_hci_rx)) {
        otg_usb_hci_rx_mark_bulk_paused(&s_hci_rx);
      }
    }

    for (;;) {
      uint32_t r = __atomic_load_n(&s_ecm_rx_r, __ATOMIC_RELAXED);
      uint32_t w = __atomic_load_n(&s_ecm_rx_w, __ATOMIC_ACQUIRE);
      if (r == w) break;
      const usb_ecm_rx_slot_t* slot =
          &s_ecm_rx_ring[r & (USB_ECM_RX_RING_DEPTH - 1u)];
      if (s_cfg.net_sink != NULL && s_cfg.net_sink->receive != NULL) {
        s_cfg.net_sink->receive(s_cfg.net_sink->user, slot->data, slot->len);
      }
      __atomic_store_n(&s_ecm_rx_r, r + 1u, __ATOMIC_RELEASE);
    }

    if (__atomic_exchange_n(&s_fire_hci_writable, 0u, __ATOMIC_ACQ_REL) != 0u &&
        s_cfg.hci_sink != NULL && s_cfg.hci_sink->writable != NULL) {
      s_cfg.hci_sink->writable(s_cfg.hci_sink->user);
    }
    if (__atomic_exchange_n(&s_fire_net_writable, 0u, __ATOMIC_ACQ_REL) != 0u &&
        s_cfg.net_sink != NULL && s_cfg.net_sink->writable != NULL) {
      s_cfg.net_sink->writable(s_cfg.net_sink->user);
    }
  }
}

/* ---- Exported host ports (Controller/Wi-Fi -> USB IN) ------------------- */

static h2_pal_result_t husb_hci_send(void* user, otg_hci_type_t type,
                                     const uint8_t* data, size_t len) {
  (void)user;
  if (type == OTG_HCI_EVENT) {
    return tx_submit_task(&s_ep2_tx, EP_BTH_EVT_ACLOUT, true, false,
                          &s_notify_hci_writable, data, len);
  }
  if (type == OTG_HCI_ACL) {
    return tx_submit_task(&s_ep4_tx, EP_BTH_ACLIN, false, false,
                          &s_notify_hci_writable, data, len);
  }
  return H2_PAL_ERR_UNSUPPORTED;
}

static h2_pal_result_t husb_ecm_send(void* user, const uint8_t* frame,
                                     size_t len) {
  (void)user;
  return tx_submit_task(&s_ep1_tx, EP_ECM, false, true, &s_notify_net_writable,
                        frame, len);
}

static const otg_hci_port_t s_hci_host_port = {
    .user = NULL,
    .send = husb_hci_send,
};

static const otg_net_port_t s_net_host_port = {
    .user = NULL,
    .send = husb_ecm_send,
};

/* ---- Fallback descriptor symbols required by cpu.a (usb_setup.c.o) ------ */

void get_device_descriptor(u8* ptr, const usb_dev usb_id) {
  (void)usb_id;
  (void)otg_usb_combo_write_device_desc(ptr, OTG_USB_DEVICE_DESC_LEN,
                                        OTG_USB_COMBO_VID, OTG_USB_COMBO_PID);
}

void get_language_str(u8* ptr) {
  (void)otg_usb_combo_write_lang_desc(ptr, 4u);
}

void get_manufacture_str(u8* ptr) {
  (void)write_string_by_index(OTG_USB_STR_MANUFACTURER, ptr, 64u);
}

void get_product_str(u8* ptr) {
  (void)write_string_by_index(OTG_USB_STR_PRODUCT, ptr, 64u);
}

void get_iserialnumber_str(u8* ptr) {
  (void)write_string_by_index(OTG_USB_STR_SERIAL, ptr, 64u);
}

void get_string_ee(u8* ptr) {
  ptr[0] = 0u;
  ptr[1] = USB_DT_STRING;
}

const u8* usb_get_config_desc(void) {
  static u8 s_cfg_hdr[OTG_USB_COMBO_CONFIG_DESC_LEN];
  (void)otg_usb_combo_write_config_desc(s_cfg_hdr, sizeof(s_cfg_hdr),
                                        OTG_USB_SPEED_HIGH, false);
  return s_cfg_hdr;
}

const u8* usb_get_string_desc(u32 id) {
  static u8 s_str_buf[64];
  if (id >= OTG_USB_STR_COUNT) return NULL;
  if (write_string_by_index((uint8_t)id, s_str_buf, sizeof(s_str_buf)) == 0u) {
    return NULL;
  }
  return s_str_buf;
}

/* ---- Public startup API ------------------------------------------------- */

static void tx_state_init(usb_tx_state_t* tx, uint8_t* buf, uint16_t cap,
                          u8* dma_buf, uint16_t dma_cap) {
  memset(tx, 0, sizeof(*tx));
  tx->staging = buf;
  tx->capacity = cap;
  tx->dma_buf = dma_buf;
  tx->dma_cap = dma_cap;
  os_mutex_create(&tx->lock);
  os_sem_create(&tx->done, 1);
}

h2_pal_result_t otg_jieli_husb_combo_start(
    const otg_jieli_husb_combo_config_t* cfg,
    const otg_hci_port_t** out_hci_port,
    const otg_net_port_t** out_net_port) {
  if (cfg == NULL || out_hci_port == NULL || out_net_port == NULL ||
      cfg->usb_id >= USB_MAX_HW_NUM) {
    return H2_PAL_ERR_INVALID_ARG;
  }

  uint32_t expected = 0u;
  if (!__atomic_compare_exchange_n(&s_started, &expected, 1u, 0,
                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    *out_hci_port = &s_hci_host_port;
    *out_net_port = &s_net_host_port;
    return H2_PAL_OK;
  }

  s_cfg = *cfg;
  s_usb_id = (usb_dev)cfg->usb_id;
  otg_usb_combo_format_mac_hex(cfg->ecm_mac, s_ecm_mac_str);
  memset(s_serial_str, 0, sizeof(s_serial_str));
  if (cfg->serial != NULL && cfg->serial[0] != '\0') {
    strncpy(s_serial_str, cfg->serial, sizeof(s_serial_str) - 1u);
  } else {
    strncpy(s_serial_str, s_ecm_mac_str, sizeof(s_serial_str) - 1u);
  }

  if (usb_config(s_usb_id) != 0u) {
    __atomic_store_n(&s_started, 0u, __ATOMIC_RELEASE);
    return H2_PAL_ERR_IO;
  }

  otg_usb_hci_rx_init(&s_hci_rx);
  otg_usb_ecm_rx_reset(&s_ecm_rx);
  tx_state_init(&s_ep1_tx, s_ep1_tx_stage, sizeof(s_ep1_tx_stage), s_ep1_tx_dma,
                sizeof(s_ep1_tx_dma));
  tx_state_init(&s_ep2_tx, s_ep2_tx_stage, sizeof(s_ep2_tx_stage), s_ep2_tx_dma,
                sizeof(s_ep2_tx_dma));
  tx_state_init(&s_ep4_tx, s_ep4_tx_stage, sizeof(s_ep4_tx_stage), s_ep4_tx_dma,
                sizeof(s_ep4_tx_dma));
  os_sem_create(&s_usb_rx_sem, 0);

  if (os_task_create(usb_rx_task, NULL, 17, 1024, 0, "otg_usb_rx") !=
      OS_NO_ERR) {
    __atomic_store_n(&s_started, 0u, __ATOMIC_RELEASE);
    return H2_PAL_ERR_NO_MEMORY;
  }
  usb_g_sie_init(s_usb_id);
  /* 0x60 = SoftConn (BIT6) | HSEnab (BIT5) -> USB 2.0 HS with FS fallback. */
  usb_write_power(s_usb_id, 0x60u);
  usb_slave_init(s_usb_id);

  usb_set_dma_raddr(s_usb_id, 0, s_ep0_dma);
  usb_set_dma_raddr(s_usb_id, 1, s_ep1_rx_dma);
  usb_set_dma_raddr(s_usb_id, 2, s_ep2_rx_dma);
  usb_set_dma_raddr(s_usb_id, 3, s_ep0_dma);
  usb_set_dma_raddr(s_usb_id, 4, s_ep0_dma);

  struct usb_device_t* dev = usb_id2device(s_usb_id);
  usb_set_setup_hook(dev, combo_setup_hook);
  (void)usb_set_reset_hander(s_usb_id, 0, combo_bus_reset);

  usb_write_intr_usbe(s_usb_id, INTRUSB_RESET_BABBLE | INTRUSB_SUSPEND);
  usb_clr_intr_txe(s_usb_id, -1);
  usb_clr_intr_rxe(s_usb_id, -1);
  usb_set_intr_txe(s_usb_id, 0);
  usb_set_intr_rxe(s_usb_id, 0);
  usb_g_isr_reg(s_usb_id, 3, 0);

  *out_hci_port = &s_hci_host_port;
  *out_net_port = &s_net_host_port;
  return H2_PAL_OK;
}

bool otg_jieli_husb_combo_is_configured(void) {
  return __atomic_load_n(&s_configured, __ATOMIC_ACQUIRE) != 0u;
}
