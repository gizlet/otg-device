#include "app_config.h"
#include "server/audio_server.h"
#include "server/server_core.h"

#include "otg_jieli_amic.h"

#include <stdint.h>
#include <string.h>

/* 16 kHz mono S16LE: 160 samples = 320 bytes per 10 ms ADC frame. */
#define OTG_JIELI_AMIC_SAMPLE_RATE 16000u
#define OTG_JIELI_AMIC_FRAME_BYTES 320u
#define OTG_JIELI_AMIC_BUF_BYTES 4096u

static otg_uac_mic_t* s_mic;
static struct server* s_enc_server;
static uint32_t s_desired_active;
static uint32_t s_running;
static uintptr_t s_generation;
static uint32_t s_retry_cooldown;

static int amic_vfs_write(void* file, void* data, u32 len) {
  uintptr_t active_gen = __atomic_load_n(&s_generation, __ATOMIC_ACQUIRE);
  if ((uintptr_t)file != active_gen || data == NULL || len < 2u) {
    return (int)len;
  }
  otg_uac_mic_t* mic = __atomic_load_n(&s_mic, __ATOMIC_ACQUIRE);
  if (mic != NULL && __atomic_load_n(&s_running, __ATOMIC_ACQUIRE) != 0u) {
    (void)otg_uac_mic_push_pcm(mic, data, (size_t)len);
  }
  return (int)len;
}

static int amic_vfs_close(void* file) {
  (void)file;
  return 0;
}

static int amic_vfs_len(void* file) {
  (void)file;
  return 0;
}

static const struct audio_vfs_ops s_amic_vfs_ops = {
    .fwrite = amic_vfs_write,
    .fclose = amic_vfs_close,
    .flen = amic_vfs_len,
};

h2_pal_result_t otg_jieli_amic_init(otg_uac_mic_t* mic) {
  if (mic == NULL) return H2_PAL_ERR_INVALID_ARG;
  __atomic_store_n(&s_mic, mic, __ATOMIC_RELEASE);
  __atomic_store_n(&s_desired_active, 0u, __ATOMIC_RELEASE);
  __atomic_store_n(&s_running, 0u, __ATOMIC_RELEASE);
  return H2_PAL_OK;
}

void otg_jieli_amic_request_streaming(bool active) {
  __atomic_store_n(&s_desired_active, active ? 1u : 0u, __ATOMIC_RELEASE);
}

static bool amic_start_locked(void) {
  otg_uac_mic_t* mic = __atomic_load_n(&s_mic, __ATOMIC_ACQUIRE);
  if (mic == NULL) return false;

  uintptr_t next_gen = __atomic_load_n(&s_generation, __ATOMIC_RELAXED) + 1u;
  if (next_gen == 0u) next_gen = 1u;
  __atomic_store_n(&s_generation, next_gen, __ATOMIC_RELEASE);

  struct server* srv = server_open("audio_server", "enc");
  if (srv == NULL) return false;

  union audio_req req;
  memset(&req, 0, sizeof(req));
  req.enc.cmd = AUDIO_ENC_OPEN;
  req.enc.channel = 1u;
  req.enc.channel_bit_map = 0u;
  req.enc.volume = CONFIG_AUDIO_ADC_GAIN;
  req.enc.output_buf_len = OTG_JIELI_AMIC_BUF_BYTES;
  req.enc.sample_rate = OTG_JIELI_AMIC_SAMPLE_RATE;
  req.enc.format = "pcm";
  req.enc.frame_size = OTG_JIELI_AMIC_FRAME_BYTES;
  req.enc.sample_source = "mic";
  req.enc.vfs_ops = &s_amic_vfs_ops;
  req.enc.file = (FILE*)next_gen;

  if (server_request(srv, AUDIO_REQ_ENC, &req) != 0) {
    server_close(srv);
    return false;
  }

  s_enc_server = srv;
  __atomic_store_n(&s_running, 1u, __ATOMIC_RELEASE);
  return true;
}

static void amic_stop_locked(void) {
  __atomic_store_n(&s_running, 0u, __ATOMIC_RELEASE);
  uintptr_t next_gen = __atomic_load_n(&s_generation, __ATOMIC_RELAXED) + 1u;
  if (next_gen == 0u) next_gen = 1u;
  __atomic_store_n(&s_generation, next_gen, __ATOMIC_RELEASE);

  if (s_enc_server != NULL) {
    union audio_req req;
    memset(&req, 0, sizeof(req));
    req.enc.cmd = AUDIO_ENC_CLOSE;
    (void)server_request(s_enc_server, AUDIO_REQ_ENC, &req);
    server_close(s_enc_server);
    s_enc_server = NULL;
  }
}

void otg_jieli_amic_poll(void) {
  uint32_t want = __atomic_load_n(&s_desired_active, __ATOMIC_ACQUIRE);
  uint32_t cur = __atomic_load_n(&s_running, __ATOMIC_ACQUIRE);
  if (want != 0u && cur == 0u) {
    if (s_retry_cooldown > 0u) {
      s_retry_cooldown--;
      return;
    }
    if (!amic_start_locked()) {
      s_retry_cooldown = 50u;
    }
  } else if (want == 0u) {
    s_retry_cooldown = 0u;
    if (cur != 0u) {
      amic_stop_locked();
    }
  }
}
