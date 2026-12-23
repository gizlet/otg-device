#ifndef OTG_JIELI_AMIC_H
#define OTG_JIELI_AMIC_H

/*
 * JieLi WL82 analog MEMS microphone capture (MIC1P/MIC1N) feeding the
 * lock-free otg_uac_mic_t S16LE ring buffer.
 *
 * Streaming start/stop requests from USB EP0 ISR are latched atomically and
 * applied in task context via otg_jieli_amic_poll() so audio_server open/close
 * calls never run from interrupt context.
 */

#include "core/h2_pal_errors.h"
#include "otg_uac_mic.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

h2_pal_result_t otg_jieli_amic_init(otg_uac_mic_t* mic);

/* ISR-safe: request microphone ADC capture to start or stop. */
void otg_jieli_amic_request_streaming(bool active);

/* Task context: apply pending streaming state changes to audio_server. */
void otg_jieli_amic_poll(void);

#ifdef __cplusplus
}
#endif

#endif
