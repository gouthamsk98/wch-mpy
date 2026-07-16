#include <stdint.h>

// options to control how MicroPython is built

// Use the minimal starting configuration (disables all optional features).
#define MICROPY_CONFIG_ROM_LEVEL (MICROPY_CONFIG_ROM_LEVEL_MINIMUM)

// You can disable the built-in MicroPython compiler by setting the following
// config option to 0.  If you do this then you won't get a REPL prompt, but you
// will still be able to execute pre-compiled scripts, compiled with mpy-cross.
#define MICROPY_ENABLE_COMPILER     (1)

#define MICROPY_ENABLE_GC                 (1)
#define MICROPY_HELPER_REPL               (1)
#define MICROPY_KBD_EXCEPTION             (1)
#define MICROPY_ERROR_REPORTING           (MICROPY_ERROR_REPORTING_TERSE)
#define MICROPY_FLOAT_IMPL                (MICROPY_FLOAT_IMPL_NONE)
#define MICROPY_LONGINT_IMPL              (MICROPY_LONGINT_IMPL_MPZ)

#define MICROPY_ALLOC_PATH_MAX            (256)

// Use the minimum headroom in the chunk allocator for parse nodes.
#define MICROPY_ALLOC_PARSE_CHUNK_INIT    (16)

// Disable all optional sys module features.
#define MICROPY_PY_SYS_MODULES            (0)
#define MICROPY_PY_SYS_EXIT               (0)
#define MICROPY_PY_SYS_PATH               (0)
#define MICROPY_PY_SYS_ARGV               (0)

// time module: SysTick-driven ticks/sleep only, no RTC on this board, so
// MICROPY_PY_TIME_GMTIME_LOCALTIME_MKTIME and MICROPY_PY_TIME_TIME_TIME_NS
// are left at their upstream defaults (0, see py/mpconfig.h) rather than
// enabled here.
#define MICROPY_PY_TIME                   (1)
#define MICROPY_PY_TIME_INCLUDEFILE       "ports/ch592/modtime.c"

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
