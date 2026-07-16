#pragma once
#include <stdbool.h>
#include <stddef.h>

void usb_cdc_init(void);
void usb_cdc_task(void);
int usb_cdc_rx_get(void);
bool usb_cdc_connected(void);
size_t usb_cdc_write(const char *buf, size_t len);
