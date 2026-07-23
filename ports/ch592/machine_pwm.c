// MICROPY_PY_MACHINE_PWM_INCLUDEFILE for ports/ch592.
//
// Task 5 of the CH592 MicroPython Phase 1 plan. This file is #include'd
// directly into extmod/machine_pwm.c (never compiled standalone -- same
// mechanism as ports/ch592/modtime.c / modmachine.c / machine_uart.c), after
// forward declarations of the mp_machine_pwm_* protocol functions
// (extmod/machine_pwm.c:34-47).
//
// Hardware: the PWMX block (CH59x_pwm.h / CH592SFR.h R8_PWM_* registers,
// 0x40005000) drives 8 fixed channels CH_PWM4..CH_PWM11, each hard-wired to
// one GPIO pin (see pins.c's pwm_ch column and its deviation note re.
// CH_PWM10/11). All 8 channels share ONE clock divider (R8_PWM_CLOCK_DIV)
// and ONE cycle-length config (R8_PWM_CONFIG bits, PWMX_CycleCfg) -- i.e.
// one hardware frequency for the whole block -- but each channel has its
// own independent 8-bit duty register (R8_PWMx_DATA) and its own output
// enable bit (R8_PWM_OUT_EN). This is the "block-global frequency" the
// task-5 brief's pwm_active_mask/pwm_block_freq bookkeeping exists for.
//
// Worked example read for the real init sequence: resources/Poki/sdk/api/
// ch_pwm.c's pwm_create()/pwm_set_duty()/pwm_delete() (READ-ONLY reference).
//
// Evidence trail for the freq/duty math is in task-5b-report.md.

#include "py/mphal.h"
#include "CH59x_common.h"
#include "pins.h"

// --- Cycle length: PWMX_Cycle_255, not ch_pwm.c's PWMX_Cycle_256 ---------
//
// PWMX_CycleTypeDef (CH59x_pwm.h) documents PWMX_Cycle_256 as a 256-tick
// period and PWMX_Cycle_255 as a 255-tick period (PWMX_CycleCfg()'s
// switch-case in CH59x_pwm.c just picks different R8_PWM_CONFIG bit
// patterns for each -- confirmed by reading the generated code, not just
// the header comment). ch_pwm.c's pwm_create() (the worked example) uses
// PWMX_Cycle_256 for its one hard-coded 5 kHz/8-bit case, but that leaves
// an off-by-one gap at the top of the range: R8_PWMx_DATA (the duty
// register PWMX_ACTOUT() programs) is a full 8-bit register (0-255), and
// with a 256-tick period the counter only ever reaches 0-255 too, so a
// duty register value of 255 (the max representable in 8 bits) is active
// for 255 of 256 ticks -- 99.6%, not a true 100%/"fully on". With a
// 255-tick period instead, a duty value of 255 is >= the full tick count
// every cycle -> genuinely always-on, and a duty value of 0 is genuinely
// always-off. This is exactly the task-5 brief's explicit guidance
// ("cycle 255 for 8-bit duty resolution") and is a deliberate deviation
// from ch_pwm.c's literal PWMX_Cycle_256 choice -- see task-5b-report.md's
// "duty rounding at endpoints" section for the worked-through math.
#define PWM_CYCLE (255)

// Achievable frequency range for a fixed 255-tick cycle: freq = FREQ_SYS /
// (d * PWM_CYCLE) with d (R8_PWM_CLOCK_DIV) an 8-bit register, d in
// [1, 255] (d=0 is undocumented in CH59x_pwm.h/CH592SFR.h -- no source in
// this tree says what it does, so it's avoided entirely; see
// task-5b-report.md). FREQ_SYS is 60 MHz, fixed by SetSysClock() in main.c
// (CH59x_common.h; ports/ch592/modmachine.c's machine.freq() is read-only
// for the same reason). Both bounds are plain integer constants (no static
// storage) used both to bounds-check requests and to report the achievable
// range in the ValueError message.
#define PWM_FREQ_MAX (FREQ_SYS / PWM_CYCLE)          // d=1   -> 235294 Hz
#define PWM_FREQ_MIN (FREQ_SYS / (255 * PWM_CYCLE))  // d=255 ->    922 Hz -- also the
                                                       // 8-bit/16-bit mode cutover: freq
                                                       // >= PWM_FREQ_MIN uses the existing
                                                       // Cycle_255 8-bit path above, freq <
                                                       // PWM_FREQ_MIN uses the 16-bit path
                                                       // added by task 2 below.
#define PWM_FREQ_DEFAULT (1000)                       // brief: PWM(pin, freq=1000, duty_u16=0)

// --- Task 2: 16-bit mode (servo frequencies) ------------------------------
//
// PWMX_16bit_CycleCfg(uint16_t)/PWMX_16bit_ACTOUT() (CH59x_pwm.h) give the
// block a 16-bit period register (R32_PWM_REG_CYCLE) instead of the fixed
// 255-tick 8-bit one, reached with the same R8_PWM_CLOCK_DIV divider used
// above -- freq = FREQ_SYS / (div * cycle) with div in [1,255] (same
// register as the 8-bit path) and cycle in [1,65535] now a *runtime* value
// instead of the compile-time constant PWM_CYCLE. This is what makes 4 Hz
// (a 250 ms period -- hobby-servo range) reachable: PWM_CYCLE=255 can't get
// below 922 Hz (PWM_FREQ_MIN above) no matter what div is chosen.
//
// PWM_FREQ_MIN_16BIT (4 Hz): the smallest freq where a valid (div, cycle)
// pair exists without clamping. Requesting freq=3 forces div to clamp at
// 255 (its 8-bit register ceiling) and cycle to clamp at 65535 (its 16-bit
// register ceiling), giving an achieved freq of FREQ_SYS/(255*65535) =
// 60000000/16711425 = 3.59 Hz -- a >19% error off the request. freq=4 needs
// div=229 (see pwm_program_freq's worked comment), well under the div
// ceiling, so it lands within normal rounding error. ceil(FREQ_SYS /
// (255*65535)) = ceil(3.5904) = 4 is the exact boundary; hardcoded rather
// than computed since it's an integer-division-based ceiling of two other
// macros and GCC won't fold that into a single preprocessor constant
// cleanly without a helper macro that would cost more flash than it saves.
#define PWM_FREQ_MIN_16BIT (4)
#define PWM_16BIT_CYCLE_MAX (65535)

// --- DEVIATION from task-2-brief.md: CH_PWM10/CH_PWM11 have no 16-bit mode
//
// CH59x_pwm.c's PWMX_16bit_ACTOUT() loops `for (i = 0; i < 6; i++)` over
// the channel bitmask -- it only ever touches CH_PWM4..CH_PWM9 (bits 0-5).
// CH_PWM10/CH_PWM11 (bits 6-7, pins.c: PB14/PB23) have no R16_PWMx_DATA
// register at all (CH59x_pwm.h only declares R16_PWM4_DATA/R16_PWM8_DATA
// base pointers, indexed 0-3 and 0-1 respectively -- 6 words, not 8), so a
// 16-bit ACTOUT call for those channels would still set their
// R8_PWM_OUT_EN bit (unconditional in the SDK function) while writing no
// duty register at all, driving a stale/undefined pulse width. The
// resources/project/sdk/api/ch_pwm.c reference (read-only) confirms this
// independently: its own pwm16_channel_map[] maps GPIO_Pin_14/23 to
// CH_PWM_NC, i.e. the SDK's own higher-level wrapper never offers 16-bit
// mode on those two pins either. The brief didn't call this out, but the
// task preamble says SDK/header behavior wins over brief text -- so
// mp_machine_pwm_freq_set() below rejects 16-bit-range freq requests on
// these two channels with a clear ValueError instead of silently producing
// a broken servo signal.
#define PWM_16BIT_CH_MASK (CH_PWM4 | CH_PWM5 | CH_PWM6 | CH_PWM7 | CH_PWM8 | CH_PWM9)

// --- TMR0-3-based PWM (Motor1: A9/A11; also A10/B22) ----------------------
//
// The CH592's TMR0-3 peripheral is a SEPARATE hardware block from PWMX
// above -- 4 independent single-channel PWM generators (CH59x_timer.h),
// each with its own 26-bit period register (R32_TMRn_CNT_END, direct 60 MHz
// clock ticks, NO divider stage unlike PWMX's two-stage div+cycle math) and
// its own 26-bit duty register (R32_TMRn_FIFO). Because each channel is
// independent (not block-shared like PWMX's one clock for all 8 channels),
// changing one TMR channel's frequency never affects another -- so unlike
// PWMX, no static side-table (pwm_ch_duty_u16[]-style) is needed for TMR:
// each TMR-backed machine_pwm_obj_t just stores its own cycle/freq/duty on
// itself (see the struct below), a heap cost (paid from the GC pool this
// port already reserves), not a static-RAM one.
//
// freq = FREQ_SYS / cycle. TMR_CYCLE_MAX (67108863 = 2^26-1) is the
// register's hard ceiling. TMR_CYCLE_MIN (256) is a CHOSEN resolution
// floor (not a register limit) -- below 256 ticks, a 0-65535 duty_u16
// request can't be represented with more than a handful of distinct duty
// levels, the same resolution philosophy PWMX's 8-bit path already uses.
// This gives TMR_FREQ_MAX = 60000000/256 = 234375 Hz exactly (256*234375
// = 60000000, no rounding). TMR_FREQ_MIN = 1 Hz: at freq=1, cycle =
// round(60000000/1) = 60000000, which fits under TMR_CYCLE_MAX (67108863)
// with no clamping, so freq=1 is exactly achievable, not merely the
// nearest approximation -- there is no need for a sub-1Hz floor since freq
// is an integer Hz value (matches PWMX's own integer-Hz API).
//
// The real Poki reference (resources/project/sdk/api/ch_pwm.c
// timer_ledc_enable()/timer_servo_enable()) hardcodes fixed cycle values
// per use-case (600 kHz for "motor" mode, 50 Hz for "servo" mode) rather
// than accepting a caller-supplied frequency at all -- this port
// generalizes beyond that fixed recipe using the register's full range,
// same precedent as PWMX generalizing beyond ch_pwm.c's single hardcoded
// 5 kHz 8-bit case (see PWM_CYCLE's comment above).
#define TMR_CYCLE_MAX (67108863u)   // 2^26 - 1, R32_TMRn_CNT_END's register width
#define TMR_CYCLE_MIN (256u)        // chosen duty-resolution floor, not a register limit
#define TMR_FREQ_MAX (FREQ_SYS / TMR_CYCLE_MIN)  // 234375 Hz, exact
#define TMR_FREQ_MIN (1u)                         // exact at cycle=60000000, no clamping

/******************************************************************************/
// MicroPython bindings for machine.PWM

typedef struct _machine_pwm_obj_t {
    mp_obj_base_t base;
    const machine_pin_obj_t *pin;
    uint8_t ch;         // CH_PWMx bitmask (single bit, CH59x_pwm.h), matches pins.c's pwm_ch column.
                        // PIN_NO_PWM (0xFF) for a TMR-backed instance -- never read in that case.
    uint8_t tmr_ch;     // 0-3 = TMR0-TMR3, matches pins.c's tmr_ch column. PIN_NO_TMR (0xFF) for a
                        // PWMX-backed instance -- never read in that case. Exactly one of
                        // (ch != PIN_NO_PWM) / (tmr_ch != PIN_NO_TMR) is true per instance, since
                        // pins.c never sets both pwm_ch and tmr_ch on the same table row.
    bool tmr_duty_set;  // TMR path only: has duty_u16()/duty_ns() ever been applied to THIS
                        // object? Mirrors pwm_active_mask's per-channel role in the PWMX path
                        // (used by mp_machine_pwm_init_helper to decide whether an omitted
                        // duty= on a bare .init(freq=...) call should default to 0 or leave the
                        // existing duty alone) -- scoped per-object here rather than per-channel
                        // bitmask, since TMR channels need no cross-object relatch (see above).
    uint32_t tmr_freq;  // TMR path only: last successfully programmed frequency (Hz). Cached
                        // rather than recomputed from tmr_cycle on readback, to avoid a second
                        // rounding step diverging from what was actually requested.
    uint32_t tmr_cycle; // TMR path only: last-programmed TMRn_CNT_END register value (the
                        // channel's own period in clock ticks) -- duty scaling targets this.
    uint16_t duty_u16;  // last programmed duty (0-65535), both paths; cached for _get_u16/_get_ns readback
} machine_pwm_obj_t;

// --- Block-global state (brief-mandated, <=16 B) ------------------------
//
// Deliberately plain `static` (NOT const, NOT a ROM table) -- the
// -msmall-data-limit=8 .srodata-into-RAM footgun documented in pins.h/
// machine_uart.c only bites *const* objects that the linker would
// otherwise place in flash; this is genuinely mutable runtime state that
// belongs in RAM regardless, so no macro-ization is needed here.
//
// pwm_block_freq: the frequency (Hz) currently programmed into
// R8_PWM_CLOCK_DIV/PWMX_CycleCfg for the whole PWMX block, or 0 if no
// channel is active. pwm_active_mask: OR of the CH_PWMx bits of every
// channel currently enabled (R8_PWM_OUT_EN's own bit layout, so it can
// double as a direct mirror for bookkeeping).
static uint32_t pwm_block_freq;
static uint8_t pwm_active_mask;

// Task 2 additions (4 B measured after compiler alignment/packing -- 1 B
// bool + 1 B pad + 2 B uint16_t -- well under the original 8 B static
// budget):
// pwm_block_16bit: which cycle-length mode (PWMX_CycleCfg's fixed 255-tick
// 8-bit mode, or PWMX_16bit_CycleCfg's runtime-length 16-bit mode) is
// currently programmed into the shared R8_PWM_CONFIG mode bits.
// pwm_block_cycle: the *actual* tick count of one PWM period in whichever
// mode is active -- always PWM_CYCLE (255) in 8-bit mode, or the last
// value passed to PWMX_16bit_CycleCfg() in 16-bit mode. duty scaling
// (pwm_duty_u16_to_hw) targets this instead of the compile-time PWM_CYCLE
// so both modes share one duty code path.
static bool pwm_block_16bit;
static uint16_t pwm_block_cycle;

// Fix-round-1 addition (16 B, explicitly authorized by code review since
// correctness requires it -- see pwm_relatch_duties() below for why a
// per-channel duty_u16 table, not just self->duty_u16 on the calling
// channel's object, is unavoidable here): last-applied duty_u16 for each
// of the 8 possible PWMX channels, indexed by pwm_ch_index(ch) (0=CH_PWM4
// .. 7=CH_PWM11). machine_pwm_obj_t already stores duty_u16 per-object,
// but the block-global freq-change path (mp_machine_pwm_freq_set) has no
// way to reach *other* channels' Python objects to re-read theirs -- this
// port keeps no registry of live PWM objects (unlike, say, machine_uart.c's
// GC-root table, which exists for a different reason: surviving Ctrl-D,
// not cross-object lookup) -- so a small plain-value side table is the
// cheapest correct fix, and (being plain uint16_t, not object pointers) it
// needs no GC-root wiring the way a live-object table would.
static uint16_t pwm_ch_duty_u16[8];

// self->ch (machine_pwm_obj_t.ch, pins.c's pwm_ch column) is always a
// single bit -- CH_PWM4=0x01 (idx 0) .. CH_PWM11=0x80 (idx 7) -- so
// __builtin_ctz gives the pwm_ch_duty_u16[] index directly. Never called
// with ch==0 (every caller passes an active channel's own bit or a bit
// drawn from pwm_active_mask, both always nonzero).
static inline uint8_t pwm_ch_index(uint8_t ch) {
    return (uint8_t)__builtin_ctz(ch);
}

// Program the shared divider + cycle length for `freq` Hz. Does NOT check
// the block-global sharing rule (callers do that first) or per-channel
// 16-bit capability (caller passes `ch` so this function can, right before
// committing to the 16-bit branch -- see PWM_16BIT_CH_MASK's deviation
// note above).
//
// freq >= PWM_FREQ_MIN (922): unchanged 8-bit path -- round
// R8_PWM_CLOCK_DIV to the nearest divider for a fixed 255-tick period.
//
// freq < PWM_FREQ_MIN: 16-bit path. div is chosen as the *smallest*
// divider (ceiling, not nearest-round) for which a 65535-tick period still
// reaches down to `freq` -- ceil(FREQ_SYS / (freq * 65535)) -- because a
// smaller div leaves more of the 16-bit cycle register's range to express
// the target period exactly (a larger div would round more coarsely once
// cycle is recomputed from it below). cycle is then the exact period
// length for that div, floored and clamped to the 16-bit register's
// [1, 65535] range. Worked boundary example (freq=4 Hz): div =
// ceil(60000000 / (4*65535)) = ceil(228.87) = 229; cycle =
// 60000000/(4*229) = floor(65502.18) = 65502 -- both in range, no
// clamping needed, achieved freq = 60000000/(229*65502) = 4.00001 Hz.
//
// freq=50 is special-cased to the SDK reference recipe's exact numbers
// (resources/project/sdk/api/ch_pwm.c:pwm_servo_enable, div=20,
// cycle=60000) instead of the general formula's div=19/cycle=63157 pair --
// both are valid, equally-accurate divider choices for 50 Hz (60000000/
// (19*63157)=49.997 vs 60000000/(20*60000)=50.000 exactly), but matching
// the SDK's own canonical servo numbers removes any doubt when this is
// checked against a datasheet or another vendor example.
static void pwm_program_freq(mp_int_t freq, uint8_t ch) {
    if (freq < PWM_FREQ_MIN_16BIT || freq > PWM_FREQ_MAX) {
        mp_raise_msg_varg(&mp_type_ValueError,
            MP_ERROR_TEXT("PWM freq out of range (%u-%u Hz)"),
            (unsigned)PWM_FREQ_MIN_16BIT, (unsigned)PWM_FREQ_MAX);
    }
    if (freq >= PWM_FREQ_MIN) {
        // freq is bounds-checked against PWM_FREQ_MAX above before this
        // multiply, so denom (<= FREQ_SYS) can't overflow a uint32_t.
        uint32_t denom = (uint32_t)freq * PWM_CYCLE;
        uint32_t d = (FREQ_SYS + denom / 2) / denom; // round to nearest divider
        if (d < 1) {
            d = 1;
        }
        if (d > 255) {
            d = 255; // unreachable given the PWM_FREQ_MIN floor above; kept as a hard clamp
        }
        PWMX_CLKCfg((uint8_t)d);
        PWMX_CycleCfg(PWMX_Cycle_255);
        pwm_block_16bit = false;
        pwm_block_cycle = PWM_CYCLE;
    } else {
        if ((ch & ~PWM_16BIT_CH_MASK) != 0) {
            mp_raise_ValueError(MP_ERROR_TEXT("PWM 16-bit mode (freq<922Hz) not supported on this pin"));
        }
        uint32_t d, cycle;
        if (freq == 50) {
            d = 20;
            cycle = 60000; // SDK canonical servo numbers -- see comment above
        } else {
            uint32_t denom16 = (uint32_t)freq * 65535u;
            d = (FREQ_SYS + denom16 - 1) / denom16; // ceil
            if (d < 1) {
                d = 1;
            }
            if (d > 255) {
                d = 255;
            }
            cycle = FREQ_SYS / ((uint32_t)freq * d); // floor
            if (cycle < 1) {
                cycle = 1;
            }
            if (cycle > PWM_16BIT_CYCLE_MAX) {
                cycle = PWM_16BIT_CYCLE_MAX;
            }
        }
        PWMX_CLKCfg((uint8_t)d);
        PWMX_16bit_CycleCfg((uint16_t)cycle);
        pwm_block_16bit = true;
        pwm_block_cycle = (uint16_t)cycle;
    }
    pwm_block_freq = (uint32_t)freq;
}

// duty_u16 (0-65535) -> hardware duty register (0-pwm_block_cycle), rounded
// to nearest, targeting whichever cycle length the active mode programmed
// (255 fixed in 8-bit mode, up to 65535 runtime in 16-bit mode). 0 -> 0
// (register min, genuinely fully off) and 65535 -> pwm_block_cycle
// (register max, genuinely fully on) fall out of the rounding formula
// exactly for *any* cycle length, with no separate endpoint special-casing
// needed: duty_u16 * cycle is an exact multiple of 65535 when
// duty_u16=65535 (factors out to cycle exactly), so the + 32767 rounding
// term never pushes the floor past it; duty_u16=0 trivially gives 0.
static uint16_t pwm_duty_u16_to_hw(mp_int_t duty_u16) {
    if (duty_u16 < 0) {
        duty_u16 = 0;
    } else if (duty_u16 > 65535) {
        duty_u16 = 65535;
    }
    uint32_t cycle = pwm_block_16bit ? pwm_block_cycle : PWM_CYCLE;
    return (uint16_t)(((uint32_t)duty_u16 * cycle + 32767u) / 65535u);
}

static void pwm_apply_duty(machine_pwm_obj_t *self, uint16_t duty_u16) {
    uint16_t hw = pwm_duty_u16_to_hw(duty_u16);
    if (pwm_block_16bit) {
        PWMX_16bit_ACTOUT(self->ch, hw, High_Level, ENABLE);
    } else {
        PWMX_ACTOUT(self->ch, (uint8_t)hw, High_Level, ENABLE);
    }
    pwm_active_mask |= self->ch;
    pwm_ch_duty_u16[pwm_ch_index(self->ch)] = duty_u16;
    self->duty_u16 = duty_u16;
}

// Fix-round-1: re-latch every currently-active channel's raw hw duty
// register from its last-known duty_u16 (pwm_ch_duty_u16[]), targeting
// whichever cycle length pwm_program_freq() just programmed.
//
// Why this is needed: the PWMX block's cycle length is shared by all 8
// channels (this whole file's premise -- "one hardware frequency for the
// whole block"). pwm_duty_u16_to_hw() converts a logical duty_u16 into a
// raw tick count *at the cycle length active at the moment of the call* --
// so a channel's raw register keeps whatever tick count it was last
// written with even after a *different* channel's freq() call reprograms
// the shared cycle length underneath it. In 8-bit mode this was
// unobservable (cycle is always the fixed 255, so it never actually
// changes), which is exactly why the original task-2 patch missed it --
// but 16-bit mode's cycle is a runtime value that differs per frequency,
// so it broke silently there. Concrete repro traced in task-2-report.md's
// "Fix round 1" section: PWM(SERVO1, freq=50, duty_u16=32768) writes
// hw=30000 (cycle 60000); a later SERVO1.freq(60) reprograms cycle to
// 62500 with no relatch, leaving the stale hw=30000 sitting at 48% of the
// new period instead of 50%, while duty_u16() still (correctly, per its
// own contract) reports the unchanged logical value 32768 -- the drift is
// entirely in the raw register, invisible to Python-level state.
//
// Called unconditionally after every successful pwm_program_freq() call,
// not just when the cycle length actually changed -- the loop is at most
// 8 register writes gated by pwm_active_mask (usually 0-2 in practice),
// so unconditional is simpler and cannot be wrong, only occasionally
// redundant.
static void pwm_relatch_duties(void) {
    for (uint8_t idx = 0; idx < 8; idx++) {
        uint8_t bit = (uint8_t)(1u << idx);
        if ((pwm_active_mask & bit) == 0) {
            continue;
        }
        uint16_t hw = pwm_duty_u16_to_hw(pwm_ch_duty_u16[idx]);
        if (pwm_block_16bit) {
            PWMX_16bit_ACTOUT(bit, hw, High_Level, ENABLE);
        } else {
            PWMX_ACTOUT(bit, (uint8_t)hw, High_Level, ENABLE);
        }
    }
}

// Program TMR channel `tmr_ch`'s (0-3) period + duty registers and enable
// it, for `freq` Hz and a duty already known as `duty_u16` (0-65535).
// Raises ValueError if freq is out of TMR's achievable range. Writes the
// achieved cycle (R32_TMRn_CNT_END value) to *out_cycle so the caller can
// cache it on the instance for future duty-only updates.
//
// TMRn_PWMInit() resets the channel's control register (RB_TMR_ALL_CLEAR)
// before reconfiguring -- confirmed from CH59x_timer0.c's implementation --
// so this function re-runs the FULL init sequence (Init -> CycleCfg ->
// ActDataWidth -> PWMEnable -> Enable) every time frequency changes, the
// TMR-path equivalent of PWMX's pwm_relatch_duties() but scoped to just
// this one channel (no cross-channel relatch is needed -- see the
// TMR_CYCLE_MAX comment above for why).
static void tmr_program_freq(uint8_t tmr_ch, mp_int_t freq, uint16_t duty_u16, uint32_t *out_cycle) {
    if ((mp_uint_t)freq < TMR_FREQ_MIN || (mp_uint_t)freq > TMR_FREQ_MAX) {
        mp_raise_msg_varg(&mp_type_ValueError,
            MP_ERROR_TEXT("PWM freq out of range (%u-%u Hz)"),
            (unsigned)TMR_FREQ_MIN, (unsigned)TMR_FREQ_MAX);
    }
    // Round to nearest cycle length; freq is bounds-checked above so this
    // can't underflow, and FREQ_SYS/freq is always <= TMR_CYCLE_MAX at
    // freq >= TMR_FREQ_MIN (see the constants' comment for the freq=1
    // boundary proof), so the clamps below are unreachable safety nets,
    // not load-bearing -- kept anyway, matching PWMX's own defensive style.
    uint32_t cycle = (FREQ_SYS + (uint32_t)freq / 2) / (uint32_t)freq;
    if (cycle < TMR_CYCLE_MIN) {
        cycle = TMR_CYCLE_MIN;
    }
    if (cycle > TMR_CYCLE_MAX) {
        cycle = TMR_CYCLE_MAX;
    }
    uint32_t hw_duty = (uint32_t)(((uint64_t)duty_u16 * cycle + 32767u) / 65535u);
    switch (tmr_ch) {
        case 0:
            TMR0_PWMInit(High_Level, PWM_Times_1);
            TMR0_PWMCycleCfg(cycle);
            TMR0_PWMActDataWidth(hw_duty);
            TMR0_PWMEnable();
            TMR0_Enable();
            break;
        case 1:
            TMR1_PWMInit(High_Level, PWM_Times_1);
            TMR1_PWMCycleCfg(cycle);
            TMR1_PWMActDataWidth(hw_duty);
            TMR1_PWMEnable();
            TMR1_Enable();
            break;
        case 2:
            TMR2_PWMInit(High_Level, PWM_Times_1);
            TMR2_PWMCycleCfg(cycle);
            TMR2_PWMActDataWidth(hw_duty);
            TMR2_PWMEnable();
            TMR2_Enable();
            break;
        default: // case 3 -- tmr_ch is always 0-3, sourced from pins.c's table
            TMR3_PWMInit(High_Level, PWM_Times_1);
            TMR3_PWMCycleCfg(cycle);
            TMR3_PWMActDataWidth(hw_duty);
            TMR3_PWMEnable();
            TMR3_Enable();
            break;
    }
    *out_cycle = cycle;
}

// Re-write TMR channel `tmr_ch`'s duty register only (no re-init), scaling
// `duty_u16` (0-65535) onto the already-programmed `cycle`.
static void tmr_apply_duty(uint8_t tmr_ch, uint32_t cycle, uint16_t duty_u16) {
    uint32_t hw = (uint32_t)(((uint64_t)duty_u16 * cycle + 32767u) / 65535u);
    switch (tmr_ch) {
        case 0: TMR0_PWMActDataWidth(hw); break;
        case 1: TMR1_PWMActDataWidth(hw); break;
        case 2: TMR2_PWMActDataWidth(hw); break;
        default: TMR3_PWMActDataWidth(hw); break; // case 3
    }
}

// Disable TMR channel `tmr_ch` (0-3): zero the duty register, then disable
// both the PWM-output and count-enable bits. Mirrors CH59x_timer0.c-style
// timer_deinit()'s sequence (ActDataWidth(0) -> PWMDisable -> Disable).
static void tmr_disable(uint8_t tmr_ch) {
    switch (tmr_ch) {
        case 0: TMR0_PWMActDataWidth(0); TMR0_PWMDisable(); TMR0_Disable(); break;
        case 1: TMR1_PWMActDataWidth(0); TMR1_PWMDisable(); TMR1_Disable(); break;
        case 2: TMR2_PWMActDataWidth(0); TMR2_PWMDisable(); TMR2_Disable(); break;
        default: TMR3_PWMActDataWidth(0); TMR3_PWMDisable(); TMR3_Disable(); break; // case 3
    }
}

// Shared duty-write dispatch used by both duty_u16() and duty_ns() below,
// so the TMR-vs-PWMX branch lives in exactly one place.
static void machine_pwm_set_duty_u16(machine_pwm_obj_t *self, uint16_t duty_u16) {
    if (self->tmr_ch != PIN_NO_TMR) {
        tmr_apply_duty(self->tmr_ch, self->tmr_cycle, duty_u16);
        self->duty_u16 = duty_u16;
        self->tmr_duty_set = true;
    } else {
        pwm_apply_duty(self, duty_u16); // existing PWMX path, unchanged -- already sets self->duty_u16
    }
}

static void mp_machine_pwm_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    machine_pwm_obj_t *self = MP_OBJ_TO_PTR(self_in);
    uint32_t freq = (self->tmr_ch != PIN_NO_TMR) ? self->tmr_freq : pwm_block_freq;
    mp_printf(print, "PWM(%q, freq=%u, duty_u16=%u)",
        self->pin->name, (unsigned)freq, self->duty_u16);
}

// PWM.freq(): shared-frequency enforcement lives here so both the
// constructor and PWM.freq()/PWM.init(freq=...) go through one path.
// self->ch is excluded from the "other channels" check so re-setting the
// only active channel's own frequency (or the very first channel's) never
// spuriously conflicts with itself.
static void mp_machine_pwm_freq_set(machine_pwm_obj_t *self, mp_int_t freq) {
    if (self->tmr_ch != PIN_NO_TMR) {
        uint32_t cycle;
        tmr_program_freq(self->tmr_ch, freq, self->duty_u16, &cycle);
        self->tmr_cycle = cycle;
        self->tmr_freq = (uint32_t)freq;
        return;
    }
    // Existing PWMX path, unchanged.
    if ((pwm_active_mask & ~self->ch) != 0 && (mp_uint_t)freq != pwm_block_freq) {
        mp_raise_ValueError(MP_ERROR_TEXT("PWM freq is shared; deinit other channels first"));
    }
    pwm_program_freq(freq, self->ch);
    pwm_relatch_duties();
}

static mp_obj_t mp_machine_pwm_freq_get(machine_pwm_obj_t *self) {
    uint32_t freq = (self->tmr_ch != PIN_NO_TMR) ? self->tmr_freq : pwm_block_freq;
    return MP_OBJ_NEW_SMALL_INT(freq);
}

static mp_obj_t mp_machine_pwm_duty_get_u16(machine_pwm_obj_t *self) {
    return MP_OBJ_NEW_SMALL_INT(self->duty_u16);
}

static void mp_machine_pwm_duty_set_u16(machine_pwm_obj_t *self, mp_int_t duty_u16) {
    machine_pwm_set_duty_u16(self, (uint16_t)(duty_u16 < 0 ? 0 : (duty_u16 > 65535 ? 65535 : duty_u16)));
}

// duty_ns: extmod/machine_pwm.c declares mp_machine_pwm_duty_get_ns/
// _duty_set_ns unconditionally (there is no MICROPY_PY_MACHINE_PWM_DUTY_NS
// guard in extmod/modmachine.h -- only the legacy 0-1023-style duty() has
// one, MICROPY_PY_MACHINE_PWM_DUTY, left undefined/disabled here). DEVIATION
// from task-5-brief.md, which said "duty_ns optional, disable it" -- the
// v1.28.0 extmod scaffolding actually read for this task has no such knob,
// so it must be implemented; see task-5b-report.md. Derived from the
// current shared block frequency (period_ns = 1e9 / pwm_block_freq); with
// freq in [4, 235294] Hz (task 2 extended the floor from 922 down to 4 for
// 16-bit/servo mode), period_ns ranges up to 250 ms (freq=4), still well
// inside 32 bits, so this stays in 64-bit intermediates only to avoid
// overflow in the multiply, never needing a bignum result object.
static mp_obj_t mp_machine_pwm_duty_get_ns(machine_pwm_obj_t *self) {
    uint32_t freq = (self->tmr_ch != PIN_NO_TMR) ? self->tmr_freq : pwm_block_freq;
    if (freq == 0) {
        return MP_OBJ_NEW_SMALL_INT(0);
    }
    uint64_t period_ns = 1000000000ull / freq;
    uint64_t ns = ((uint64_t)self->duty_u16 * period_ns) / 65535u;
    return mp_obj_new_int_from_uint((mp_uint_t)ns);
}

static void mp_machine_pwm_duty_set_ns(machine_pwm_obj_t *self, mp_int_t duty_ns) {
    uint32_t freq = (self->tmr_ch != PIN_NO_TMR) ? self->tmr_freq : pwm_block_freq;
    if (freq == 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("PWM freq not set"));
    }
    if (duty_ns < 0) {
        duty_ns = 0;
    }
    uint64_t period_ns = 1000000000ull / freq;
    uint64_t duty_u16 = ((uint64_t)duty_ns * 65535u + period_ns / 2) / period_ns;
    if (duty_u16 > 65535u) {
        duty_u16 = 65535u;
    }
    machine_pwm_set_duty_u16(self, (uint16_t)duty_u16);
}

// Called by the constructor and PWM.init(). freq: if given, goes through
// the shared-frequency check; if omitted, joins the block's existing
// frequency (if any channel is already active) or defaults to
// PWM_FREQ_DEFAULT (brief: "freq=1000") -- this always (re)programs the
// divider, which is a harmless no-op write when the value doesn't change.
// duty: duty_ns takes priority over duty_u16 if both given (matches
// extmod's Duty.NS/Duty.U16 ordering in ports that support both); if
// neither is given and the channel isn't already active, defaults to 0
// (brief: "duty_u16=0"); if the channel is already active, an omitted duty
// leaves it unchanged.
static void mp_machine_pwm_init_helper(machine_pwm_obj_t *self, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_freq, ARG_duty_u16, ARG_duty_ns };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_freq, MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_duty_u16, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_duty_ns, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    mp_int_t freq = args[ARG_freq].u_int;
    if (freq < 0) {
        if (self->tmr_ch == PIN_NO_TMR && pwm_block_freq != 0) {
            freq = (mp_int_t)pwm_block_freq; // join the existing PWMX block's frequency
        } else {
            freq = PWM_FREQ_DEFAULT; // TMR-backed (independent, nothing to join), or PWMX with
                                      // nothing active yet -- PWM_FREQ_DEFAULT (1000 Hz) is valid
                                      // in both TMR_FREQ_MIN..TMR_FREQ_MAX and the PWMX range.
        }
    }
    mp_machine_pwm_freq_set(self, freq);

    if (args[ARG_duty_ns].u_int >= 0) {
        mp_machine_pwm_duty_set_ns(self, args[ARG_duty_ns].u_int);
    } else if (args[ARG_duty_u16].u_int >= 0) {
        mp_machine_pwm_duty_set_u16(self, args[ARG_duty_u16].u_int);
    } else if (self->tmr_ch != PIN_NO_TMR) {
        if (!self->tmr_duty_set) {
            mp_machine_pwm_duty_set_u16(self, 0); // brief default, first time only
        }
    } else if ((pwm_active_mask & self->ch) == 0) {
        mp_machine_pwm_duty_set_u16(self, 0); // brief default
    }
}

// PWM(pin, freq=1000, duty_u16=0)
static mp_obj_t mp_machine_pwm_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, MP_OBJ_FUN_ARGS_MAX, true);

    const machine_pin_obj_t *pin = pin_find(args[0]);
    if (pin->pwm_ch == PIN_NO_PWM && pin->tmr_ch == PIN_NO_TMR) {
        mp_raise_ValueError(MP_ERROR_TEXT("Pin has no PWM capability"));
    }

    machine_pwm_obj_t *self = mp_obj_malloc(machine_pwm_obj_t, &machine_pwm_type);
    self->pin = pin;
    self->ch = pin->pwm_ch;     // PIN_NO_PWM (0xFF) if this pin is TMR-only -- never read then
    self->tmr_ch = pin->tmr_ch; // PIN_NO_TMR (0xFF) if this pin is PWMX-only -- never read then
    self->tmr_duty_set = false;
    self->tmr_freq = 0;
    self->tmr_cycle = 0;
    self->duty_u16 = 0;

    // Validate freq/duty (can raise ValueError -- out-of-range freq, or a
    // shared-block-frequency conflict with another already-active channel)
    // BEFORE mutating this pin's GPIO mode below. Reordered from an
    // earlier version that configured the GPIO first: on the raise path,
    // that left the pin already switched into PWM-capable push-pull
    // output with no PWM channel actually programmed for it, a stray
    // hardware side effect of a constructor call that raised
    // (final-review finding #8).
    mp_map_t kw_args;
    mp_map_init_fixed_table(&kw_args, n_kw, args + n_args);
    mp_machine_pwm_init_helper(self, n_args - 1, args + 1, &kw_args);

    // GPIO push-pull output: matches every case of ch_pwm.c's pwm_create()
    // (GPIOA_ModeCfg/GPIOB_ModeCfg(..., GPIO_ModeOut_PP_5mA)), just done
    // after the frequency/duty validation above instead of before it.
    if (pin->port == PIN_PORT_A) {
        GPIOA_ModeCfg(pin->mask, GPIO_ModeOut_PP_5mA);
    } else {
        GPIOB_ModeCfg(pin->mask, GPIO_ModeOut_PP_5mA);
    }

    return MP_OBJ_FROM_PTR(self);
}

static void mp_machine_pwm_deinit(machine_pwm_obj_t *self) {
    if (self->tmr_ch != PIN_NO_TMR) {
        if (self->tmr_ch == 0) {
            // A9/TMR0 only: main.c's UART1 console setup (GPIOA_SetBits +
            // UART1_DefInit()) permanently claims this pin's pad driver
            // the instant RB_TMR_OUT_EN clears -- confirmed on hardware,
            // GPIOA_ResetBits() correctly zeros the GPIO output-data
            // register bit (verified via mem32 readback) yet the physical
            // pin still reads 1, proving UART1's own driver -- not the
            // GPIO latch -- owns the line once TMR0 lets go. The Poki
            // reference firmware never runs UART1-console and TMR0-PWM on
            // PA9 at the same time (its debug UART1 build is disabled at
            // compile time), so there's no vendor pattern to follow here.
            // Disabling UART1 itself to reclaim the pin isn't safe either:
            // UART1_SendString() busy-waits on its TX FIFO status with no
            // timeout, and every print() goes through it unconditionally
            // alongside USB CDC -- turning the peripheral off risks
            // hanging the whole console. So instead of a full tmr_disable(),
            // TMR0 is left running with duty forced to 0 -- RB_TMR_OUT_EN
            // stays set, keeping TMR0's pad-ownership priority over UART1,
            // which is what actually holds A9 low (confirmed on hardware).
            // Trade-off, accepted: UART1's console echo on A9 goes silent
            // for the rest of the session once Motor1_A has been used --
            // the USB CDC REPL (the primary console) is a separate
            // channel and is unaffected.
            TMR0_PWMActDataWidth(0);
        } else {
            tmr_disable(self->tmr_ch);
            // tmr_disable() clears RB_TMR_OUT_EN, handing the pin back to
            // plain GPIO push-pull output -- at that point it reflects
            // whatever the GPIO output-data-register bit already holds,
            // NOT "off". Confirmed correct on hardware for A10/A11/B22:
            // none of these are claimed by another always-on peripheral
            // the way A9/TMR0 is by UART1 above, so a plain GPIO force-low
            // is sufficient here.
            if (self->pin->port == PIN_PORT_A) {
                GPIOA_ResetBits(self->pin->mask);
            } else {
                GPIOB_ResetBits(self->pin->mask);
            }
        }
        self->tmr_freq = 0;
        self->tmr_cycle = 0;
        self->tmr_duty_set = false;
        self->duty_u16 = 0;
        return;
    }
    // Existing PWMX path, unchanged.
    PWMX_ACTOUT(self->ch, 0, High_Level, DISABLE);
    pwm_active_mask &= ~self->ch;
    pwm_ch_duty_u16[pwm_ch_index(self->ch)] = 0;
    if (pwm_active_mask == 0) {
        pwm_block_freq = 0;
        pwm_block_16bit = false;
        pwm_block_cycle = 0;
    }
}

// Called from main.c's soft-reset loop, after mp_deinit() and before the
// next gc_init() -- same ordering intent as machine_uart_deinit_all()
// (silence hardware and reset the block-global software state before the
// heap it might otherwise seem to reference gets reused), except PWM needs
// no GC-root table: pwm_active_mask/pwm_block_freq/pwm_ch_duty_u16 are the
// only state that must not survive Ctrl-D (the hardware channels would
// otherwise keep driving pins with the previous session's frequency/duty),
// and all are plain file-scope statics (pwm_ch_duty_u16 holds raw uint16_t
// values, not object pointers, so it needs no GC-root wiring either)
// already reachable here without a pointer table. Writing R8_PWM_OUT_EN = 0
// directly (rather than looping PWMX_ACTOUT() per active bit) disables
// every channel's output in one register write -- CH59x_pwm.c's own
// PWMX_ACTOUT(..., DISABLE) does exactly `R8_PWM_OUT_EN &= ~(ch)` per
// channel, so clearing the whole register is equivalent and
// unconditionally correct even if pwm_active_mask were ever out of sync
// with the hardware.
void machine_pwm_deinit_all(void) {
    R8_PWM_OUT_EN = 0;
    pwm_active_mask = 0;
    pwm_block_freq = 0;
    pwm_block_16bit = false;
    pwm_block_cycle = 0;
    for (uint8_t idx = 0; idx < 8; idx++) {
        pwm_ch_duty_u16[idx] = 0;
    }
    // TMR1-3: unconditionally disable, mirroring R8_PWM_OUT_EN=0 above --
    // no per-channel active-mask needed since all TMR-related Python
    // object state lives on the (about-to-be-reused) heap object itself,
    // not in any static table here. Disabling an already-off TMR channel
    // is a harmless no-op. Clearing RB_TMR_OUT_EN hands each pin back to
    // plain GPIO output, which floats to whatever its output-data-register
    // bit already holds rather than "off" -- force all three low so a
    // Ctrl-D mid-spin doesn't leave a motor driving forever. A10/A11 are
    // port A; B22 is port B. (TMR0/A9 is handled separately below.)
    tmr_disable(1);
    tmr_disable(2);
    tmr_disable(3);
    GPIOA_ResetBits(GPIO_Pin_10 | GPIO_Pin_11);
    GPIOB_ResetBits(GPIO_Pin_22);
    // TMR0/A9: do NOT fully disable -- see mp_machine_pwm_deinit()'s TMR0
    // branch for the full reasoning (UART1's console driver permanently
    // claims A9's pad the instant RB_TMR_OUT_EN clears; disabling UART1
    // itself risks hanging the console since UART1_SendString() busy-waits
    // on its TX FIFO with no timeout). Forcing duty to 0 while leaving
    // TMR0 enabled correctly stops the motor on a Ctrl-D mid-spin -- and
    // is a harmless no-op if TMR0 was never initialized this session
    // (RB_TMR_OUT_EN is already 0, so this FIFO write has no electrical
    // effect on the pin).
    TMR0_PWMActDataWidth(0);
}
