#include "py/builtin.h"
#include "py/compile.h"
#include "py/gc.h"
#include "py/mperrno.h"
#include "py/mphal.h"
#include "py/runtime.h"
#include "py/stackctrl.h"
#include "shared/runtime/gchelper.h"
#include "shared/runtime/pyexec.h"
#include "CH59x_common.h"
#include "usb_cdc.h"

extern char _end, _heap_end;   // Link.ld: heap = everything between static data and the stack

// Crash black box (.noinit: survives SYS_ResetExecute, not power-off).
// [0]=magic, [1]=mepc/val, [2]=mcause, [3]=mtval, [4]=ra, [5]=sp,
// [6..15]=top 10 stack words at fault. Read from the REPL with
// machine.mem32; a fault auto-resets the board instead of spinning with USB
// dead. Cleared only by power cycle or manual write. If ra == mepc the wild
// jump was a corrupted return (stack smash); if ra is a valid code address,
// ra-4 is the call site that jumped through a bad pointer.
#define CRASH_MAGIC_HARDFAULT 0xDEADFA11u
#define CRASH_MAGIC_NLRFAIL   0xDEADFA22u
volatile uint32_t crash_box[16] __attribute__((section(".noinit"), used));

int main(void) {
    SetSysClock(CLK_SOURCE_PLL_60MHz);

    // UART1 debug console / REPL: TX=PA9, RX=PA8, 115200 8N1
    GPIOA_SetBits(GPIO_Pin_9);
    GPIOA_ModeCfg(GPIO_Pin_9, GPIO_ModeOut_PP_5mA);
    GPIOA_ModeCfg(GPIO_Pin_8, GPIO_ModeIN_PU);
    UART1_DefInit();
    systick_init(); // ms time base for mp_hal_ticks_ms/us and delays
    usb_cdc_init(); // enumerate once; survives REPL soft reset

    mp_stack_ctrl_init();
    mp_stack_set_limit(3 * 1024); // 4 KB stack minus safety margin

    for (;;) {
        gc_init(&_end, &_heap_end);
        mp_init();
        usb_cdc_set_mp_ready(true); // now safe to service Ctrl-C via USB CDC
        // Frozen boot.py: runs once per (soft-)reset, before the REPL. Errors
        // print (pyexec_frozen_module prints the traceback via
        // MICROPY_ERROR_PRINTER) but don't raise out to here, so a broken
        // boot.py still falls through to pyexec_friendly_repl() below.
        // Ctrl-C is allowed (true): boot.py is user code, and a frozen
        // infinite loop must not brick the REPL on every boot.
        pyexec_frozen_module("boot.py", true);
        // Ctrl-A switches to raw REPL (used by mpremote/run-tests.py) and
        // makes the current repl function return 0; only a forced exit
        // (Ctrl-D soft reset) returns nonzero and leaves this inner loop.
        for (;;) {
            if (pyexec_mode_kind == PYEXEC_MODE_RAW_REPL) {
                if (pyexec_raw_repl() != 0) {
                    break;
                }
            } else {
                if (pyexec_friendly_repl() != 0) {
                    break;
                }
            }
        }
        usb_cdc_set_mp_ready(false); // VM state is about to become invalid
        mp_deinit();
        #if MICROPY_PY_MACHINE_UART
        // Disable every live UART's IRQ and drop machine_uart.c's
        // ch592_uart_table references *before* the next gc_init() reuses
        // heap[] -- otherwise a stale table entry (or a still-firing IRQ)
        // would read/write through a pointer into memory the fresh GC
        // arena is about to hand out to something else. Must run after
        // mp_deinit() (which just calls MICROPY_PORT_DEINIT_FUNC, unused
        // here) and before the loop's next gc_init(); see
        // ports/samd/main.c's sercom_deinit_all() / ports/rp2/main.c's
        // machine_uart_deinit_all() for the same pattern.
        extern void machine_uart_deinit_all(void);
        machine_uart_deinit_all();
        #endif
        #if MICROPY_PY_MACHINE_PWM
        // Same ordering intent as machine_uart_deinit_all() above: turn off
        // every PWMX channel and clear the block-global freq/mask state
        // before the next gc_init() -- otherwise a channel driving a pin at
        // the previous session's frequency/duty would keep doing so forever
        // (the PWMX registers are not touched by a soft reset), and the
        // fresh REPL's pwm_active_mask/pwm_block_freq statics would still
        // (correctly, since they're plain static, not GC state) reflect the
        // old session, so this only needs a hardware+state reset, not a
        // GC-root table like UART's. See machine_pwm.c.
        extern void machine_pwm_deinit_all(void);
        machine_pwm_deinit_all();
        #endif
        mp_hal_stdout_tx_strn("MPY: soft reboot\r\n", 18);
    }
}

void gc_collect(void) {
    gc_collect_start();
    gc_helper_collect_regs_and_stack();
    gc_collect_end();
}

mp_lexer_t *mp_lexer_new_from_file(qstr filename) {
    mp_raise_OSError(MP_ENOENT);
}

// No VFS/filesystem on this port (MICROPY_VFS is 0): with
// MICROPY_ENABLE_EXTERNAL_IMPORT now on (Task 7, for frozen-module import),
// py/builtin.h requires the port to supply mp_import_stat() itself instead
// of delegating to mp_vfs_import_stat(). Frozen modules are matched before
// this is ever consulted (py/builtinimport.c's stat_path() tries the
// .frozen/ prefix first), so this only needs to say "nothing here" for
// everything else -- same stub as ports/minimal/main.c.
mp_import_stat_t mp_import_stat(const char *path) {
    return MP_IMPORT_STAT_NO_EXIST;
}

void nlr_jump_fail(void *val) {
    mp_hal_stdout_tx_strn("FATAL: nlr_jump_fail\r\n", 22);
    crash_box[1] = (uint32_t)val;
    crash_box[2] = 0;
    crash_box[3] = 0;
    crash_box[0] = CRASH_MAGIC_NLRFAIL;
    SYS_ResetExecute();
    for (;;) {
    }
}

// Overrides the weak handler in startup_CH592.S. No interrupt attribute:
// we never return from here (reset instead), so no mret/HPE epilogue needed.
// First stage is naked asm: capture ra/sp/stack before the compiler can
// touch any register (ra is caller-saved — HPE preserved it in the
// interrupted frame, but the register itself still holds the faulting
// context's value at entry, and only until C code clobbers it).
__attribute__((naked)) void HardFault_Handler(void) {
    __asm volatile (
        "la    t0, crash_box\n"
        "sw    ra, 16(t0)\n"       // [4] ra at fault
        "sw    sp, 20(t0)\n"       // [5] sp at fault (HPE frame included)
        "mv    t1, sp\n"
        "addi  t0, t0, 24\n"       // &crash_box[6]
        "li    t2, 10\n"
        "1:\n"
        "lw    t3, 0(t1)\n"        // [6..15] top 10 stack words
        "sw    t3, 0(t0)\n"
        "addi  t1, t1, 4\n"
        "addi  t0, t0, 4\n"
        "addi  t2, t2, -1\n"
        "bnez  t2, 1b\n"
        "j     hardfault_stage2\n"
    );
}

void hardfault_stage2(void) {
    uint32_t pc = __get_MEPC(); // CSR accessor from wch/RVMSIS/core_riscv.h
    static const char hex[] = "0123456789ABCDEF";
    char msg[] = "\r\nHARDFAULT pc=0x????????\r\n";
    for (int i = 0; i < 8; i++) {
        msg[17 + i] = hex[(pc >> (28 - 4 * i)) & 0xF];
    }
    UART1_SendString((uint8_t *)msg, sizeof(msg) - 1);
    // Record the fault in the reset-surviving black box, then reset so the
    // board recovers on its own (USB is dead in here; spinning would need a
    // physical replug). Read back from the REPL via machine.mem32.
    crash_box[1] = pc;
    crash_box[2] = __get_MCAUSE();
    crash_box[3] = __get_MTVAL();
    crash_box[0] = CRASH_MAGIC_HARDFAULT;
    SYS_ResetExecute();
    for (;;) {
    }
}
