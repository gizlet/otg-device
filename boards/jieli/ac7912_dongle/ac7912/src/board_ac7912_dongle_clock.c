#include "app_config.h"
#include "asm/clock.h"
#include "asm/irq.h"
#include "core/h2_pal_errors.h"
#include "system/includes.h"
#include "system/spinlock.h"

#include <stdint.h>

#ifdef H2_JIELI_CLOCK_TIMER5

/* TIMER5 exclusively backs the GizOS PAL 64-bit monotonic microsecond clock,
 * using the 24 MHz oscillator divided by 8192 (341.33 us resolution, ~22.37 s
 * wrap interval). */
#if (TCFG_LOWPOWER_LOWPOWER_SEL & (SYS_SLEEP_EN | RF_FORCE_SYS_SLEEP_EN)) || \
    TCFG_LOWPOWER_BTOSC_DISABLE
#error "TIMER5 monotonic clock requires the oscillator to remain running"
#endif

#define OTG_AC7912_CLOCK_DIVIDER 8192u
#define OTG_AC7912_CLOCK_PERIOD 65535u
#define OTG_AC7912_CLOCK_CYCLE_TICKS (OTG_AC7912_CLOCK_PERIOD + 1u)

static DEFINE_SPINLOCK(clock_lock);
static uint64_t completed_ticks;
static uint32_t oscillator_hz;

static inline uint64_t ticks_to_us(uint64_t ticks, uint32_t hz) {
  const uint64_t scale = (uint64_t)OTG_AC7912_CLOCK_DIVIDER * 1000000u;
  return (ticks / hz) * scale + ((ticks % hz) * scale) / hz;
}

static ___interrupt SEC_USED(.volatile_ram_code) void clock_overflow(void) {
  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&clock_lock);
  __asm__ volatile("" ::: "memory");
  if (JL_TIMER5->CON & BIT(15)) {
    completed_ticks += OTG_AC7912_CLOCK_CYCLE_TICKS;
    JL_TIMER5->CON |= BIT(14);
  }
  __asm__ volatile("" ::: "memory");
  spin_release(&clock_lock);
  local_irq_restore(flags);
}

/* Strong definition overriding the weak hook in GizOS WL82 h2_pal_core. */
int h2_jieli_ac791n_devkit_clock_read_us(uint64_t* out_us) {
  if (out_us == NULL) return H2_PAL_ERR_INVALID_ARG;
  unsigned flags;
  local_irq_save(flags);
  spin_acquire(&clock_lock);
  __asm__ volatile("" ::: "memory");
  if (oscillator_hz == 0u) {
    const int hz = clk_get("osc");
    if (hz < 12000000 || hz > 48000000 || (JL_TIMER5->CON & 3u)) {
      __asm__ volatile("" ::: "memory");
      spin_release(&clock_lock);
      local_irq_restore(flags);
      return H2_PAL_ERR_UNAVAILABLE;
    }
    JL_TIMER5->CON = BIT(14);
    JL_TIMER5->CNT = 0;
    JL_TIMER5->PRD = OTG_AC7912_CLOCK_PERIOD;
    request_irq(IRQ_TIMER5_IDX, 1, clock_overflow, 0);
    oscillator_hz = (uint32_t)hz;
    /* Prescaler /8192 -> CON[7:4] = 14, OSC input -> BIT(3), enable -> BIT(0). */
    JL_TIMER5->CON = (14u << 4) | BIT(3) | BIT(0);
  }
  const unsigned pending_before = JL_TIMER5->CON & BIT(15);
  uint32_t counter = JL_TIMER5->CNT;
  const unsigned pending_after = JL_TIMER5->CON & BIT(15);
  if (pending_before != pending_after) counter = JL_TIMER5->CNT;
  const uint64_t ticks =
      completed_ticks + counter +
      (pending_after != 0u ? OTG_AC7912_CLOCK_CYCLE_TICKS : 0u);
  const uint32_t hz = oscillator_hz;
  __asm__ volatile("" ::: "memory");
  spin_release(&clock_lock);
  local_irq_restore(flags);
  *out_us = ticks_to_us(ticks, hz);
  return H2_PAL_OK;
}

#endif
