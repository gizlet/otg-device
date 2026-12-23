#include "otg_usb_bth_clamp.h"

#define HCI_EVT_COMMAND_COMPLETE 0x0Eu
#define HCI_OPC_READ_BUFFER_SIZE 0x1005u
#define HCI_OPC_LE_READ_BUFFER_SIZE 0x2002u
#define HCI_OPC_LE_READ_BUFFER_SIZE_V2 0x2060u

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
