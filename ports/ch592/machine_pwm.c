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
#define PWM_FREQ_MIN (FREQ_SYS / (255 * PWM_CYCLE))  // d=255 ->    922 Hz
#define PWM_FREQ_DEFAULT (1000)                       // brief: PWM(pin, freq=1000, duty_u16=0)

/******************************************************************************/
// MicroPython bindings for machine.PWM

typedef struct _machine_pwm_obj_t {
    mp_obj_base_t base;
    const machine_pin_obj_t *pin;
    uint8_t ch;         // CH_PWMx bitmask (single bit, CH59x_pwm.h), matches pins.c's pwm_ch column
    uint16_t duty_u16;  // last programmed duty (0-65535), cached for _get_u16/_get_ns readback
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

// Program the shared divider + cycle length for `freq` Hz, rounding
// R8_PWM_CLOCK_DIV to the nearest integer divider and rejecting anything
// outside [PWM_FREQ_MIN, PWM_FREQ_MAX]. Does NOT check the block-global
// sharing rule -- callers (freq_set, init_helper) do that first.
static void pwm_program_freq(mp_int_t freq) {
    if (freq <= 0 || freq > PWM_FREQ_MAX) {
        mp_raise_msg_varg(&mp_type_ValueError,
            MP_ERROR_TEXT("PWM freq out of range (%u-%u Hz)"),
            (unsigned)PWM_FREQ_MIN, (unsigned)PWM_FREQ_MAX);
    }
    // freq is bounds-checked against PWM_FREQ_MAX above before this
    // multiply, so denom (<= FREQ_SYS) can't overflow a uint32_t.
    uint32_t denom = (uint32_t)freq * PWM_CYCLE;
    uint32_t d = (FREQ_SYS + denom / 2) / denom; // round to nearest divider
    if (d < 1) {
        d = 1;
    }
    if (d > 255) {
        mp_raise_msg_varg(&mp_type_ValueError,
            MP_ERROR_TEXT("PWM freq out of range (%u-%u Hz)"),
            (unsigned)PWM_FREQ_MIN, (unsigned)PWM_FREQ_MAX);
    }
    PWMX_CLKCfg((uint8_t)d);
    PWMX_CycleCfg(PWMX_Cycle_255);
    pwm_block_freq = (uint32_t)freq;
}

// duty_u16 (0-65535) -> hardware duty register (0-PWM_CYCLE), rounded to
// nearest. 0 -> 0 (register min, genuinely fully off) and 65535 -> 255
// (register max == PWM_CYCLE, genuinely fully on) fall out of the rounding
// formula exactly, with no separate endpoint special-casing needed:
//   hw = floor((duty_u16 * 255 + 32767) / 65535)
//   duty_u16=0:     (0     + 32767) / 65535 = 0
//   duty_u16=65535: (16711425+32767) / 65535 = 16744192/65535 = 255 (floor)
static uint8_t pwm_duty_u16_to_hw(mp_int_t duty_u16) {
    if (duty_u16 < 0) {
        duty_u16 = 0;
    } else if (duty_u16 > 65535) {
        duty_u16 = 65535;
    }
    return (uint8_t)(((uint32_t)duty_u16 * PWM_CYCLE + 32767u) / 65535u);
}

static void pwm_apply_duty(machine_pwm_obj_t *self, uint16_t duty_u16) {
    uint8_t hw = pwm_duty_u16_to_hw(duty_u16);
    PWMX_ACTOUT(self->ch, hw, High_Level, ENABLE);
    pwm_active_mask |= self->ch;
    self->duty_u16 = duty_u16;
}

static void mp_machine_pwm_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    machine_pwm_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "PWM(%q, freq=%u, duty_u16=%u)",
        self->pin->name, (unsigned)pwm_block_freq, self->duty_u16);
}

// PWM.freq(): shared-frequency enforcement lives here so both the
// constructor and PWM.freq()/PWM.init(freq=...) go through one path.
// self->ch is excluded from the "other channels" check so re-setting the
// only active channel's own frequency (or the very first channel's) never
// spuriously conflicts with itself.
static void mp_machine_pwm_freq_set(machine_pwm_obj_t *self, mp_int_t freq) {
    if ((pwm_active_mask & ~self->ch) != 0 && (mp_uint_t)freq != pwm_block_freq) {
        mp_raise_ValueError(MP_ERROR_TEXT("PWM freq is shared; deinit other channels first"));
    }
    pwm_program_freq(freq);
}

static mp_obj_t mp_machine_pwm_freq_get(machine_pwm_obj_t *self) {
    (void)self;
    return MP_OBJ_NEW_SMALL_INT(pwm_block_freq);
}

static mp_obj_t mp_machine_pwm_duty_get_u16(machine_pwm_obj_t *self) {
    return MP_OBJ_NEW_SMALL_INT(self->duty_u16);
}

static void mp_machine_pwm_duty_set_u16(machine_pwm_obj_t *self, mp_int_t duty_u16) {
    pwm_apply_duty(self, (uint16_t)(duty_u16 < 0 ? 0 : (duty_u16 > 65535 ? 65535 : duty_u16)));
}

// duty_ns: extmod/machine_pwm.c declares mp_machine_pwm_duty_get_ns/
// _duty_set_ns unconditionally (there is no MICROPY_PY_MACHINE_PWM_DUTY_NS
// guard in extmod/modmachine.h -- only the legacy 0-1023-style duty() has
// one, MICROPY_PY_MACHINE_PWM_DUTY, left undefined/disabled here). DEVIATION
// from task-5-brief.md, which said "duty_ns optional, disable it" -- the
// v1.28.0 extmod scaffolding actually read for this task has no such knob,
// so it must be implemented; see task-5b-report.md. Derived from the
// current shared block frequency (period_ns = 1e9 / pwm_block_freq); with
// freq in [922, 235294] Hz, period_ns fits comfortably in 32 bits (max
// ~1.08 ms), so this stays in 64-bit intermediates only to avoid overflow
// in the multiply, never needing a bignum result object.
static mp_obj_t mp_machine_pwm_duty_get_ns(machine_pwm_obj_t *self) {
    if (pwm_block_freq == 0) {
        return MP_OBJ_NEW_SMALL_INT(0);
    }
    uint64_t period_ns = 1000000000ull / pwm_block_freq;
    uint64_t ns = ((uint64_t)self->duty_u16 * period_ns) / 65535u;
    return mp_obj_new_int_from_uint((mp_uint_t)ns);
}

static void mp_machine_pwm_duty_set_ns(machine_pwm_obj_t *self, mp_int_t duty_ns) {
    if (pwm_block_freq == 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("PWM freq not set"));
    }
    if (duty_ns < 0) {
        duty_ns = 0;
    }
    uint64_t period_ns = 1000000000ull / pwm_block_freq;
    uint64_t duty_u16 = ((uint64_t)duty_ns * 65535u + period_ns / 2) / period_ns;
    if (duty_u16 > 65535u) {
        duty_u16 = 65535u;
    }
    pwm_apply_duty(self, (uint16_t)duty_u16);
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
        freq = (pwm_block_freq != 0) ? (mp_int_t)pwm_block_freq : PWM_FREQ_DEFAULT;
    }
    mp_machine_pwm_freq_set(self, freq);

    if (args[ARG_duty_ns].u_int >= 0) {
        mp_machine_pwm_duty_set_ns(self, args[ARG_duty_ns].u_int);
    } else if (args[ARG_duty_u16].u_int >= 0) {
        mp_machine_pwm_duty_set_u16(self, args[ARG_duty_u16].u_int);
    } else if ((pwm_active_mask & self->ch) == 0) {
        mp_machine_pwm_duty_set_u16(self, 0); // brief default
    }
}

// PWM(pin, freq=1000, duty_u16=0)
static mp_obj_t mp_machine_pwm_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, MP_OBJ_FUN_ARGS_MAX, true);

    const machine_pin_obj_t *pin = pin_find(args[0]);
    if (pin->pwm_ch == PIN_NO_PWM) {
        mp_raise_ValueError(MP_ERROR_TEXT("Pin has no PWM capability"));
    }

    machine_pwm_obj_t *self = mp_obj_malloc(machine_pwm_obj_t, &machine_pwm_type);
    self->pin = pin;
    self->ch = pin->pwm_ch;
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
    PWMX_ACTOUT(self->ch, 0, High_Level, DISABLE);
    pwm_active_mask &= ~self->ch;
    if (pwm_active_mask == 0) {
        pwm_block_freq = 0;
    }
}

// Called from main.c's soft-reset loop, after mp_deinit() and before the
// next gc_init() -- same ordering intent as machine_uart_deinit_all()
// (silence hardware and reset the block-global software state before the
// heap it might otherwise seem to reference gets reused), except PWM needs
// no GC-root table: pwm_active_mask/pwm_block_freq are the only state that
// must not survive Ctrl-D (the hardware channels would otherwise keep
// driving pins with the previous session's frequency/duty), and both are
// plain file-scope statics already reachable here without a pointer table.
// Writing R8_PWM_OUT_EN = 0 directly (rather than looping PWMX_ACTOUT() per
// active bit) disables every channel's output in one register write --
// CH59x_pwm.c's own PWMX_ACTOUT(..., DISABLE) does exactly
// `R8_PWM_OUT_EN &= ~(ch)` per channel, so clearing the whole register is
// equivalent and unconditionally correct even if pwm_active_mask were ever
// out of sync with the hardware.
void machine_pwm_deinit_all(void) {
    R8_PWM_OUT_EN = 0;
    pwm_active_mask = 0;
    pwm_block_freq = 0;
}
