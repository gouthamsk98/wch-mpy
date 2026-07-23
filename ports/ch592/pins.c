// ROM pin table for ports/ch592. See pins.h for the struct layout and the
// naming convention ("A9"-style, no leading 'P').
//
// Range: GPIOA_ModeCfg()/GPIOB_ModeCfg() (wch/StdPeriphDriver/inc/CH59x_gpio.h)
// document "PA0-PA15" / "PB0-PB23" as the valid pin arguments. Confirmed
// against the register widths in CH592SFR.h:
//   R32_PA_DIR (0x400010A0) has byte aliases R8_PA_DIR_0/_1 only -> 16 bits -> PA0-PA15.
//   R32_PB_DIR (0x400010C0) has byte aliases R8_PB_DIR_0/_1/_2 -> 24 bits -> PB0-PB23.
// (grep -a "R8_PA_DIR_\|R8_PB_DIR_" wch/StdPeriphDriver/inc/CH592SFR.h)
// This is the full SoC-level GPIO register range; ports/ch592 has no
// separate board-vs-cpu pin split (unlike ports/samd), so every
// register-backed pin is listed here regardless of whether a given board
// variant bonds it out to a package pin.
//
// ADC capability (adc_ch column): filled only for the channels whose GPIO is
// explicitly configured in resources/Poki/sdk/api/ch_adc.c's
// adc_channel_init() (read-only reference, matches CH59x_adc.h's
// ADC_SingleChannelTypeDef enum: CH_EXTIN_0..13 == ADC_CHANNEL_0..13).
// ADC_CHANNEL_6 and ADC_CHANNEL_7 have no GPIO in that reference (the
// function returns CH_FAIL for them) even though CH59x_gpio.h's
// GPIOAGPPCfg() documents an RB_PIN_ADC6_7_IE analog-input-enable bit for
// them -- i.e. the channels exist in silicon but no pin mapping is
// confirmed by any source read for this task, so they are left as
// PIN_NO_ADC everywhere (no invented mapping). CH_INTE_VBAT/CH_INTE_VTEMP
// (channels 14/15) are internal-only (battery/temp sensor), not pin-mapped.
//
// PWM capability (pwm_ch column): filled from
// resources/Poki/sdk/api/ch_pwm.c's pwm_create(), which is the actually
// -executed code path configuring GPIOA_ModeCfg/GPIOB_ModeCfg per channel
// (CH_PWM4..CH_PWM11, CH59x_pwm.h). See the deviation note below for CH_PWM10
// /CH_PWM11 -- the static pwm8_channel_io_map[]/ch_gpio.h table in that same
// tree disagrees with pwm_create() for those two channels; pwm_create()'s
// switch-case (the code that actually runs) is treated as authoritative.
//
// DEVIATION (documented per task-3 brief): resources/Poki/sdk/api/inc/ch_gpio.h
// defines PWM8_CH10_GPIO = GPIOA_NUM_14 and PWM8_CH11_GPIO = GPIOA_NUM_11,
// and ch_pwm.c's pwm8_channel_io_map[]/pwm16_channel_io_map[] static tables
// use those same macros. But ch_pwm.c's pwm_create() -- the function that
// actually drives the hardware -- configures GPIO_Pin_14 *via GPIOB_ModeCfg*
// (i.e. PB14, not PA14) for CH_PWM10, and GPIO_Pin_23 *via GPIOB_ModeCfg*
// (PB23, not PA11) for CH_PWM11 (ch_pwm.c ~lines 106-115). The
// GPIOPinRemap() doc comment in CH59x_gpio.c:203 ("PWMX: PA12/PA13 -> PA6/PA7")
// lists only 2 remappable PWMX pins, neither of which are PA11/PA14 (weak
// corroboration only -- it doesn't cover PWM6/10/11's pins either way, but
// it doesn't support the static table's PA11/PA14 claim), and
// PWM8_CH11_GPIO's value (GPIOA_NUM_11) is suspiciously
// identical to the unrelated TMR_CH2_GPIO entry two lines below it in the
// same header -- consistent with a copy/paste slip in the static table
// rather than in the exercised pwm_create() switch. This table therefore
// assigns CH_PWM10 to B14 and CH_PWM11 to B23 (matching pwm_create()), not
// A14/A11 (the static table). See task-3-report.md for the full trail.
#include <string.h>
#include "CH59x_common.h"
#include "py/mphal.h"
#include "py/runtime.h"
#include "extmod/modmachine.h"
#include "pins.h"

#define PA(n, adc, pwm) { { &machine_pin_type }, MP_QSTR_A##n, PIN_PORT_A, GPIO_Pin_##n, (adc), (pwm), PIN_NO_TMR }
#define PB(n, adc, pwm) { { &machine_pin_type }, MP_QSTR_B##n, PIN_PORT_B, GPIO_Pin_##n, (adc), (pwm), PIN_NO_TMR }
// TMR-capable variants (exactly 4 rows use these: A9, A10, A11, B22).
// tmr assumed to be 0-3 (TMR0-TMR3); see resources/project/sdk/api/inc/ch_pwm.h's TMR_CH0_GPIO..
// TMR_CH3_GPIO for the pin<->channel mapping this table encodes.
#define PAT(n, adc, pwm, tmr) { { &machine_pin_type }, MP_QSTR_A##n, PIN_PORT_A, GPIO_Pin_##n, (adc), (pwm), (tmr) }
#define PBT(n, adc, pwm, tmr) { { &machine_pin_type }, MP_QSTR_B##n, PIN_PORT_B, GPIO_Pin_##n, (adc), (pwm), (tmr) }

const machine_pin_obj_t machine_pin_obj[MACHINE_PIN_OBJ_LEN] = {
    // --- GPIOA: PA0-PA15 ---
    PA(0, PIN_NO_ADC, PIN_NO_PWM),
    PA(1, PIN_NO_ADC, PIN_NO_PWM),
    PA(2, PIN_NO_ADC, PIN_NO_PWM),
    PA(3, PIN_NO_ADC, PIN_NO_PWM),
    PA(4, CH_EXTIN_0, PIN_NO_PWM),  // ch_adc.c:17 (ADC_CHANNEL_0 -> PA4)
    PA(5, CH_EXTIN_1, PIN_NO_PWM),  // ch_adc.c:22 (ADC_CHANNEL_1 -> PA5)
    PA(6, PIN_NO_ADC, PIN_NO_PWM),
    PA(7, CH_EXTIN_11, PIN_NO_PWM), // ch_adc.c:70 (ADC_CHANNEL_11 -> PA7)
    // PA8/PA9 are the UART1 debug console/REPL pins (main.c: RX=PA8 pull-up
    // input, TX=PA9 push-pull output, both configured and UART1_DefInit()'d
    // before mp_init() runs). Reconfiguring either pin's GPIO mode (e.g.
    // Pin("A8").init(Pin.OUT)) or driving them from Python will interfere
    // with or kill the UART1 REPL. Comment only, not enforced here.
    PA(8, CH_EXTIN_12, PIN_NO_PWM), // ch_adc.c:75 (ADC_CHANNEL_12 -> PA8); also UART1 RX in main.c
    PAT(9, CH_EXTIN_13, PIN_NO_PWM, 0), // ch_adc.c:80 (ADC_CHANNEL_13 -> PA9); also UART1 TX in
                                        // main.c; TMR0 (resources/project/sdk/api/inc/ch_pwm.h: TMR_CH0_GPIO = GPIOA_NUM_9)
    PAT(10, CH_EXTIN_10, PIN_NO_PWM, 1), // ch_adc.c:65 (ADC_CHANNEL_10 -> PA10); also the IR
                                        // alias (pins.c's machine_pin_alias[]) -- driving PWM here
                                        // while also reading it as an IR receiver input doesn't
                                        // make sense; not enforced in code, same precedent as
                                        // A8/A9's console-pin sharing. TMR1 (TMR_CH1_GPIO = GPIOA_NUM_10)
    PAT(11, PIN_NO_ADC, PIN_NO_PWM, 2), // NOT CH_PWM11 -- see deviation note above. TMR2
                                        // (TMR_CH2_GPIO = GPIOA_NUM_11)
    PA(12, CH_EXTIN_2, CH_PWM4), // ch_adc.c:27, ch_pwm.c:76-79
    PA(13, CH_EXTIN_3, CH_PWM5), // ch_adc.c:32, ch_pwm.c:81-84
    PA(14, CH_EXTIN_4, PIN_NO_PWM), // ch_adc.c:37; NOT CH_PWM10 -- see deviation note above
    PA(15, CH_EXTIN_5, PIN_NO_PWM), // ch_adc.c:42

    // --- GPIOB: PB0-PB23 ---
    PB(0, CH_EXTIN_8, CH_PWM6),  // ch_adc.c:55, ch_pwm.c:86-89
    PB(1, PIN_NO_ADC, PIN_NO_PWM),
    PB(2, PIN_NO_ADC, PIN_NO_PWM),
    PB(3, PIN_NO_ADC, PIN_NO_PWM),
    PB(4, PIN_NO_ADC, CH_PWM7),  // ch_pwm.c:91-94
    PB(5, PIN_NO_ADC, PIN_NO_PWM),
    PB(6, CH_EXTIN_9, CH_PWM8),  // ch_adc.c:60, ch_pwm.c:96-99
    PB(7, PIN_NO_ADC, CH_PWM9),  // ch_pwm.c:101-104
    PB(8, PIN_NO_ADC, PIN_NO_PWM),
    PB(9, PIN_NO_ADC, PIN_NO_PWM),
    // PB10/PB11 are the USB D-/D+ lines (bUDM/bUDP, CH592SFR.h:667,671).
    // usb_cdc.c's InitCDCDevice() drives the USB peripheral directly and
    // never goes through machine.Pin/GPIOx_ModeCfg for these two -- but
    // nothing in this table stops a user script from doing
    // Pin("B10").init(Pin.OUT) and reconfiguring them anyway.
    // Driving/reconfiguring either pin's GPIO mode out from under the USB
    // peripheral will desync or kill the USB CDC REPL. Comment only, not
    // enforced here.
    PB(10, PIN_NO_ADC, PIN_NO_PWM), // USB D- (UDM)
    PB(11, PIN_NO_ADC, PIN_NO_PWM), // USB D+ (UDP)
    PB(12, PIN_NO_ADC, PIN_NO_PWM),
    PB(13, PIN_NO_ADC, PIN_NO_PWM),
    PB(14, PIN_NO_ADC, CH_PWM10), // ch_pwm.c:106-109 (GPIOB_ModeCfg(GPIO_Pin_14,...) -> CH_PWM10)
    PB(15, PIN_NO_ADC, PIN_NO_PWM),
    PB(16, PIN_NO_ADC, PIN_NO_PWM),
    PB(17, PIN_NO_ADC, PIN_NO_PWM),
    PB(18, PIN_NO_ADC, PIN_NO_PWM),
    PB(19, PIN_NO_ADC, PIN_NO_PWM),
    PB(20, PIN_NO_ADC, PIN_NO_PWM),
    PB(21, PIN_NO_ADC, PIN_NO_PWM),
    PBT(22, PIN_NO_ADC, PIN_NO_PWM, 3), // TMR3 (resources/project/sdk/api/inc/ch_pwm.h: TMR_CH3_GPIO = GPIOB_NUM_22)
    PB(23, PIN_NO_ADC, CH_PWM11), // ch_pwm.c:111-114 (GPIOB_ModeCfg(GPIO_Pin_23,...) -> CH_PWM11)
};

#undef PA
#undef PB
#undef PAT
#undef PBT

// Poki board aliases (resources/poki_pin_map.png). Index = position in
// machine_pin_obj[]: A0-A15 -> 0-15, B0-B23 -> 16-39. Aliases are checked
// BEFORE plain pin names in pin_find(), so the buttons keep their exact
// silkscreen names "B1"/"B2" and deliberately shadow GPIO pins B1/B2
// (unbonded on Poki); those two GPIOs remain reachable by integer index,
// Pin(17)/Pin(18).
typedef struct _machine_pin_alias_t {
    qstr name;
    uint8_t idx;
} machine_pin_alias_t;

static const machine_pin_alias_t machine_pin_alias[] = {
    { MP_QSTR_LED, 5 },         // status LED, PA5 (also UART3 default TX)
    { MP_QSTR_STATUS_LED, 5 },
    { MP_QSTR_IR, 10 },         // IR receiver, PA10 (also TMR1-capable -- see pins.c's TMR
                                // deviation note; PWM(Pin("IR")) and PWM(Pin("A10")) both work,
                                // but doing so while also reading IR input on the same pin will
                                // conflict -- not enforced, caller's responsibility)
    { MP_QSTR_MOTOR1_A, 9 },    // PA9 (also UART1 debug console TX)
    { MP_QSTR_MOTOR1_B, 11 },   // PA11
    { MP_QSTR_MOTOR2_A, 23 },   // PB7 (also UART0 default TX)
    { MP_QSTR_MOTOR2_B, 22 },   // PB6
    { MP_QSTR_SERVO1, 13 },     // PA13 (PWM-capable)
    { MP_QSTR_SERVO2, 20 },     // PB4 (PWM-capable)
    { MP_QSTR_B1, 8 },          // button B1, PA8 (also UART1 debug console RX)
    { MP_QSTR_B2, 39 },         // button B2, PB23
    { MP_QSTR_C1, 6 },          // PA6
    { MP_QSTR_C2, 7 },          // PA7
    { MP_QSTR_D1, 29 },         // PB13
    { MP_QSTR_D2, 4 },          // PA4
    { MP_QSTR_ADC1, 12 },       // PA12
    { MP_QSTR_ADC2, 16 },       // PB0
    { MP_QSTR_SDA, 30 },        // PB14
    { MP_QSTR_SCL, 31 },        // PB15
    { MP_QSTR_MISO, 15 },       // PA15
    { MP_QSTR_MOSI, 14 },       // PA14 (WS2812 strip data)
};

const machine_pin_obj_t *pin_find(mp_obj_t obj) {
    // Already a Pin instance: hand it back (Pin objects ARE table entries).
    if (mp_obj_is_type(obj, &machine_pin_type)) {
        return MP_OBJ_TO_PTR(obj);
    }

    if (mp_obj_is_str(obj)) {
        const char *name = mp_obj_str_get_str(obj);
        // Aliases first: "B1"/"B2" are the board buttons and deliberately
        // shadow GPIO pins B1/B2 (see alias table comment).
        for (size_t i = 0; i < MP_ARRAY_SIZE(machine_pin_alias); i++) {
            if (strcmp(qstr_str(machine_pin_alias[i].name), name) == 0) {
                return &machine_pin_obj[machine_pin_alias[i].idx];
            }
        }
        for (size_t i = 0; i < MACHINE_PIN_OBJ_LEN; i++) {
            if (strcmp(qstr_str(machine_pin_obj[i].name), name) == 0) {
                return &machine_pin_obj[i];
            }
        }
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("Pin(%s) doesn't exist"), name);
    }

    if (mp_obj_is_int(obj)) {
        mp_int_t i = mp_obj_get_int(obj);
        if (i >= 0 && (size_t)i < MACHINE_PIN_OBJ_LEN) {
            return &machine_pin_obj[i];
        }
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("Pin(%d) doesn't exist"), (int)i);
    }

    mp_raise_ValueError(MP_ERROR_TEXT("invalid pin"));
}
