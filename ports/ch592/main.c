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

static char heap[14 * 1024];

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
        gc_init(heap, heap + sizeof(heap));
        mp_init();
        usb_cdc_set_mp_ready(true); // now safe to service Ctrl-C via USB CDC
        pyexec_friendly_repl();
        usb_cdc_set_mp_ready(false); // VM state is about to become invalid
        mp_deinit();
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

void nlr_jump_fail(void *val) {
    mp_hal_stdout_tx_strn("FATAL: nlr_jump_fail\r\n", 22);
    for (;;) {
    }
}

// Overrides the weak handler in startup_CH592.S: print faulting PC on UART1, spin.
__attribute__((interrupt("WCH-Interrupt-fast")))
void HardFault_Handler(void) {
    uint32_t pc = __get_MEPC(); // CSR accessor from wch/RVMSIS/core_riscv.h
    static const char hex[] = "0123456789ABCDEF";
    char msg[] = "\r\nHARDFAULT pc=0x????????\r\n";
    for (int i = 0; i < 8; i++) {
        msg[17 + i] = hex[(pc >> (28 - 4 * i)) & 0xF];
    }
    UART1_SendString((uint8_t *)msg, sizeof(msg) - 1);
    for (;;) {
    }
}
