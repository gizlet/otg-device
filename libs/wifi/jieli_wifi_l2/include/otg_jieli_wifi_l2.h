#ifndef OTG_JIELI_WIFI_L2_H
#define OTG_JIELI_WIFI_L2_H

/*
 * JieLi WL82 Wi-Fi Station Layer-2 Ethernet bridge driver.
 *
 * Overrides lwip_2_2_0.a's weak lwip_low_level_inputput_filter() hook to
 * forward received 802.3 Ethernet frames directly to the USB CDC-ECM bridge
 * (while passing EAPOL/RSN frames to wpa_supplicant), and transmits host
 * Ethernet frames via netdev_alloc_output_buf() / netdev_send_data().
 *
 * Also implements otg_wifi_ctrl_ops_t for in-band UDP/7912 scan/connect/status.
 */

#include "otg_wifi_bridge.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

h2_pal_result_t otg_jieli_wifi_l2_start(const uint8_t sta_mac[6],
                                        const otg_net_sink_t* rx_sink,
                                        const otg_net_port_t** out_tx_port,
                                        const otg_wifi_ctrl_ops_t** out_ctrl);

#ifdef __cplusplus
}
#endif

#endif
