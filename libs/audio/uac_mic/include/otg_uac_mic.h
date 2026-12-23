#ifndef OTG_UAC_MIC_H
#define OTG_UAC_MIC_H

/*
 * Lock-free SPSC S16LE mono PCM ring buffer and UAC 1.0 gain/mute state.
 *
 * Producer: audio capture task pushes S16LE samples from the microphone ADC.
 * Consumer: USB asynchronous isochronous IN callback pulls one 1 ms frame
 * (nominally 16 samples = 32 bytes at 16 kHz mono, flexing +/-1 sample per ms
 * based on ring occupancy to track ADC vs. USB SOF clock drift) without ever
 * blocking or taking a mutex, so it is safe to call directly from USB ISR
 * context.
 *
 * Buffer size is a power-of-two sample count (2048 samples = 128 ms at 16 kHz)
 * so modulo wraps with a bitmask and whole-sample alignment is guaranteed.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 2048 samples = 4096 bytes = 128 ms of 16 kHz 16-bit mono PCM. */
#define OTG_UAC_MIC_RING_SAMPLES 2048u
#define OTG_UAC_MIC_RING_MASK (OTG_UAC_MIC_RING_SAMPLES - 1u)

/* Occupancy deadband for asynchronous USB ISO IN rate matching (centered around
 * 512 samples = 32 ms, wide enough to absorb 10 ms / 160-sample ADC bursts). */
#define OTG_UAC_MIC_LOW_WATERMARK 256u
#define OTG_UAC_MIC_HIGH_WATERMARK 768u

/* UAC 1.0 Feature Unit volume range in 1/256 dB signed Q8.8 fixed-point:
 *   min = -30.0 dB (-7680), max = +12.0 dB (+3072), res = 1.0 dB (256),
 *   default = 0.0 dB (0). */
#define OTG_UAC_MIC_VOL_MIN_Q8 (-7680)
#define OTG_UAC_MIC_VOL_MAX_Q8 (3072)
#define OTG_UAC_MIC_VOL_RES_Q8 (256)
#define OTG_UAC_MIC_VOL_DEF_Q8 (0)

typedef struct otg_uac_mic_stats {
  uint32_t pushed_samples;
  uint32_t dropped_overrun_samples;
  uint32_t pulled_frames;
  uint32_t underrun_frames;
} otg_uac_mic_stats_t;

typedef struct otg_uac_mic {
  int16_t samples[OTG_UAC_MIC_RING_SAMPLES];
  /* Monotonic sample indices; masked only when indexing samples[]. */
  uint32_t write_idx;
  uint32_t read_idx;
  uint32_t active;
  uint32_t mute;
  int32_t volume_q8;
  uint32_t gain_q10; /* linear gain in Q10 fixed-point (1024 = 0 dB) */
  uint32_t pushed_samples;
  uint32_t dropped_overrun_samples;
  uint32_t pulled_frames;
  uint32_t underrun_frames;
} otg_uac_mic_t;

void otg_uac_mic_init(otg_uac_mic_t* mic);

/** Start or stop USB streaming (called on SET_INTERFACE alt 1 / alt 0). */
void otg_uac_mic_set_active(otg_uac_mic_t* mic, bool active);
bool otg_uac_mic_is_active(const otg_uac_mic_t* mic);

/** Reset buffered audio without losing mute/volume settings. */
void otg_uac_mic_flush(otg_uac_mic_t* mic);

/** UAC 1.0 Feature Unit mute and volume (1/256 dB Q8.8) accessors. */
void otg_uac_mic_set_mute(otg_uac_mic_t* mic, bool mute);
bool otg_uac_mic_get_mute(const otg_uac_mic_t* mic);
void otg_uac_mic_set_volume_q8(otg_uac_mic_t* mic, int16_t volume_q8);
int16_t otg_uac_mic_get_volume_q8(const otg_uac_mic_t* mic);

/**
 * Producer (ADC capture task): push @p byte_len bytes of S16LE mono PCM.
 * Trailing odd byte (if any) is ignored to preserve 16-bit alignment.
 * Samples beyond free ring capacity are dropped and counted.
 * Returns the number of samples written.
 */
size_t otg_uac_mic_push_pcm(otg_uac_mic_t* mic, const void* pcm_bytes,
                            size_t byte_len);

/**
 * Consumer (USB ISO IN ISR): fill @p out_bytes with exactly @p sample_count
 * S16LE samples (2 * sample_count bytes). Applies mute/gain and zero-fills any
 * shortfall on underrun. Returns byte count written (2 * sample_count).
 */
size_t otg_uac_mic_pull_frame(otg_uac_mic_t* mic, void* out_bytes,
                              size_t sample_count);

/**
 * Choose the next asynchronous USB ISO IN packet length (in samples) from the
 * current ring occupancy:
 *   - occupancy > OTG_UAC_MIC_HIGH_WATERMARK -> @p max_samples (drain faster)
 *   - occupancy < OTG_UAC_MIC_LOW_WATERMARK  -> @p min_samples (drain slower)
 *   - otherwise                              -> @p nominal_samples
 */
size_t otg_uac_mic_async_frame_samples(const otg_uac_mic_t* mic,
                                       size_t nominal_samples,
                                       size_t min_samples, size_t max_samples);

/**
 * Consumer (USB asynchronous ISO IN ISR): pull an occupancy-adapted frame of
 * between @p min_samples and @p max_samples S16LE samples so ADC vs. USB SOF
 * clock drift cannot accumulate into overrun or underrun.
 * Returns byte count written (2 * chosen_samples).
 */
size_t otg_uac_mic_pull_async_frame(otg_uac_mic_t* mic, void* out_bytes,
                                    size_t nominal_samples, size_t min_samples,
                                    size_t max_samples);

/** Current buffered sample count (approximate snapshot). */
size_t otg_uac_mic_available(const otg_uac_mic_t* mic);

/** Snapshot of counters. */
otg_uac_mic_stats_t otg_uac_mic_stats(const otg_uac_mic_t* mic);

#ifdef __cplusplus
}
#endif

#endif
