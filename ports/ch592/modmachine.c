// MICROPY_PY_MACHINE_INCLUDEFILE for ports/ch592.
//
// Task 3 of the CH592 MicroPython Phase 1 plan. This file is #include'd
// directly into extmod/modmachine.c (never compiled standalone -- same
// mechanism as ports/ch592/modtime.c for MICROPY_PY_TIME_INCLUDEFILE), after
// forward declarations of the functions below guarded by
// MICROPY_PY_MACHINE_RESET / MICROPY_PY_MACHINE_BARE_METAL_FUNCS
// (extmod/modmachine.c:45-62). Every function this port enables one of
// those guards for must be defined here, or the build fails at link time.
//
// Reference read for this task: extmod/modmachine.c, extmod/modmachine.h,
// ports/samd/modmachine.c, ports/samd/mpconfigport.h.

#include "extmod/modmachine.h"
#include "CH59x_common.h"
#include "usb_cdc.h"

// machine.idle(): pump USB CDC (keeps the REPL/Ctrl-C alive) and let
// pending scheduler callbacks/exceptions run. No WFI here -- entering WFI
// requires the USB peripheral's wake path to be verified first, which is
// out of scope for this task (see task-3-brief.md); deferred to a later
// power-management task.
static void mp_machine_idle(void) {
    usb_cdc_task();
    mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS);
}

#if MICROPY_PY_MACHINE_RESET

MP_NORETURN static void mp_machine_reset(void) {
    SYS_ResetExecute(); // wch/StdPeriphDriver/inc/CH59x_sys.h
    for (;;) {
        // SYS_ResetExecute() resets the chip and never returns in practice;
        // spin here only as a safety net for the MP_NORETURN contract.
    }
}

static mp_int_t mp_machine_reset_cause(void) {
    return SYS_GetLastResetSta(); // CH59x_sys.h: (R8_RESET_STATUS & RB_RESET_FLAG), refer to SYS_ResetStaTypeDef
}

#endif // MICROPY_PY_MACHINE_RESET

#if MICROPY_PY_MACHINE_BARE_METAL_FUNCS

// machine.unique_id(): 6-byte MAC address baked into FlashROM at
// manufacture time (ISP592.h: GetMACAddress(Buffer), CMD_GET_ROM_INFO at
// ROM_CFG_MAC_ADDR). Buffer must be 4-byte aligned per the header doc;
// GetMACAddress's underlying FLASH_EEPROM_CMD call doesn't take an explicit
// length, so an 8-byte aligned scratch buffer is used and only the
// documented 6 bytes are returned.
static mp_obj_t mp_machine_unique_id(void) {
    uint32_t buf[2];
    GetMACAddress((uint8_t *)buf);
    return mp_obj_new_bytes((const byte *)buf, 6);
}

static mp_obj_t mp_machine_get_freq(void) {
    return MP_OBJ_NEW_SMALL_INT(FREQ_SYS); // wch/StdPeriphDriver/inc/CH59x_common.h; fixed at 60 MHz, set by SetSysClock() in main.c
}

static void mp_machine_set_freq(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    (void)args;
    // Changing the system clock at runtime would require re-deriving the
    // SysTick and UART1 baud-rate dividers (both computed from FREQ_SYS at
    // init time -- see systick_init() in mphalport.c and UART1_DefInit() in
    // main.c); not implemented in this skeleton.
    mp_raise_NotImplementedError(MP_ERROR_TEXT("machine.freq(x) is not supported"));
}

// machine.lightsleep()/deepsleep(): MICROPY_PY_MACHINE_BARE_METAL_FUNCS
// bundles these together with freq()/unique_id() (extmod/modmachine.c has
// no separate opt-out), even though only freq/unique_id were asked for in
// task-3-brief.md. Real low-power sleep on this SoC needs PWR_ registers
// from CH59x_pwr.h that haven't been reviewed for this task, so both are
// stand-ins for now: lightsleep(ms) idles for the given duration (or once,
// with no argument); deepsleep never returns, matching MP_NORETURN, and
// falls back to a full reset since no low-power state is implemented.
static void mp_machine_lightsleep(size_t n_args, const mp_obj_t *args) {
    if (n_args > 0) {
        mp_int_t ms = mp_obj_get_int(args[0]);
        if (ms > 0) {
            mp_hal_delay_ms(ms);
            return;
        }
    }
    mp_machine_idle();
}

MP_NORETURN static void mp_machine_deepsleep(size_t n_args, const mp_obj_t *args) {
    mp_machine_lightsleep(n_args, args);
    mp_machine_reset();
}

#endif // MICROPY_PY_MACHINE_BARE_METAL_FUNCS

// UART and PWM are NOT listed here: extmod/modmachine.c's own globals
// table already registers MP_QSTR_UART/MP_QSTR_PWM under
// `#if MICROPY_PY_MACHINE_UART` / `#if MICROPY_PY_MACHINE_PWM`
// (extmod/modmachine.c ~237-238, ~231-232), and mpconfigport.h sets both
// options to 1 for this port -- so listing them again here duplicated
// both qstr keys in machine's globals dict (final-review finding #5).
// Pin has no such guarded entry in extmod's table (it's fully
// port-specific), so it still needs to be added here.
#define MICROPY_PY_MACHINE_EXTRA_GLOBALS \
    { MP_ROM_QSTR(MP_QSTR_Pin), MP_ROM_PTR(&machine_pin_type) },
