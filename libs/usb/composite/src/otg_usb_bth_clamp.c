#include "otg_usb_bth_clamp.h"

#include "otg_hci.h"

#include <string.h>

#define HCI_EVT_COMMAND_COMPLETE 0x0Eu
#define HCI_OPC_READ_BUFFER_SIZE 0x1005u
#define HCI_OPC_LE_READ_BUFFER_SIZE 0x2002u
#define HCI_OPC_LE_READ_BUFFER_SIZE_V2 0x2060u

/* HCI ACL header PB flag mask (bits 13:12) and Continuing Fragment (0b01). */
#define HCI_ACL_PB_MASK 0x3000u
#define HCI_ACL_PB_CONTINUING 0x1000u

static uint16_t read_le16(const uint8_t* p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void write_le16(uint8_t* p, uint16_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

bool otg_usb_bth_clamp_event(uint8_t* event, size_t len,
                             uint16_t max_acl_payload, bool disable_sco) {
  if (event == NULL || len < 6u || max_acl_payload == 0u) return false;
  if (event[0] != HCI_EVT_COMMAND_COMPLETE) return false;
  /* Layout: [0]=0x0E [1]=param_len [2]=num_cmds [3..4]=opcode [5]=status. */
  if (event[5] != 0x00u) return false;

  const uint16_t opcode = read_le16(event + 3u);
  bool changed = false;

  if (opcode == HCI_OPC_READ_BUFFER_SIZE && len >= 13u) {
    const uint16_t acl_len = read_le16(event + 6u);
    if (acl_len > max_acl_payload) {
      write_le16(event + 6u, max_acl_payload);
      changed = true;
    }
    if (disable_sco) {
      if (event[8] != 0u || event[11] != 0u || event[12] != 0u) {
        event[8] = 0u;
        event[11] = 0u;
        event[12] = 0u;
        changed = true;
      }
    }
  } else if ((opcode == HCI_OPC_LE_READ_BUFFER_SIZE && len >= 9u) ||
             (opcode == HCI_OPC_LE_READ_BUFFER_SIZE_V2 && len >= 12u)) {
    const uint16_t le_acl_len = read_le16(event + 6u);
    if (le_acl_len > max_acl_payload) {
      write_le16(event + 6u, max_acl_payload);
      changed = true;
    }
  }
  return changed;
}

bool otg_usb_bth_fragment_acl(const uint8_t* packet, size_t len,
                              uint16_t max_payload,
                              otg_usb_bth_acl_frag_cb_t emit, void* user) {
  if (packet == NULL || len < OTG_HCI_ACL_HEADER_LEN || max_payload == 0u ||
      max_payload > OTG_HCI_ACL_PAYLOAD_MAX) {
    return false;
  }

  const uint16_t payload_len = read_le16(packet + 2u);
  if ((size_t)payload_len + OTG_HCI_ACL_HEADER_LEN != len) {
    return false;
  }

  if (payload_len <= max_payload) {
    if (emit != NULL) {
      emit(user, packet, len);
    }
    return true;
  }

  const uint16_t first_hdr = read_le16(packet);
  const uint16_t cont_hdr =
      (uint16_t)((first_hdr & ~HCI_ACL_PB_MASK) | HCI_ACL_PB_CONTINUING);

  uint8_t frag[OTG_HCI_PACKET_MAX];
  size_t off = 0u;
  while (off < payload_len) {
    size_t chunk = (size_t)payload_len - off;
    if (chunk > max_payload) chunk = max_payload;
    write_le16(frag, off == 0u ? first_hdr : cont_hdr);
    write_le16(frag + 2u, (uint16_t)chunk);
    memcpy(frag + OTG_HCI_ACL_HEADER_LEN,
           packet + OTG_HCI_ACL_HEADER_LEN + off, chunk);
    if (emit != NULL) {
      emit(user, frag, OTG_HCI_ACL_HEADER_LEN + chunk);
    }
    off += chunk;
  }
  return true;
}

bool otg_usb_bth_cmd_len_valid(size_t len, size_t max_cmd_len) {
  size_t limit = max_cmd_len;
  if (limit == 0u || limit > OTG_HCI_PACKET_MAX) {
    limit = OTG_HCI_PACKET_MAX;
  }
  return len >= OTG_HCI_COMMAND_HEADER_LEN && len <= limit;
}
