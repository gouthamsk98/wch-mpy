#pragma once
#include <stdbool.h>
#include <stddef.h>

void usb_cdc_init(void);
void usb_cdc_task(void);
int usb_cdc_rx_get(void);
bool usb_cdc_connected(void);
size_t usb_cdc_write(const char *buf, size_t len);

// Gate for mp_sched_keyboard_interrupt(): it touches MP_STATE_VM /
// MP_STATE_MAIN_THREAD, which are only valid once mp_init() has run. Call
// with true right after mp_init() and false right after mp_deinit() so a
// Ctrl-C byte arriving before init (or during soft-reset teardown) is just
// queued as a normal byte instead of corrupting uninitialized VM state.
void usb_cdc_set_mp_ready(bool ready);
