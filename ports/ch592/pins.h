// Pin table for ports/ch592.
//
// Task 3 of the CH592 MicroPython Phase 1 plan. pins.c defines the ROM
// machine_pin_obj[] table that Tasks 4-6 (ADC/PWM/etc.) read adc_ch/pwm_ch
// from; machine_pin.c implements machine.Pin on top of it.
//
// Naming convention: pin names are "A0".."A15" and "B0".."B23" (port letter
// + number, no leading 'P') to match the task-3 brief's pin_find() contract
// example (Pin("A9")). GPIOA_ModeCfg()/GPIOB_ModeCfg() etc. (CH59x_gpio.h)
// document PA0-PA15 and PB0-PB23 as the valid ranges; confirmed against the
// register widths in CH592SFR.h (R32_PA_DIR is a 16-pin register exposed via
// R8_PA_DIR_0/_1; R32_PB_DIR is a 24-pin register exposed via
// R8_PB_DIR_0/_1/_2) -- see pins.c for the full evidence trail.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include "py/obj.h"

// GPIO port selector for machine_pin_obj_t.port.
#define PIN_PORT_A (0)
#define PIN_PORT_B (1)

// Sentinel for machine_pin_obj_t.adc_ch / .pwm_ch / .tmr_ch when a pin has
// no ADC/PWMX/TMR-PWM capability confirmed by the SDK headers / Poki
// reference (see pins.c).
#define PIN_NO_ADC (0xFF)
#define PIN_NO_PWM (0xFF)
#define PIN_NO_TMR (0xFF)

typedef struct _machine_pin_obj_t {
    mp_obj_base_t base; // MUST be first: mp_obj_get_type() reads the first
                        // word of every mp_obj as its type pointer. Omitting
                        // this made instance dispatch (repr, .value, .init)
                        // jump through the qstr below — hardfault.
    qstr name;
    uint8_t port;   // PIN_PORT_A or PIN_PORT_B
    uint32_t mask;  // GPIO_Pin_x bitmask (CH59x_gpio.h) for GPIOx_ModeCfg/SetBits/ResetBits/ReadPortPin
    uint8_t adc_ch; // ADC_SingleChannelTypeDef channel number (CH59x_adc.h), or PIN_NO_ADC
    uint8_t pwm_ch; // CH_PWMx channel bitmask (CH59x_pwm.h), or PIN_NO_PWM
    uint8_t tmr_ch; // 0-3 = TMR0-TMR3 (resources/project/sdk/api/inc/ch_pwm.h), or PIN_NO_TMR. Only 4
                    // pins in the whole table have this set (A9/A10/A11/B22)
                    // -- see pins.c. Independent of pwm_ch: a pin never has
                    // both (the two peripherals' pin sets don't overlap).
} machine_pin_obj_t;

// PA0-PA15 + PB0-PB23 (see pins.c). A plain macro rather than an
// `extern const size_t` on purpose: a separate scalar definition is small
// enough (<=8 bytes) to be promoted by -msmall-data-limit=8 into .srodata,
// which this port's linker script places in the .data output section
// (RAM VMA, loaded from flash) -- i.e. it would silently cost RAM despite
// being `const`, the exact failure mode task-3-brief.md warns about for the
// pin table itself. Declaring machine_pin_obj[] with this macro as its
// bound instead keeps the array a complete type (so MP_ARRAY_SIZE-style
// sizeof math works from other translation units) with no separate small
// object to be miscategorized.
#define MACHINE_PIN_OBJ_LEN (16 + 24)

extern const machine_pin_obj_t machine_pin_obj[MACHINE_PIN_OBJ_LEN];

// Accepts an existing Pin instance, a pin name string ("A9"), or an integer
// index into machine_pin_obj[]. Raises ValueError (with the offending name,
// for the string case) if no match is found.
const machine_pin_obj_t *pin_find(mp_obj_t obj);
