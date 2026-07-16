#include "py/mpconfig.h"
#include "py/mphal.h"
#include "py/runtime.h"
#include "CH59x_common.h"
#include "usb_cdc.h"

// --- SysTick time base -------------------------------------------------
//
// SysTick on this core (wch/RVMSIS/core_riscv.h) is WCH-flavored, not the
// ARM down-counting SysTick: CNT is a 64-bit up-counter that free-runs from
// 0, and with STRE (auto-reload) set it wraps to 0 when it hits CMP and
// re-fires — CMP behaves like a period register (confirmed against the
// upstream SysTick_Config() helper in core_riscv.h, and against WCH's own
// usage in resources/Poki/sdk/StdPeriphDriver/CH59x_sys.c and the
// HarmonyOS liteos_m los_timer.c tick driver, both of which reset
// CNT=0/CMP=period-1 and read CNT directly as elapsed sub-period ticks).
// SR is cleared by writing 0 to it (SysTick_SR_CNTIF is the only bit;
// core_riscv.h has no set/clear-on-write-1 convention documented, and every
// upstream WCH SysTick handler in this tree — FreeRTOS port.c, liteos_m
// los_timer.c — does `SysTick->SR = 0;`, so that's the semantics used here).
static volatile uint32_t systick_ms;

void systick_init(void) {
    SysTick->CMP = (FREQ_SYS / 1000) - 1; // 1 ms period at 60 MHz
    SysTick->CNT = 0;
    SysTick->SR = 0;
    SysTick->CTLR = SysTick_CTLR_INIT | SysTick_CTLR_STRE
        | SysTick_CTLR_STCLK | SysTick_CTLR_STIE | SysTick_CTLR_STE;
    PFIC_EnableIRQ(SysTick_IRQn);
}

__attribute__((interrupt("WCH-Interrupt-fast")))
void SysTick_Handler(void) {
    SysTick->SR = 0;
    systick_ms++;
}

mp_uint_t mp_hal_ticks_ms(void) {
    return systick_ms;
}

mp_uint_t mp_hal_ticks_us(void) {
    uint32_t ms0, ms1;
    uint64_t cnt;
    do { // overflow-safe read: retry if the ms counter ticked mid-read
        ms0 = systick_ms;
        cnt = SysTick->CNT;
        ms1 = systick_ms;
    } while (ms0 != ms1);
    return ms0 * 1000 + (mp_uint_t)(cnt / (FREQ_SYS / 1000000));
}

void mp_hal_delay_ms(mp_uint_t ms) {
    uint32_t start = systick_ms;
    while ((uint32_t)(systick_ms - start) < ms) {
        usb_cdc_task(); // keep USB + Ctrl-C alive
        mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS); // raises KeyboardInterrupt if scheduled
    }
}

// Block until a character arrives on USB CDC or the UART1 debug console.
int mp_hal_stdin_rx_chr(void) {
    for (;;) {
        usb_cdc_task();
        int c = usb_cdc_rx_get();
        if (c >= 0) {
            return c;
        }
        if (R8_UART1_RFC) {
            return R8_UART1_RBR;
        }
    }
}

// Mirror output to USB CDC (when a terminal is attached) and UART1.
mp_uint_t mp_hal_stdout_tx_strn(const char *str, mp_uint_t len) {
    UART1_SendString((uint8_t *)str, (uint16_t)len);
    if (usb_cdc_connected()) {
        usb_cdc_write(str, len);
    }
    return len;
}
