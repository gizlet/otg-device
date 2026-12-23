#include "otg_uac_mic.h"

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

static int16_t read_s16le(const uint8_t* p) {
  return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void test_push_pull_wrap_and_underrun(void) {
  otg_uac_mic_t mic;
  otg_uac_mic_init(&mic);

  /* Inactive mic drops pushed audio. */
  int16_t in[16];
  for (int i = 0; i < 16; ++i) in[i] = (int16_t)(1000 + i * 10);
  CHECK(otg_uac_mic_push_pcm(&mic, in, sizeof(in)) == 0u);

  otg_uac_mic_set_active(&mic, true);
  CHECK(otg_uac_mic_is_active(&mic));

  /* Push and pull across ring wrap boundary. */
  for (int iter = 0; iter < 200; ++iter) {
    for (int i = 0; i < 16; ++i) in[i] = (int16_t)(iter * 16 + i);
    CHECK(otg_uac_mic_push_pcm(&mic, in, sizeof(in)) == 16u);
    uint8_t out[32];
    CHECK(otg_uac_mic_pull_frame(&mic, out, 16u) == 32u);
    for (int i = 0; i < 16; ++i) {
      CHECK(read_s16le(out + i * 2) == in[i]);
    }
  }

  /* Pull from empty ring zero-fills and counts underrun. */
  uint8_t empty[32];
  memset(empty, 0xFF, sizeof(empty));
  CHECK(otg_uac_mic_pull_frame(&mic, empty, 16u) == 32u);
  for (size_t i = 0; i < sizeof(empty); ++i) CHECK(empty[i] == 0u);
  CHECK(otg_uac_mic_stats(&mic).underrun_frames == 1u);
}

static void test_overrun_mute_and_gain(void) {
  otg_uac_mic_t mic;
  otg_uac_mic_init(&mic);
  otg_uac_mic_set_active(&mic, true);

  /* Fill ring completely, then push 32 extra samples -> 32 dropped. */
  int16_t block[64];
  for (int i = 0; i < 64; ++i) block[i] = 10000;
  for (size_t i = 0; i < OTG_UAC_MIC_RING_SAMPLES / 64u; ++i) {
    CHECK(otg_uac_mic_push_pcm(&mic, block, sizeof(block)) == 64u);
  }
  CHECK(otg_uac_mic_push_pcm(&mic, block, 64u) == 0u);
  CHECK(otg_uac_mic_stats(&mic).dropped_overrun_samples == 32u);

  /* Mute outputs silence while still draining samples. */
  otg_uac_mic_set_mute(&mic, true);
  uint8_t out[32];
  CHECK(otg_uac_mic_pull_frame(&mic, out, 16u) == 32u);
  for (size_t i = 0; i < sizeof(out); ++i) CHECK(out[i] == 0u);
  otg_uac_mic_set_mute(&mic, false);

  /* -6 dB halves amplitude (~5010 for input 10000). */
  otg_uac_mic_set_volume_q8(&mic, (int16_t)(-6 * 256));
  CHECK(otg_uac_mic_get_volume_q8(&mic) == -6 * 256);
  CHECK(otg_uac_mic_pull_frame(&mic, out, 16u) == 32u);
  int16_t scaled = read_s16le(out);
  CHECK(scaled >= 4900 && scaled <= 5150);

  /* +12 dB saturates cleanly without wrapping negative. */
  otg_uac_mic_set_volume_q8(&mic, (int16_t)(20 * 256)); /* clamped to +12 dB */
  CHECK(otg_uac_mic_get_volume_q8(&mic) == OTG_UAC_MIC_VOL_MAX_Q8);
  CHECK(otg_uac_mic_pull_frame(&mic, out, 16u) == 32u);
  CHECK(read_s16le(out) == 32767);
}

/* Simulate sustained asynchronous capture over 30 simulated minutes (1.8M ms)
 * with +/-200 ppm ADC clock drift delivering 10 ms (160-sample) bursts.
 * Fixed 16-sample pulls would overflow at ~10.7 min (+200 ppm) or starve at
 * -200 ppm; adaptive 15..17 sample async pulls must maintain bounded occupancy
 * with zero dropped samples, zero post-prefill underruns, and exact sample
 * continuity. */
static void run_clock_drift_sim(int32_t drift_ppm) {
  otg_uac_mic_t mic;
  otg_uac_mic_init(&mic);
  otg_uac_mic_set_active(&mic, true);

  /* Pre-seed with 512 samples (target midpoint = 32 ms) to represent steady
   * state after initial startup. */
  uint32_t tx_seq = 0u;
  int16_t burst[160];
  for (int b = 0; b < 3; ++b) {
    for (int i = 0; i < 160; ++i) burst[i] = (int16_t)(tx_seq++);
    CHECK(otg_uac_mic_push_pcm(&mic, burst, sizeof(burst)) == 160u);
  }

  /* Fixed-point accumulator in millionths of a sample per 1 ms USB frame:
   * nominal = 16,000,000; drifted = 16 * (1,000,000 + drift_ppm). */
  const uint64_t rate_per_ms_ppm =
      (uint64_t)(16 * (1000000 + (int64_t)drift_ppm));
  uint64_t adc_acc = 0u;
  uint32_t rx_seq = 0u;
  size_t min_bytes = 999u;
  size_t max_bytes = 0u;
  size_t max_avail = 0u;

  /* 1,800,000 ms = 30 minutes of continuous streaming. */
  for (uint32_t ms = 0u; ms < 1800000u; ++ms) {
    adc_acc += rate_per_ms_ppm;
    while (adc_acc >= 160ULL * 1000000ULL) {
      adc_acc -= 160ULL * 1000000ULL;
      for (int i = 0; i < 160; ++i) burst[i] = (int16_t)(tx_seq++);
      CHECK(otg_uac_mic_push_pcm(&mic, burst, sizeof(burst)) == 160u);
    }

    size_t avail = otg_uac_mic_available(&mic);
    if (avail > max_avail) max_avail = avail;

    uint8_t iso[36];
    size_t bytes = otg_uac_mic_pull_async_frame(&mic, iso, 16u, 15u, 17u);
    CHECK(bytes >= 30u && bytes <= 34u && (bytes & 1u) == 0u);
    if (bytes < min_bytes) min_bytes = bytes;
    if (bytes > max_bytes) max_bytes = bytes;

    size_t samples = bytes / 2u;
    for (size_t i = 0u; i < samples; ++i) {
      if (read_s16le(iso + i * 2u) != (int16_t)(rx_seq++)) {
        CHECK(0);
        return;
      }
    }
  }

  otg_uac_mic_stats_t st = otg_uac_mic_stats(&mic);
  CHECK(st.dropped_overrun_samples == 0u);
  CHECK(st.underrun_frames == 0u);
  CHECK(max_avail < OTG_UAC_MIC_RING_SAMPLES - 512u);
  if (drift_ppm > 0) {
    CHECK(max_bytes == 34u); /* exercised 17-sample fast frames */
  } else if (drift_ppm < 0) {
    CHECK(min_bytes == 30u); /* exercised 15-sample slow frames */
  }
}

static void test_async_clock_drift(void) {
  run_clock_drift_sim(+200);
  run_clock_drift_sim(-200);
}

int main(void) {
  test_push_pull_wrap_and_underrun();
  test_overrun_mute_and_gain();
  test_async_clock_drift();
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
