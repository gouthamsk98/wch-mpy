#pragma once
#include "py/mpconfig.h"
#include "shared/runtime/interrupt_char.h" // for mp_hal_set_interrupt_char, used by shared/runtime/pyexec.c

static inline mp_uint_t mp_hal_ticks_ms(void) {
    return 0; // no time module in phase 0
}
static inline void mp_hal_delay_us(mp_uint_t us) {
    extern void DelayUs(uint16_t t); // wch SDK
    DelayUs(us);
}
