#include "py/mpconfig.h"
#include "py/mphal.h"
#include "CH59x_common.h"
#include "usb_cdc.h"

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
