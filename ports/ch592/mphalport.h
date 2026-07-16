#pragma once
#include "py/mpconfig.h"
#include "shared/runtime/interrupt_char.h" // for mp_hal_set_interrupt_char, used by shared/runtime/pyexec.c

static inline mp_uint_t mp_hal_ticks_ms(void) {
    return 0; // no time module in phase 0
}
static inline void mp_hal_delay_us(mp_uint_t us) {
    // DelayUs() in CH59x_common.h is a macro (#define DelayUs(x) mDelayuS(x)),
    // not visible here since mphalport.h is parsed before CH59x_common.h is
    // included (both main.c and mphalport.c include py/mphal.h first). Call
    // the real underlying symbol directly instead.
    extern void mDelayuS(uint16_t t); // wch SDK
    mDelayuS(us);
}
