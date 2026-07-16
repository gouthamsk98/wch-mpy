#include "py/mpconfig.h"
#include "py/mphal.h"
#include "CH59x_common.h"

// Receive single character, blocking until one is available.
int mp_hal_stdin_rx_chr(void) {
    for (;;) {
        if (R8_UART1_RFC) { // RX FIFO count > 0
            return R8_UART1_RBR;
        }
    }
}

// Send the string of given length.
mp_uint_t mp_hal_stdout_tx_strn(const char *str, mp_uint_t len) {
    UART1_SendString((uint8_t *)str, (uint16_t)len);
    return len;
}
