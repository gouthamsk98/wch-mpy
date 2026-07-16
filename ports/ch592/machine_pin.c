// machine.Pin for ports/ch592.
//
// Task 3 of the CH592 MicroPython Phase 1 plan. Follows the structure of
// ports/samd/machine_pin.c (constructor, print, init, value, pin protocol)
// but drops samd's board/cpu pin split and pin_af/IRQ machinery -- out of
// scope for this skeleton (see task-3-brief.md). Pin objects are entries of
// the ROM table in pins.c (MP_OBJ_FROM_PTR(&machine_pin_obj[i])): zero heap
// per Pin.
//
// DEVIATION (documented per task-3 brief): CH59x_gpio.h's GPIOModeTypeDef
// has exactly 5 values -- GPIO_ModeIN_Floating, GPIO_ModeIN_PU,
// GPIO_ModeIN_PD, GPIO_ModeOut_PP_5mA, GPIO_ModeOut_PP_20mA (see
// wch/StdPeriphDriver/inc/CH59x_gpio.h:52-60) -- there is no hardware
// open-drain mode on this SoC/SDK, unlike the brief's assumption of an
// "open-drain mode from CH59x_gpio.h". OPEN_DRAIN is therefore emulated in
// software, the same way ports/samd and ports/rp2 do it: writing 0 drives
// the pin low (GPIO_ModeOut_PP_5mA + ResetBits), writing 1 releases it back
// to an input (GPIO_ModeIN_Floating, or GPIO_ModeIN_PU/_PD if a pull was
// requested), relying on the fused mode+pull encoding described below.
//
// DEVIATION (documented per task-3 brief): this SDK fuses direction and pull
// into a single GPIOModeTypeDef enum (see CH59x_gpio.c's GPIOA_ModeCfg/
// GPIOB_ModeCfg: GPIO_ModeIN_PU sets R32_Px_PU and clears R32_Px_DIR in one
// call) -- there is no independent pull register. Pin(mode=IN, pull=PULL_UP)
// therefore maps directly to one GPIOA_ModeCfg(pin, GPIO_ModeIN_PU) call
// rather than "set direction, then set pull" as on ports with independent
// registers (e.g. ports/rp2's gpio_set_pulls()). Pin(mode=OUT, pull=...) is
// rejected with ValueError, same as ports/samd, since the fused encoding has
// no output+pull combination.

#include <string.h>
#include "py/runtime.h"
#include "py/mphal.h"
#include "extmod/virtpin.h"
#include "extmod/modmachine.h"
#include "CH59x_common.h"
#include "pins.h"

#define PIN_MODE_IN (0)
#define PIN_MODE_OUT (1)
#define PIN_MODE_OPEN_DRAIN (2)

#define PIN_PULL_UP (0)
#define PIN_PULL_DOWN (1)

// --- Emulated open-drain bookkeeping -----------------------------------
//
// Pin objects are const ROM entries (pins.c), so per-pin mutable state (is
// this pin currently configured as open-drain, and what mode should it
// release to) lives in these small port-indexed side tables instead, the
// same pattern ports/samd/machine_pin.c and ports/rp2/machine_pin.c use
// (machine_pin_open_drain_mask).
static uint32_t pin_od_mask[2];               // bit i set => pin i of that port is emulated open-drain
static uint8_t pin_od_release_mode[16 + 24];  // GPIOModeTypeDef to switch to when an OD pin is written 1; index A0-15 -> 0-15, B0-23 -> 16-39

static inline int pin_bit(const machine_pin_obj_t *self) {
    return __builtin_ctz(self->mask);
}

static inline int pin_od_index(const machine_pin_obj_t *self) {
    return self->port == PIN_PORT_A ? pin_bit(self) : 16 + pin_bit(self);
}

static inline bool pin_is_open_drain(const machine_pin_obj_t *self) {
    return (pin_od_mask[self->port] & self->mask) != 0;
}

static void pin_hw_mode_cfg(const machine_pin_obj_t *self, GPIOModeTypeDef mode) {
    if (self->port == PIN_PORT_A) {
        GPIOA_ModeCfg(self->mask, mode);
    } else {
        GPIOB_ModeCfg(self->mask, mode);
    }
}

static void pin_hw_set(const machine_pin_obj_t *self) {
    if (self->port == PIN_PORT_A) {
        GPIOA_SetBits(self->mask);
    } else {
        GPIOB_SetBits(self->mask);
    }
}

static void pin_hw_reset(const machine_pin_obj_t *self) {
    if (self->port == PIN_PORT_A) {
        GPIOA_ResetBits(self->mask);
    } else {
        GPIOB_ResetBits(self->mask);
    }
}

static int pin_hw_read(const machine_pin_obj_t *self) {
    if (self->port == PIN_PORT_A) {
        return GPIOA_ReadPortPin(self->mask) != 0;
    } else {
        return GPIOB_ReadPortPin(self->mask) != 0;
    }
}

static bool pin_hw_dir_out(const machine_pin_obj_t *self) {
    return self->port == PIN_PORT_A ? (R32_PA_DIR & self->mask) != 0 : (R32_PB_DIR & self->mask) != 0;
}

static bool pin_hw_pull_up(const machine_pin_obj_t *self) {
    // GPIOx_ModeCfg's GPIO_ModeOut_PP_5mA/_20mA cases (CH59x_gpio.c:47-55)
    // never clear R32_Px_PU when switching a pin from IN+PULL_UP to OUT --
    // only the direction and PD_DRV bits are touched -- so a stale PU bit
    // can be left set on an OUT pin. Guard the same way pin_hw_pull_down()
    // already does: pull is only meaningful to report while the pin is an
    // input.
    return !pin_hw_dir_out(self)
        && (self->port == PIN_PORT_A ? (R32_PA_PU & self->mask) != 0 : (R32_PB_PU & self->mask) != 0);
}

static bool pin_hw_pull_down(const machine_pin_obj_t *self) {
    // R32_Px_PD_DRV is pulldown-for-input / drive-strength-for-output
    // (CH59x_gpio.c); only meaningful to read as "pulldown" while the pin is
    // configured as an input.
    return !pin_hw_dir_out(self)
        && (self->port == PIN_PORT_A ? (R32_PA_PD_DRV & self->mask) != 0 : (R32_PB_PD_DRV & self->mask) != 0);
}

// Write a logical value to the pin, honouring the emulated open-drain state.
static void pin_write(const machine_pin_obj_t *self, bool value) {
    if (pin_is_open_drain(self)) {
        if (value) {
            // Release the line (high-Z, or pulled per the mode recorded at
            // OPEN_DRAIN configuration time).
            pin_hw_mode_cfg(self, (GPIOModeTypeDef)pin_od_release_mode[pin_od_index(self)]);
        } else {
            pin_hw_mode_cfg(self, GPIO_ModeOut_PP_5mA);
            pin_hw_reset(self);
        }
    } else {
        if (value) {
            pin_hw_set(self);
        } else {
            pin_hw_reset(self);
        }
    }
}

// Pin.init(mode=-1, pull=-1, *, value=None)
static mp_obj_t machine_pin_obj_init_helper(const machine_pin_obj_t *self, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_mode, ARG_pull, ARG_value };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_mode, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_pull, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_value, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    bool have_pull = args[ARG_pull].u_obj != mp_const_none;
    mp_int_t pull = have_pull ? mp_obj_get_int(args[ARG_pull].u_obj) : -1;
    if (have_pull && pull != PIN_PULL_UP && pull != PIN_PULL_DOWN) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid pull"));
    }

    if (args[ARG_mode].u_obj != mp_const_none) {
        mp_int_t mode = mp_obj_get_int(args[ARG_mode].u_obj);
        if (mode == PIN_MODE_OUT) {
            if (have_pull) {
                mp_raise_ValueError(MP_ERROR_TEXT("OUT incompatible with pull"));
            }
            pin_od_mask[self->port] &= ~self->mask;
            // Set the initial value before switching direction so the pin
            // doesn't glitch through whatever was left in the output latch.
            if (args[ARG_value].u_obj != mp_const_none) {
                pin_write(self, mp_obj_is_true(args[ARG_value].u_obj));
            }
            pin_hw_mode_cfg(self, GPIO_ModeOut_PP_5mA);
        } else if (mode == PIN_MODE_IN) {
            pin_od_mask[self->port] &= ~self->mask;
            GPIOModeTypeDef hw = GPIO_ModeIN_Floating;
            if (have_pull) {
                hw = (pull == PIN_PULL_UP) ? GPIO_ModeIN_PU : GPIO_ModeIN_PD;
            }
            pin_hw_mode_cfg(self, hw);
        } else if (mode == PIN_MODE_OPEN_DRAIN) {
            GPIOModeTypeDef release_mode = GPIO_ModeIN_Floating;
            if (have_pull) {
                release_mode = (pull == PIN_PULL_UP) ? GPIO_ModeIN_PU : GPIO_ModeIN_PD;
            }
            pin_od_release_mode[pin_od_index(self)] = (uint8_t)release_mode;
            pin_od_mask[self->port] |= self->mask;
            bool value = args[ARG_value].u_obj == mp_const_none || mp_obj_is_true(args[ARG_value].u_obj);
            pin_write(self, value); // defaults released (logic 1) unless value=0 given
        } else {
            mp_raise_ValueError(MP_ERROR_TEXT("invalid mode"));
        }
    } else if (args[ARG_value].u_obj != mp_const_none) {
        // No mode change requested, just drive/release the existing config.
        pin_write(self, mp_obj_is_true(args[ARG_value].u_obj));
    }

    return mp_const_none;
}

static mp_obj_t machine_pin_obj_init(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    return machine_pin_obj_init_helper(MP_OBJ_TO_PTR(args[0]), n_args - 1, args + 1, kw_args);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(machine_pin_init_obj, 1, machine_pin_obj_init);

// constructor(id, mode=-1, pull=-1, *, value=None)
mp_obj_t mp_pin_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, MP_OBJ_FUN_ARGS_MAX, true);

    const machine_pin_obj_t *self = pin_find(args[0]);

    if (n_args > 1 || n_kw > 0) {
        mp_map_t kw_args;
        mp_map_init_fixed_table(&kw_args, n_kw, args + n_args);
        machine_pin_obj_init_helper(self, n_args - 1, args + 1, &kw_args);
    }

    return MP_OBJ_FROM_PTR(self);
}

// Fast call syntax: pin() reads, pin(x) writes.
static mp_obj_t machine_pin_call(mp_obj_t self_in, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 0, 1, false);
    const machine_pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (n_args == 0) {
        return MP_OBJ_NEW_SMALL_INT(pin_hw_read(self));
    }
    pin_write(self, mp_obj_is_true(args[0]));
    return mp_const_none;
}

// Pin.value([value])
static mp_obj_t machine_pin_value(size_t n_args, const mp_obj_t *args) {
    return machine_pin_call(args[0], n_args - 1, 0, args + 1);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(machine_pin_value_obj, 1, 2, machine_pin_value);

// Pin.on() / Pin.off()
static mp_obj_t machine_pin_on(mp_obj_t self_in) {
    pin_write(MP_OBJ_TO_PTR(self_in), true);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(machine_pin_on_obj, machine_pin_on);

static mp_obj_t machine_pin_off(mp_obj_t self_in) {
    pin_write(MP_OBJ_TO_PTR(self_in), false);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(machine_pin_off_obj, machine_pin_off);

static void machine_pin_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    const machine_pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    qstr mode_qst;
    if (pin_is_open_drain(self)) {
        mode_qst = MP_QSTR_OPEN_DRAIN;
    } else if (pin_hw_dir_out(self)) {
        mode_qst = MP_QSTR_OUT;
    } else {
        mode_qst = MP_QSTR_IN;
    }
    mp_printf(print, "Pin(%q, mode=%q", self->name, mode_qst);
    if (pin_hw_pull_up(self)) {
        mp_printf(print, ", pull=%q", MP_QSTR_PULL_UP);
    } else if (pin_hw_pull_down(self)) {
        mp_printf(print, ", pull=%q", MP_QSTR_PULL_DOWN);
    }
    mp_printf(print, ")");
}

static const mp_rom_map_elem_t machine_pin_locals_dict_table[] = {
    { MP_ROM_QSTR(MP_QSTR_init), MP_ROM_PTR(&machine_pin_init_obj) },
    { MP_ROM_QSTR(MP_QSTR_value), MP_ROM_PTR(&machine_pin_value_obj) },
    { MP_ROM_QSTR(MP_QSTR_on), MP_ROM_PTR(&machine_pin_on_obj) },
    { MP_ROM_QSTR(MP_QSTR_off), MP_ROM_PTR(&machine_pin_off_obj) },
    { MP_ROM_QSTR(MP_QSTR_high), MP_ROM_PTR(&machine_pin_on_obj) },
    { MP_ROM_QSTR(MP_QSTR_low), MP_ROM_PTR(&machine_pin_off_obj) },

    { MP_ROM_QSTR(MP_QSTR_IN), MP_ROM_INT(PIN_MODE_IN) },
    { MP_ROM_QSTR(MP_QSTR_OUT), MP_ROM_INT(PIN_MODE_OUT) },
    { MP_ROM_QSTR(MP_QSTR_OPEN_DRAIN), MP_ROM_INT(PIN_MODE_OPEN_DRAIN) },
    { MP_ROM_QSTR(MP_QSTR_PULL_UP), MP_ROM_INT(PIN_PULL_UP) },
    { MP_ROM_QSTR(MP_QSTR_PULL_DOWN), MP_ROM_INT(PIN_PULL_DOWN) },
};
static MP_DEFINE_CONST_DICT(machine_pin_locals_dict, machine_pin_locals_dict_table);

static mp_uint_t pin_ioctl(mp_obj_t self_in, mp_uint_t request, uintptr_t arg, int *errcode) {
    (void)errcode;
    const machine_pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    switch (request) {
        case MP_PIN_READ:
            return pin_hw_read(self);
        case MP_PIN_WRITE:
            pin_write(self, arg);
            return 0;
    }
    return -1;
}

static const mp_pin_p_t pin_pin_p = {
    .ioctl = pin_ioctl,
};

MP_DEFINE_CONST_OBJ_TYPE(
    machine_pin_type,
    MP_QSTR_Pin,
    MP_TYPE_FLAG_NONE,
    make_new, mp_pin_make_new,
    print, machine_pin_print,
    call, machine_pin_call,
    protocol, &pin_pin_p,
    locals_dict, &machine_pin_locals_dict
    );
