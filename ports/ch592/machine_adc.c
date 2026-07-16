// MICROPY_PY_MACHINE_ADC_INCLUDEFILE for ports/ch592.
//
// Task 6 of the CH592 MicroPython Phase 1 plan. This file is #include'd
// directly into extmod/machine_adc.c (never compiled standalone -- same
// mechanism as ports/ch592/modtime.c / modmachine.c / machine_uart.c /
// machine_pwm.c), after forward declarations of the mp_machine_adc_*
// protocol functions (extmod/machine_adc.c:34-61).
//
// Hardware: a single 12-bit SAR ADC (CH59x_adc.h / CH592SFR.h
// R8_ADC_*/R16_ADC_DATA registers, 0x40001050-ish) time-shared across up to
// 12 external single-ended channels (CH_EXTIN_0..13, minus 6/7 which have
// no confirmed GPIO -- see pins.c's adc_ch column and its deviation note)
// plus 2 internal-only channels (CH_INTE_VBAT/CH_INTE_VTEMP, not exposed
// here -- see the VBAT section below). One shared R8_ADC_CFG holds the
// power/buffer/PGA-gain/sample-clock config for whichever channel is
// selected via R8_ADC_CHANNEL (ADC_ChannelCfg()); conversions are polled
// single-shot (ADC_ExcutSingleConver() busy-waits on RB_ADC_START, no IRQ
// path exists in this SDK for single conversions) -- i.e. genuinely no
// per-channel teardown and no soft-reset hazard, confirming the brief's
// "no deinit_all needed" call. MICROPY_PY_MACHINE_ADC_DEINIT is left
// undefined (0, extmod/modmachine.h's default) rather than stubbed: unlike
// PWM's mandatory deinit, extmod/machine_adc.c guards
// machine_adc_deinit_obj's entire definition behind this macro (only
// read_u16 is unconditional), so there is nothing to stub -- confirmed by
// reading extmod/machine_adc.c itself, not assumed from the brief.
//
// Worked example read for the real init/read sequence:
// resources/Poki/sdk/api/ch_adc.c's adc_channel_init()/adc_oneshot_config_
// channel()/adc_oneshot_read() (READ-ONLY reference). See the calibration
// section below for a documented deviation from that reference.

#include "py/mphal.h"
#include "CH59x_common.h"
#include "pins.h"

typedef struct _machine_adc_obj_t {
    mp_obj_base_t base;
    const machine_pin_obj_t *pin;
    uint8_t ch; // ADC_SingleChannelTypeDef (CH_EXTIN_0..13), == pins.c's adc_ch column
} machine_adc_obj_t;

// --- Lazy one-time hardware init + calibration (brief-mandated, <=8 B) --
//
// Plain `static` (not const/ROM) -- same rationale as machine_pwm.c's
// pwm_block_freq/pwm_active_mask: genuinely mutable runtime state, no
// -msmall-data-limit=8 .srodata-into-RAM footgun applies to non-const
// objects. adc_inited: whether ADC_ExtSingleChSampInit()+calibration has
// run yet (first ADC.read_u16() of the whole program, any channel).
// adc_calib_offset: the signed offset ADC_DataCalib_Rough() returns,
// applied to every subsequent raw conversion (see below). 1 + 2 = 3 B,
// comfortably under the 8 B budget.
static bool adc_inited;
static int16_t adc_calib_offset;

// ADC_ExtSingleChSampInit(SampleFreq_3_2, ADC_PGA_0): 3.2 MHz sample clock
// (slowest/most accurate of the four ADC_SampClkTypeDef options -- no
// latency requirement from the brief, so the conservative choice), 0 dB
// PGA gain (unity -- matches ch_adc.c's adc_channel_init(), which never
// touches PGA itself but relies on this same init call via
// adc_oneshot_config_channel(), and unity gain is the natural default for
// reading an arbitrary external analog signal without a priori knowledge
// of its amplitude).
//
// Calibration (deviation from the "worked example" -- documented per
// task-6-brief.md's instruction to document deviations): the brief's
// framing implies ch_adc.c's read path demonstrates "handling of the raw
// conversion result (sign/offset quirks)". Reading it (resources/Poki/sdk/
// api/ch_adc.c) shows it does NOT: adc_oneshot_read() (line 111-114)
// returns ADC_ExcutSingleConver()'s raw value completely unmodified, and
// adc_cali_raw_to_voltage() (line 116-118) is an empty stub that never
// touches ADC_DataCalib_Rough() at all -- grep -rn "DataCalib" over the
// whole resources/Poki tree confirms zero call sites anywhere in that SDK.
// So there is no executed calibration sequence to follow; calibration
// application below is derived directly from CH59x_adc.c's own
// implementation of ADC_DataCalib_Rough() instead (wch/StdPeriphDriver/
// CH59x_adc.c:24-51, GBK comments translated):
//   - It shorts the ADC input internally (RB_ADC_OFS_TEST) and forces
//     single-ended mode (~RB_ADC_DIFF_EN), averages 16 conversions
//     (rounding: `(sum + 8) >> 4`), then returns `2048 - avg` as a signed
//     16-bit "offset" -- a small +/- few-count correction around the
//     12-bit range's midpoint (2048 = 2^11, half of the 12-bit 0-4095
//     span), consistent with its own comment ("get the rough data value,
//     read the offset; it's suggested to call this once per ADC after
//     power-on to get the calibration value").
//   - Note the averaging loop reads `(~R16_ADC_DATA) & RB_ADC_DATA`
//     (bit-inverted) while the normal read path (ADC_ExcutSingleConver(),
//     used for real conversions and reused verbatim here) reads
//     `R16_ADC_DATA & RB_ADC_DATA` (not inverted) -- this asymmetry is
//     internal to how the offset-test mode's shorted-input reading
//     relates to a real conversion's polarity; ADC_DataCalib_Rough()
//     itself is the authority for it (SDK-internal, not re-derived here),
//     and the calling convention is simply: call it once, then add its
//     returned offset to every subsequent ADC_ExcutSingleConver() result.
// Applied as `corrected = clamp(raw + offset, 0, 4095)` below -- clamping
// is required because the offset can push a near-rail raw reading (0 or
// 4095) outside the valid 12-bit range in either direction.
static void adc_ensure_init(void) {
    if (adc_inited) {
        return;
    }
    ADC_ExtSingleChSampInit(SampleFreq_3_2, ADC_PGA_0);
    adc_calib_offset = ADC_DataCalib_Rough();
    adc_inited = true;
}

// --- VBAT: dropped, pin-only ADC (per task-6-brief.md's explicit fallback)
//
// extmod/machine_adc.c's MICROPY_PY_MACHINE_ADC_CLASS_CONSTANTS mechanism
// itself is clean (stm32/renesas-ra use it for exactly this: a plain
// MP_ROM_INT class constant checked with mp_obj_is_int() in the
// constructor before falling through to pin_find(), e.g. stm32/
// machine_adc.c:567,619-625). What is NOT clean is fitting VBAT into this
// port's *lazy one-time init* model: ADC_InterBATSampInit() (CH59x_adc.c:
// 128-134) hard-codes PGA gain to -12 dB (`(0 << 4)` in R8_ADC_CFG) to
// accommodate VBAT's higher voltage range, while ADC_ExtSingleChSampInit()
// above hard-codes 0 dB (unity) for external pins -- the two need
// different R8_ADC_CFG contents, not just a different R8_ADC_CHANNEL
// selection. A "static bool adc_inited, run once" design (this task's
// binding constraint) cannot serve both correctly: whichever channel type
// is read first would silently mis-configure PGA gain for the other
// (pin reads clipped to a compressed 1/4-scale range if VBAT initialized
// first, or VBAT reads saturated/meaningless if a pin channel initialized
// first). Reprogramming R8_ADC_CFG's PGA bits on every read to track which
// mode is "current" would work but abandons the one-time-init model for a
// stateful mode-switch one, well past what an 8 B static-state budget and
// a single-shot polled-read feature is worth. So: no CORE_VBAT constant,
// no MICROPY_PY_MACHINE_ADC_CLASS_CONSTANTS definition (left as the
// upstream default, nothing) -- ADC(pin) only, as the brief's fallback
// explicitly permits.

static void mp_machine_adc_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    machine_adc_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "ADC(%q)", self->pin->name);
}

// ADC(pin)
static mp_obj_t mp_machine_adc_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, 1, false);

    const machine_pin_obj_t *pin = pin_find(args[0]);
    if (pin->adc_ch == PIN_NO_ADC) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("Pin(%q) has no ADC capability"), pin->name);
    }

    machine_adc_obj_t *self = mp_obj_malloc(machine_adc_obj_t, &machine_adc_type);
    self->pin = pin;
    self->ch = pin->adc_ch;

    // Floating input: matches ch_adc.c's adc_channel_init() (GPIO_ModeIN_
    // Floating before ADC_ChannelCfg() for every pin-mapped channel) and
    // the task-6-brief.md/task description's explicit requirement.
    if (pin->port == PIN_PORT_A) {
        GPIOA_ModeCfg(pin->mask, GPIO_ModeIN_Floating);
    } else {
        GPIOB_ModeCfg(pin->mask, GPIO_ModeIN_Floating);
    }

    adc_ensure_init();

    return MP_OBJ_FROM_PTR(self);
}

// ADC.read_u16(): scales the 12-bit (0-4095) calibrated conversion result
// to the mandatory 0-65535 u16 range. `raw * 65535 / 4095` is used as a
// plain floor division (no rounding term) because it lands on the exact
// endpoints with no rounding needed either way: 0*65535/4095 = 0, and
// 4095*65535/4095 = 65535 exactly (the multiply is evenly divisible by the
// same 4095 it's then divided by, regardless of rounding direction) --
// self-review requirement satisfied without extra machinery.
static mp_int_t mp_machine_adc_read_u16(machine_adc_obj_t *self) {
    ADC_ChannelCfg(self->ch);
    int32_t raw = ADC_ExcutSingleConver(); // 12-bit result, already masked to RB_ADC_DATA (0x0FFF) by the SDK
    raw += adc_calib_offset;
    if (raw < 0) {
        raw = 0;
    } else if (raw > 4095) {
        raw = 4095;
    }
    return (mp_int_t)(((uint32_t)raw * 65535u) / 4095u);
}

// No class constants: see the VBAT section above. Unlike the other
// MICROPY_PY_MACHINE_ADC_* knobs, extmod/modmachine.h has no #ifndef
// default for this one -- extmod/machine_adc.c's locals_dict_table
// unconditionally expands it (comment there: "A port must add ADC class
// constants defining the following macro. It can be defined to nothing if
// there are no constants."), so it must be defined here even though empty,
// same as ports/samd/machine_adc.c.
#define MICROPY_PY_MACHINE_ADC_CLASS_CONSTANTS
