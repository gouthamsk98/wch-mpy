# CH592 MicroPython Phase 1 — RAM Diet + machine Module + time

**Date:** 2026-07-16
**Status:** Approved
**Builds on:** [Phase 0 design](2026-07-16-ch592-micropython-port-design.md) — USB CDC REPL, merged to main at `fee59ef`.

## Goal

Give the port a usable hardware API: `machine.Pin`, `machine.UART`, `machine.PWM`, `machine.ADC`, and a working `time` module (sleep + ticks), funded by an up-front RAM diet. All features use the upstream extmod `INCLUDEFILE` framework so the API matches standard MicroPython (samd port is the structural reference).

Out of scope: `Pin.irq` callbacks (Phase 1.5), I2C/SPI, BLE, filesystem/os module.

## Baseline (measured, post-Phase-0)

RAM 24828/26624 B (93.25%), flash 138324 B (30.15%). Full audit:

| Consumer | Bytes | Notes |
|---|---|---|
| GC heap (`heap[]` in main.c) | 16384 | the diet's target |
| C stack | 4096 | untouched — no high-water data yet |
| `.highcode` RAM-resident code | 2320 | vector 146 + USB IRQ 424 + CH59x_sys 688 + ISP583.o 1062 (unavoidable) |
| USB buffers | 768 | `ep0_send_buf` 256 + `rx_ring` 256 + EP0/EP1 buffers 256 |
| `mp_state_ctx` | 436 | fixed interpreter cost |
| `.data` + misc bss | 824 | MP object tables ~600, newlib `impure_data` 96, readline 28 |

## Part 1: RAM diet (first work item)

1. Heap `16*1024` → `14*1024` in `main.c` (**+2048 B**).
2. `ep0_send_buf` 256 → 128 B in `usb_cdc.c` (**+128 B**; largest real payload is the 67 B config descriptor — assert/document the bound).
3. `USB_IRQ_FLAG_NUM` 4 → 8 (**−12 B**; removes the zero-margin event-queue overflow that can strand `Ep1DataINFlag`).
4. Comment the `Ep0Buffer`/EP4 landmine at its definition: `R8_UEP4_1_MOD` declares EP4 TX (window = `Ep0Buffer+64`), so EP4 IN must never be armed while `Ep0Buffer` is 64 B.

Not taken (explicit): `rx_ring` shrink (RX back-pressure already weak), stack shrink (no measurements), ISP583.o eviction (review-confirmed unavoidable via `SetSysClock`).

Expected result: ~3.9 KB free static RAM. Before/after `--print-memory-usage` numbers in the commit message.

## Part 2: Module architecture

Upstream extmod pattern — port implements per-peripheral hook files compiled *into* the extmod scaffolding via `MICROPY_PY_MACHINE*_INCLUDEFILE` defines in `mpconfigport.h`:

```
ports/ch592/modmachine.c     # MICROPY_PY_MACHINE_INCLUDEFILE: reset, freq, idle, unique_id
ports/ch592/machine_pin.c    # Pin type (extmod pin protocol)
ports/ch592/machine_uart.c   # MICROPY_PY_MACHINE_UART_INCLUDEFILE
ports/ch592/machine_pwm.c    # MICROPY_PY_MACHINE_PWM_INCLUDEFILE
ports/ch592/machine_adc.c    # MICROPY_PY_MACHINE_ADC_INCLUDEFILE
ports/ch592/modtime.c        # MICROPY_PY_TIME_INCLUDEFILE
ports/ch592/pins.c / pins.h  # static pin table: "A9"-style names ↔ (port, mask); ADC/PWM capability flags
```

ROM level stays `MICROPY_CONFIG_ROM_LEVEL_MINIMUM`; each feature enabled individually. Where the exact macro/protocol names in v1.28.0 differ from this spec, upstream wins (same drift rule as Phase 0).

## Part 3: time / ticks

- SysTick (RVMSIS `core_riscv`) clocked at 60 MHz; its interrupt increments a `volatile uint32_t` ms counter. Handler in `.text` unless measurement forces `.highcode`.
- `ticks_ms` reads the counter; `ticks_us` derives from the live SysTick counting register + counter (overflow-safe read protocol: read counter, read register, re-read counter).
- `mp_hal_delay_ms` / `time.sleep*` spin on ticks while pumping `usb_cdc_task()` and checking for Ctrl-C (`mp_handle_pending`), so USB and KeyboardInterrupt stay live during sleeps.
- `mp_hal_delay_us` keeps `mDelayuS` for short busy-waits but chunks values > 65535 µs (fixes the reviewer-flagged truncation).
- Static cost: ≤ 16 B.

## Part 4: Peripheral semantics

**Pin** — `Pin("A9")` or `Pin(("A", 9))`; GPIOA PA0–15, GPIOB PB0–23 per the CH592 SFR map; modes `IN`, `OUT`, `OPEN_DRAIN`; pulls `PULL_UP`, `PULL_DOWN`, `None`; `value()/on()/off()`. Pin objects are ROM-table-backed (no per-instance heap allocation for the pin descriptor itself). No `Pin.irq` in Phase 1.

**UART** — `UART(id, baudrate=115200, bits=8, parity=None, stop=1, rxbuf=64, tx=None, rx=None)` for id ∈ {0, 2, 3} (UART1 remains the debug console/REPL mirror — constructing `UART(1)` raises `ValueError`). RX is IRQ-driven into a ring buffer **allocated from the GC heap** (`m_new`) so static RAM stays flat; TX is blocking. Implements the stream protocol (`read`, `readinto`, `write`, `any`, usable with `print(..., file=uart)`). Default pins per the chip's primary mapping; alternate mapping via `tx=`/`rx=` only if the SFR remap supports it, else raise.

**PWM** — `PWM(pin, freq=1000, duty_u16=0)` on the CH59x PWM4–11 block. Hardware constraint surfaced honestly: all eight channels share one clock divider and cycle register, so `freq` is block-global — the first active channel sets it; a conflicting `freq` on a second channel raises `ValueError` (documented). `duty_u16()` maps to the 8-bit hardware duty with rounding. `deinit()` releases the channel; block divider resets when the last channel deinits.

**ADC** — `ADC(pin)` for ADC-capable pins (channels per SFR map, including internal VBAT channel via `ADC(ADC.CORE_VBAT)`-style constant if upstream protocol allows; else pin-only), `read_u16()` single-shot polled, left-scaled from 12-bit hardware. `RoughCalib` run once at first ADC init. No streaming/DMA.

## Part 5: Frozen boot.py

- Makefile gains `FROZEN_MANIFEST ?= manifest.py`; `manifest.py` freezes `modules/boot.py` (initially a comment-only placeholder).
- `main.c` executes frozen `boot.py` (if importable) after `mp_init()`, before the REPL — errors print but don't block the REPL.
- This is the sanctioned path for future Python code: flash-resident, zero RAM for bytecode.

## Part 6: Budgets, gates, verification

- **RAM gate unchanged:** every link ≤ 100% of 26624 B with the 14 KB heap; numbers in every commit message. Expected static adds for all of Phase 1: ~100–300 B.
- **Regression gate:** USB CDC REPL must work after every task — it is the test channel for everything else.
- **Hardware checkpoints** (user at the board, USB REPL as harness):
  - **T:** `time.ticks_ms()` monotonic across ≥ 60 s; `time.sleep(1)` ≈ 1 s wall-clock; Ctrl-C interrupts a `time.sleep(30)`.
  - **P:** LED blink via `machine.Pin` (Poki has PWM-driven LEDs; any GPIO-visible effect counts).
  - **U:** UART3 loopback (TX↔RX jumper): `u.write(b"hello"); u.read(5)` round-trips.
  - **W:** PWM duty sweep visibly changes LED brightness; block-freq conflict raises `ValueError`.
  - **A:** ADC `read_u16()` on a known rail within ±10%; two consecutive reads differ by < 5%.
- Where feasible, run the upstream test-suite subset (`run-tests.py --device /dev/ttyACM0 -d basics`) as a soak test at the end.

## Deferred (tracked, not Phase 1)

- `Pin.irq` (GPIO interrupt plumbing + scheduler integration) — Phase 1.5
- RX back-pressure for USB CDC paste/raw-mode robustness
- I2C / SPI, float support decision, BLE (with its own RAM renegotiation)
