// MICROPY_PY_TIME_INCLUDEFILE for ports/ch592.
//
// This board has no RTC, only the free-running SysTick millisecond counter
// (mphalport.c). extmod/modtime.c only asks the includefile for helpers
// guarded by MICROPY_PY_TIME_GMTIME_LOCALTIME_MKTIME and
// MICROPY_PY_TIME_TIME_TIME_NS; both are left at their upstream default of 0
// in mpconfigport.h (no wall-clock source to back gmtime/localtime/mktime or
// time/time_ns), so those blocks compile out and this file needs to supply
// nothing. This mirrors ports/nrf and ports/cc3200, which likewise leave
// both macros at 0 — nrf doesn't even define MICROPY_PY_TIME_INCLUDEFILE.
//
// time.ticks_ms/us/diff/add and time.sleep*() need no help from here: they
// call mp_hal_ticks_ms/us and mp_hal_delay_ms/us directly, which are real
// implementations in mphalport.c/.h. time.ticks_cpu() is satisfied by
// aliasing mp_hal_ticks_cpu to mp_hal_ticks_us in mphalport.h (no separate
// cycle counter on this core).
