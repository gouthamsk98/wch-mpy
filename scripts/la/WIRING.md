# CH592 Logic-Analyzer Rig -- Wiring Card

One-page reference for wiring the fx2lafw-compatible 8-channel USB logic
analyzer (`lsusb` 0925:3881) to the Poki/CH592 board for `scripts/la/*`.
Print this page and keep it at the bench.

## Channel map

| LA channel | Board pin | Signal                       |
|------------|-----------|-------------------------------|
| CH0 (D0)   | A12       | PWM (8-bit test)               |
| CH1 (D1)   | A13       | SERVO1 / PWM (16-bit servo test)|
| CH2 (D2)   | B14       | I2C SDA                        |
| CH3 (D3)   | B15       | I2C SCL                        |
| CH4 (D4)   | A5        | UART3 TX                       |
| CH5 (D5)   | A4        | spare / RX                     |
| CH6 (D6)   | A14       | WS2812 data                    |
| GND        | GND       | common ground -- connect first |

Connect GND before any signal channel. Leave unused LA channels (D7)
unconnected.

## sigrok / udev setup (one-time, per host)

The fx2lafw driver needs unprivileged USB access to the analyzer:

1. Install the udev rule (ships with sigrok, or use the project's copy):
   `/etc/udev/rules.d/60-libsigrok.rules`. Reload rules:
   ```
   sudo udevadm control --reload-rules && sudo udevadm trigger
   ```
2. Add your user to the `plugdev` group (the rule grants that group
   access), then log out/in (or `newgrp plugdev`) for it to take effect:
   ```
   sudo usermod -aG plugdev "$USER"
   ```
3. Unplug/replug the analyzer after both steps.

## Readiness check

Before running any `scripts/la/*` script, confirm the analyzer is visible:

```
sigrok-cli --driver fx2lafw --scan
```

Expected output lists a `fx2lafw` device (e.g.
`fx2lafw-compatible with 8 channels: D0 D1 D2 D3 D4 D5 D6 D7`). If instead
you see `LIBUSB_ERROR_ACCESS`, the udev/`plugdev` step above has not taken
effect yet (a stale group membership in the current shell is the most
common cause -- open a fresh terminal/login and retry).

## Board side

Flash the phase-2 firmware first (`hold BOOT, replug, make flash`), then
confirm the REPL answers and `gc.mem_free() >= 16000` before wiring/running
any LA test -- this hardware-confirms the phase-1/2 heap baseline.
