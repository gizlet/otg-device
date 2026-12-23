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

int main(void) {
  test_push_pull_wrap_and_underrun();
  test_overrun_mute_and_gain();
  if (failures != 0) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
