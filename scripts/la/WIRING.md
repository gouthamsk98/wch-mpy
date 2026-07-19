# CH592 Logic-Analyzer Rig -- Wiring Card

One-page reference for wiring the fx2lafw-compatible 8-channel USB logic
analyzer (`lsusb` 0925:3881) to the Poki/CH592 board for `scripts/la/*`.
Print this page and keep it at the bench.

The board only breaks out labeled connector headers (see silkscreen) --
there is no direct header access to every chip pin. The map below gives
both the silkscreen label a tester reads off the board AND the underlying
chip pin the firmware/code refers to.

## Channel map

| LA channel | Silkscreen label  | Chip pin | Signal                             |
|------------|-------------------|----------|-------------------------------------|
| D1 (wire "CH2") | S1 (signal pin) | A13 | SERVO1 / PWM (16-bit servo test)    |
| D2 (wire "CH3") | SDA             | B14 | I2C SDA                             |
| D3 (wire "CH4") | SCL             | B15 | I2C SCL                             |
| D5 (wire "CH6") | T/SI            | A14 | UART0-alt TX test + WS2812/SPI MOSI |
| D6 (wire "CH7") | S2 (signal pin) | B4  | PWM (8-bit test)                    |
| GND             | any `-` pin     | GND | common ground -- connect first      |

Notes from the live bring-up (2026-07-19):
- Analyzer jumper wires are silkscreened CH1..CH8 = sigrok D0..D7 (off by one).
- The wires labeled CH1 and CH5 on this bench's analyzer were found dead —
  retired; their functions moved to the CH7 wire (D6) and the shared T/SI
  channel respectively.
- The C2/A7 header never showed signals at this bench despite two wires and
  the pin working via UART repr — unresolved; UART verification moved to
  UART0's SFR-alternate TX on A14 (T/SI), which shares the WS2812 channel
  (tests run sequentially and clean up after themselves).
- AIN1/AIN2 are analog-conditioned and never pass digital edges — do not
  use them for digital tests.
- Run `python3 scripts/la/check_wiring.py` after any re-wiring; it toggles
  each mapped pin and verifies the edges land on the right channel.

Notes:
- **S1/S2 and AIN1/AIN2 are 3-pin `(-, +, signal)` groups** -- probe the
  *signal* pin of each group (not the `-`/`+` power pins).
- **C2 = UART2 TX, not UART3.** The original plan assumed UART3 on A5, but
  a photo of the physical board (`resources/poki.jpeg`) confirms A5 is the
  onboard status LED and is not broken out to any header. `C1` (chip pin
  A6) is UART2 RX, if a test ever needs it; not used by the current suite.
- Channel numbering above is contiguous (CH0-CH5); there is no CH6 in the
  current plan (the WS2812 channel moved down to CH5 once the UART test
  moved off the old CH4/A5 assignment).
- Connect GND before any signal channel. Leave unused LA channels
  (D6, D7) unconnected.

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

> **Why not AIN1/AIN2?** The analog connectors are conditioned (divider/buffer)
> and do not pass 3.3 V digital edges to the header — verified empirically:
> toggling A12/B0 shows no edges on any channel. Use S2 (B4) for digital PWM.
