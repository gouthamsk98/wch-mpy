#pragma once
#include "py/mpconfig.h"
#include "shared/runtime/interrupt_char.h" // for mp_hal_set_interrupt_char, used by shared/runtime/pyexec.c

// Real implementations live in mphalport.c, driven by the SysTick ISR.
void systick_init(void);
mp_uint_t mp_hal_ticks_ms(void);
mp_uint_t mp_hal_ticks_us(void);
void mp_hal_delay_ms(mp_uint_t ms);

// This core has no free-running cycle counter wired up (SysTick is the only
// timer we drive), so alias ticks_cpu to ticks_us rather than pulling in a
// second timer peripheral just to satisfy time.ticks_cpu(). Same tradeoff
// samd's mphalport.h makes for MCU_SAMD21 (no DWT cycle counter there either).
#define mp_hal_ticks_cpu mp_hal_ticks_us

static inline void mp_hal_delay_us(mp_uint_t us) {
    // DelayUs() in CH59x_common.h is a macro (#define DelayUs(x) mDelayuS(x)),
    // not visible here since mphalport.h is parsed before CH59x_common.h is
    // included (both main.c and mphalport.c include py/mphal.h first). Call
    // the real underlying symbol directly instead.
    extern void mDelayuS(uint16_t t); // wch SDK
    // mDelayuS takes a uint16_t tick count (max 65535); chunk larger requests
    // so callers passing e.g. time.sleep_us(200000) don't silently truncate.
    while (us > 60000) {
        mDelayuS(60000);
        us -= 60000;
    }
    mDelayuS((uint16_t)us);
}
