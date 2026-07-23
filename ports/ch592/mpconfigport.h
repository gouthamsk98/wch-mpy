#include <stdint.h>

// options to control how MicroPython is built

// Use the minimal starting configuration (disables all optional features).
#define MICROPY_CONFIG_ROM_LEVEL (MICROPY_CONFIG_ROM_LEVEL_MINIMUM)

// You can disable the built-in MicroPython compiler by setting the following
// config option to 0.  If you do this then you won't get a REPL prompt, but you
// will still be able to execute pre-compiled scripts, compiled with mpy-cross.
#define MICROPY_ENABLE_COMPILER     (1)

#define MICROPY_ENABLE_GC                 (1)
// Python-level gc module (gc.mem_free/collect) — off at ROM_LEVEL_MINIMUM,
// needed for the phase-2 heap checkpoint and generally useful on 26 KB.
#define MICROPY_PY_GC                     (1)
#define MICROPY_HELPER_REPL               (1)
#define MICROPY_KBD_EXCEPTION             (1)
// Interactive niceties, off at ROM_LEVEL_MINIMUM but flash-cheap and RAM-free:
// input() for user-input examples, enumerate() because loops want it,
// min()/max() because examples.md's motor clamping code assumed they
// existed and hardware-tested false on this exact gap.
#define MICROPY_PY_BUILTINS_INPUT         (1)
#define MICROPY_PY_BUILTINS_ENUMERATE     (1)
#define MICROPY_PY_BUILTINS_MIN_MAX       (1)
#define MICROPY_ERROR_REPORTING           (MICROPY_ERROR_REPORTING_TERSE)
#define MICROPY_FLOAT_IMPL                (MICROPY_FLOAT_IMPL_NONE)
#define MICROPY_LONGINT_IMPL              (MICROPY_LONGINT_IMPL_MPZ)

#define MICROPY_ALLOC_PATH_MAX            (256)

// Use the minimum headroom in the chunk allocator for parse nodes.
#define MICROPY_ALLOC_PARSE_CHUNK_INIT    (16)

// Disable most optional sys module features.
//
// MICROPY_PY_SYS_EXIT is the one exception: extmod/modmachine.c hard-requires
// it (#error MICROPY_PY_MACHINE requires MICROPY_PY_SYS_EXIT) because
// machine.soft_reset is wired directly to mp_sys_exit_obj. Re-enabled here
// solely to unblock MICROPY_PY_MACHINE; it costs one extra qstr/exception
// binding (SystemExit already exists as a built-in exception regardless).
#define MICROPY_PY_SYS_MODULES            (0)
#define MICROPY_PY_SYS_EXIT               (1)
#define MICROPY_PY_SYS_PATH               (0)
#define MICROPY_PY_SYS_ARGV               (0)

// Frozen boot.py (Task 7). Required by the import machinery when frozen-module
// support is compiled in. Note: frozen modules are NOT importable by name from
// the REPL while MICROPY_PY_SYS_PATH is 0 (no .frozen search prefix constructed
// by the import machinery in py/builtinimport.c:stat_top_level). boot.py itself
// executes via pyexec_frozen_module(), which calls mp_find_frozen_module()
// directly and bypasses do_import entirely. Enable MICROPY_PY_SYS_PATH if
// by-name frozen-module imports are wanted later. This port has no VFS
// (MICROPY_VFS is 0, its default), so mp_import_stat() is a port-provided
// function (py/builtin.h's `#else` branch) -- stubbed in main.c the same way
// ports/minimal/main.c does.
#define MICROPY_ENABLE_EXTERNAL_IMPORT     (1)

// time module: SysTick-driven ticks/sleep only, no RTC on this board, so
// MICROPY_PY_TIME_GMTIME_LOCALTIME_MKTIME and MICROPY_PY_TIME_TIME_TIME_NS
// are left at their upstream defaults (0, see py/mpconfig.h) rather than
// enabled here.
#define MICROPY_PY_TIME                   (1)
#define MICROPY_PY_TIME_INCLUDEFILE       "ports/ch592/modtime.c"

// machine module: Pin (Task 3) + UART (Task 4) of the CH592 Phase 1 plan.
// ADC, PWM, etc. are follow-up tasks -- Pin, UART (and, for free, Signal via
// extmod's default MICROPY_PY_MACHINE_SIGNAL=MICROPY_PY_MACHINE) are wired
// up here. See ports/ch592/modmachine.c, machine_pin.c, machine_uart.c.
#define MICROPY_PY_MACHINE                 (1)
#define MICROPY_PY_MACHINE_INCLUDEFILE     "ports/ch592/modmachine.c"
#define MICROPY_PY_MACHINE_PIN_MAKE_NEW    mp_pin_make_new
#define MICROPY_PY_MACHINE_RESET           (1)
// extmod/modmachine.c has no separate opt-out for freq()/lightsleep()/
// deepsleep() vs. unique_id() -- they're one guard (MICROPY_PY_MACHINE_
// BARE_METAL_FUNCS). See modmachine.c for the lightsleep/deepsleep stand-ins.
#define MICROPY_PY_MACHINE_BARE_METAL_FUNCS (1)

// machine.UART for UART0/2/3 (UART1 is the console -- see machine_uart.c).
// _SENDBREAK / _READCHAR_WRITECHAR / _IRQ are left at their upstream
// defaults of 0 (py/mpconfig.h): task-4-brief.md asked to keep the
// protocol-function contract minimal, and this port has no IRQ-callback
// (mpirq) infrastructure wired up to support UART.irq().
#define MICROPY_PY_MACHINE_UART             (1)
#define MICROPY_PY_MACHINE_UART_INCLUDEFILE "ports/ch592/machine_uart.c"
// Off at ROM_LEVEL_MINIMUM, but required so a non-blocking uart.read() with
// no data returns None (upstream semantics) instead of raising OSError(EAGAIN).
#define MICROPY_STREAMS_NON_BLOCK           (1)

// machine.PWM on the PWMX block (8 fixed channels, CH_PWM4..CH_PWM11 --
// pins.c's pwm_ch column). MICROPY_PY_MACHINE_PWM_DUTY (the legacy
// 0-1023-ish duty() method) is deliberately left undefined/disabled: only
// duty_u16/duty_ns are implemented, per task-5-brief.md.
#define MICROPY_PY_MACHINE_PWM              (1)
#define MICROPY_PY_MACHINE_PWM_INCLUDEFILE  "ports/ch592/machine_pwm.c"

// machine.ADC: single-shot polled reads on the 12 ADC-capable pins (pins.c's
// adc_ch column). No CORE_VBAT class constant -- see the deviation note in
// machine_adc.c (VBAT needs a different PGA gain than pin channels, which
// doesn't fit this task's lazy one-time-init model cleanly; per
// task-6-brief.md's own fallback, ADC is pin-only).
#define MICROPY_PY_MACHINE_ADC              (1)
#define MICROPY_PY_MACHINE_ADC_INCLUDEFILE  "ports/ch592/machine_adc.c"

// machine.I2C(0) on SDA=B14/SCL=B15 (task-3 of the Phase 2 plan). No
// MICROPY_PY_MACHINE_I2C_INCLUDEFILE macro exists in this v1.28.0 tree --
// unlike UART/PWM/ADC, extmod/machine_i2c.c is compiled directly by
// extmod.mk whenever MICROPY_PY_MACHINE_I2C is set. ports/ch592/machine_i2c.c
// is a standalone port source (added to Makefile's SRC_C/SRC_QSTR), same
// pattern as ports/samd/machine_i2c.c. See machine_i2c.c's header comment
// and task-3-report.md for the full deviation trail.
#define MICROPY_PY_MACHINE_I2C              (1)

// type definitions for the specific machine

typedef long mp_off_t;

// We need to provide a declaration/definition of alloca()
#include <alloca.h>

#define MICROPY_HW_BOARD_NAME "Poki-CH592"
#define MICROPY_HW_MCU_NAME "WCH-CH592"

#define MP_STATE_PORT MP_STATE_VM

// VM hook: while Python code runs, opcode dispatch never returns to
// mp_hal_stdin_rx_chr()'s polling loop, so without this Ctrl-C and USB CDC
// servicing would stall until the script yields control on its own.
// MICROPY_VM_HOOK_LOOP fires periodically in the opcode loop (after jump
// opcodes); MICROPY_VM_HOOK_RETURN fires just before a return opcode
// finishes. Names confirmed against micropython/py/vm.c (v1.28.0): used at
// vm.c:1346 (LOOP) and vm.c:1156 (RETURN); declared with #ifndef guards in
// micropython/py/mpconfig.h:745 and :750.
#define MICROPY_VM_HOOK_COUNT (64)
#define MICROPY_VM_HOOK_LOOP \
    do { \
        static unsigned int vm_hook_divisor; \
        if (++vm_hook_divisor >= MICROPY_VM_HOOK_COUNT) { \
            vm_hook_divisor = 0; \
            extern void usb_cdc_task(void); \
            usb_cdc_task(); \
        } \
    } while (0);
#define MICROPY_VM_HOOK_RETURN MICROPY_VM_HOOK_LOOP
