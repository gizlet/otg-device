#include "otg_uac_mic.h"

#include <string.h>

static uint32_t atomic_load_u32(const uint32_t* ptr) {
  return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
}

static void atomic_store_u32(uint32_t* ptr, uint32_t val) {
  __atomic_store_n(ptr, val, __ATOMIC_RELEASE);
}

static int32_t atomic_load_i32(const int32_t* ptr) {
  return __atomic_load_n(ptr, __ATOMIC_ACQUIRE);
}

static void atomic_store_i32(int32_t* ptr, int32_t val) {
  __atomic_store_n(ptr, val, __ATOMIC_RELEASE);
}

/* Linear gain table in Q10 (1024 = 0 dB) for whole dB steps from -30 to +12 dB
 * (43 entries): round(1024 * 10^(db / 20)). Avoids libm/floating point in ISR. */
static const uint16_t kGainQ10Table[43] = {
    32u,   36u,   41u,   46u,   51u,   58u,   65u,   72u,   81u,   91u,
    102u,  115u,  129u,  145u,  162u,  182u,  204u,  229u,  257u,  289u,
    324u,  363u,  408u,  457u,  513u,  576u,  646u,  725u,  813u,  913u,
    1024u, /* 0 dB (index 30) */
    1149u, 1289u, 1446u, 1623u, 1821u, 2043u, 2292u, 2572u, 2886u, 3238u,
    3633u, 4077u, /* +12 dB (index 42) */
};

static uint32_t volume_q8_to_gain_q10(int32_t volume_q8) {
  if (volume_q8 <= OTG_UAC_MIC_VOL_MIN_Q8) return kGainQ10Table[0];
  if (volume_q8 >= OTG_UAC_MIC_VOL_MAX_Q8) return kGainQ10Table[42];
  int32_t db = volume_q8 / 256;
  int32_t idx = db + 30;
  if (idx < 0) idx = 0;
  if (idx > 42) idx = 42;
  return kGainQ10Table[idx];
}

static int16_t scale_sample(int16_t s, uint32_t gain_q10) {
  if (gain_q10 == 1024u) return s;
  int32_t scaled = ((int32_t)s * (int32_t)gain_q10) / 1024;
  if (scaled > 32767) return 32767;
  if (scaled < -32768) return -32768;
  return (int16_t)scaled;
}

void otg_uac_mic_init(otg_uac_mic_t* mic) {
  if (mic == NULL) return;
  memset(mic, 0, sizeof(*mic));
  atomic_store_i32(&mic->volume_q8, OTG_UAC_MIC_VOL_DEF_Q8);
  atomic_store_u32(&mic->gain_q10, volume_q8_to_gain_q10(OTG_UAC_MIC_VOL_DEF_Q8));
}

void otg_uac_mic_set_active(otg_uac_mic_t* mic, bool active) {
  if (mic == NULL) return;
  atomic_store_u32(&mic->active, active ? 1u : 0u);
}

bool otg_uac_mic_is_active(const otg_uac_mic_t* mic) {
  if (mic == NULL) return false;
  return atomic_load_u32(&mic->active) != 0u;
}

void otg_uac_mic_flush(otg_uac_mic_t* mic) {
  if (mic == NULL) return;
  /* Advance read_idx to write_idx; safe when consumer is inactive or paused. */
  uint32_t w = atomic_load_u32(&mic->write_idx);
  atomic_store_u32(&mic->read_idx, w);
}

void otg_uac_mic_set_mute(otg_uac_mic_t* mic, bool mute) {
  if (mic == NULL) return;
  atomic_store_u32(&mic->mute, mute ? 1u : 0u);
}

bool otg_uac_mic_get_mute(const otg_uac_mic_t* mic) {
  if (mic == NULL) return false;
  return atomic_load_u32(&mic->mute) != 0u;
}

void otg_uac_mic_set_volume_q8(otg_uac_mic_t* mic, int16_t volume_q8) {
  if (mic == NULL) return;
  int32_t clamped = volume_q8;
  if (clamped < OTG_UAC_MIC_VOL_MIN_Q8) clamped = OTG_UAC_MIC_VOL_MIN_Q8;
  if (clamped > OTG_UAC_MIC_VOL_MAX_Q8) clamped = OTG_UAC_MIC_VOL_MAX_Q8;
  atomic_store_i32(&mic->volume_q8, clamped);
  atomic_store_u32(&mic->gain_q10, volume_q8_to_gain_q10(clamped));
}

int16_t otg_uac_mic_get_volume_q8(const otg_uac_mic_t* mic) {
  if (mic == NULL) return OTG_UAC_MIC_VOL_DEF_Q8;
  return (int16_t)atomic_load_i32(&mic->volume_q8);
}

size_t otg_uac_mic_push_pcm(otg_uac_mic_t* mic, const void* pcm_bytes,
                            size_t byte_len) {
  if (mic == NULL || pcm_bytes == NULL || byte_len < 2u) return 0u;
  if (atomic_load_u32(&mic->active) == 0u) return 0u;

  const size_t total_samples = byte_len / sizeof(int16_t);
  const uint8_t* src = (const uint8_t*)pcm_bytes;

  const uint32_t w = atomic_load_u32(&mic->write_idx);
  const uint32_t r = atomic_load_u32(&mic->read_idx);
  const uint32_t used = w - r;
  const uint32_t free_space =
      used >= OTG_UAC_MIC_RING_SAMPLES ? 0u : OTG_UAC_MIC_RING_SAMPLES - used;

  size_t take = total_samples;
  if (take > free_space) {
    const uint32_t dropped = (uint32_t)(take - free_space);
    __atomic_fetch_add(&mic->dropped_overrun_samples, dropped, __ATOMIC_RELAXED);
    take = free_space;
  }

  for (size_t i = 0u; i < take; ++i) {
    /* Read little-endian S16LE safely regardless of input pointer alignment. */
    const uint16_t lo = src[i * 2u];
    const uint16_t hi = src[i * 2u + 1u];
    mic->samples[(w + (uint32_t)i) & OTG_UAC_MIC_RING_MASK] =
        (int16_t)(lo | (hi << 8));
  }

  atomic_store_u32(&mic->write_idx, w + (uint32_t)take);
  __atomic_fetch_add(&mic->pushed_samples, (uint32_t)take, __ATOMIC_RELAXED);
  return take;
}

size_t otg_uac_mic_pull_frame(otg_uac_mic_t* mic, void* out_bytes,
                              size_t sample_count) {
  if (mic == NULL || out_bytes == NULL || sample_count == 0u) return 0u;
  uint8_t* dst = (uint8_t*)out_bytes;
  const size_t out_len = sample_count * sizeof(int16_t);

  const uint32_t r = atomic_load_u32(&mic->read_idx);
  const uint32_t w = atomic_load_u32(&mic->write_idx);
  const uint32_t avail = w - r;
  const bool muted = atomic_load_u32(&mic->mute) != 0u;
  const uint32_t gain_q10 = atomic_load_u32(&mic->gain_q10);

  size_t copy = sample_count;
  if (copy > avail) {
    copy = avail;
    __atomic_fetch_add(&mic->underrun_frames, 1u, __ATOMIC_RELAXED);
  }

  if (muted) {
    memset(dst, 0, out_len);
  } else {
    for (size_t i = 0u; i < copy; ++i) {
      const int16_t raw = mic->samples[(r + (uint32_t)i) & OTG_UAC_MIC_RING_MASK];
      const int16_t out = scale_sample(raw, gain_q10);
      dst[i * 2u] = (uint8_t)((uint16_t)out & 0xFFu);
      dst[i * 2u + 1u] = (uint8_t)(((uint16_t)out >> 8) & 0xFFu);
    }
    if (copy < sample_count) {
      memset(dst + copy * sizeof(int16_t), 0,
             (sample_count - copy) * sizeof(int16_t));
    }
  }

  atomic_store_u32(&mic->read_idx, r + (uint32_t)copy);
  __atomic_fetch_add(&mic->pulled_frames, 1u, __ATOMIC_RELAXED);
  return out_len;
}

size_t otg_uac_mic_available(const otg_uac_mic_t* mic) {
  if (mic == NULL) return 0u;
  const uint32_t w = atomic_load_u32(&mic->write_idx);
  const uint32_t r = atomic_load_u32(&mic->read_idx);
  return (size_t)(w - r);
}

size_t otg_uac_mic_async_frame_samples(const otg_uac_mic_t* mic,
                                       size_t nominal_samples,
                                       size_t min_samples, size_t max_samples) {
  if (min_samples > nominal_samples) min_samples = nominal_samples;
  if (max_samples < nominal_samples) max_samples = nominal_samples;
  if (mic == NULL) return nominal_samples;

  const size_t avail = otg_uac_mic_available(mic);
  if (avail > OTG_UAC_MIC_HIGH_WATERMARK) return max_samples;
  if (avail < OTG_UAC_MIC_LOW_WATERMARK) return min_samples;
  return nominal_samples;
}

size_t otg_uac_mic_pull_async_frame(otg_uac_mic_t* mic, void* out_bytes,
                                    size_t nominal_samples, size_t min_samples,
                                    size_t max_samples) {
  const size_t count = otg_uac_mic_async_frame_samples(
      mic, nominal_samples, min_samples, max_samples);
  return otg_uac_mic_pull_frame(mic, out_bytes, count);
}

otg_uac_mic_stats_t otg_uac_mic_stats(const otg_uac_mic_t* mic) {
  otg_uac_mic_stats_t stats;
  memset(&stats, 0, sizeof(stats));
  if (mic == NULL) return stats;
  stats.pushed_samples = atomic_load_u32(&mic->pushed_samples);
  stats.dropped_overrun_samples =
      atomic_load_u32(&mic->dropped_overrun_samples);
  stats.pulled_frames = atomic_load_u32(&mic->pulled_frames);
  stats.underrun_frames = atomic_load_u32(&mic->underrun_frames);
  return stats;
}
