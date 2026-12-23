#ifndef OTG_AC7912_DONGLE_BOARD_H
#define OTG_AC7912_DONGLE_BOARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "h2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Populate a GizOS Runtime configuration for the AC7912AB dongle. */
h2_pal_result_t otg_ac7912_dongle_runtime_config(
    h2_runtime_config_t* out_config);

/* Drive LED2 (blue LED on PC10, active-HIGH). */
void otg_ac7912_dongle_set_led(bool on);

/* Read K2 (user button on PB1, active-LOW). Returns true while pressed. */
bool otg_ac7912_dongle_button_pressed(void);

/* Read a stable 6-byte device MAC derived from norflash UUID / VM config. */
int otg_ac7912_dongle_get_base_mac(uint8_t out_mac[6]);

/* Format a 12-character uppercase hex USB serial string into out. */
void otg_ac7912_dongle_format_serial(char* out, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
