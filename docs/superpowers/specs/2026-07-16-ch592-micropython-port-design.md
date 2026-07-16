# CH592 MicroPython Port — Design

**Date:** 2026-07-16
**Status:** Approved

## Goal

A working MicroPython port for the WCH CH592 (CH59x family, QingKe V4C RISC-V, 448 KB flash / 26 KB SRAM), targeting the Poki board. The REPL runs over the chip's **native USB CDC-ACM** (`/dev/ttyACM*`, no adapter needed), adapted from Poki's proven `usb.c` implementation. BLE, I2C, and SPI are out of scope for v1.

## Phasing

- **Phase 0 — communication proof:** minimal port (`ports/minimal`-level) that boots, enumerates as a USB CDC serial device, and answers simple REPL commands (`1+1`, `print("hi")`) over USB. UART1 (PA9 TX) is brought up first as the debug/fault console so USB bring-up itself can be debugged.
- **Phase 1 — full v1:** the `machine` module (Pin, UART, PWM, ADC), time/ticks, soft reset, frozen `boot.py`.

## Approach

Graft MicroPython's `ports/minimal` skeleton onto the WCH EVT SDK (StdPeriphDriver), the same HAL Poki's firmware uses. Reference material: the official porting guide, openwch's CH32V307 MicroPython port (RISC-V startup/glue), and MicroPython's ESP32-C3 port (RV32 specifics).

Rejected alternatives:
- **Bare-register port** (bare-arm style): smaller output but re-derives undocumented init sequences from SPL source; flash savings are worthless against 448 KB.
- **Adapting the CH32V307 port wholesale**: different peripheral family, 10× the RAM, based on an old MicroPython; useful as reference only.

## Repo layout

```
wch-mpy/
├── micropython/              # git submodule, pinned to the latest stable release tag at implementation time
├── ports/ch592/              # the port (out-of-tree, MPTOP → ../../micropython)
│   ├── Makefile
│   ├── mpconfigport.h
│   ├── main.c                # clock init, heap/stack setup, REPL loop
│   ├── mphalport.c/.h        # stdin/stdout over USB CDC, delay/ticks
│   ├── usb_cdc.c/.h          # CDC-ACM device, stripped/adapted from Poki main/usb.c
│   ├── machine_pin.c
│   ├── machine_uart.c
│   ├── machine_pwm.c
│   ├── machine_adc.c
│   ├── modmachine.c
│   └── wch/                  # vendored EVT subset (see below)
└── resources/Poki/           # untouched, reference only (separate git repo)
```

`ports/ch592/wch/` is a **copy** of the needed EVT subset — `startup_CH592.S`, `Link.ld`, `CH592SFR.h`, `CH59x_common.h`, `CH59x_{sys,clk,gpio,uart0..3,pwm,adc,usbdev}.c/.h`, `RVMSIS/core_riscv.*`, and `libISP592.a` — never a reference into `resources/Poki`. No BLE library, no FreeRTOS in v1. The CDC-ACM device code (`usb_cdc.c`) is adapted from Poki's `main/usb.c` (CDC mode only; its vendor mode and UART-bridge logic are dropped).

## Boot flow

`startup_CH592.S` → `main()`:

1. `SetSysClock(CLK_SOURCE_PLL_60MHz)`
2. UART1 init, 115200 8N1 (TX PA9 — debug/fault console)
3. USB CDC-ACM init (device enumerates; REPL stdin/stdout bind to the CDC endpoints via IRQ-fed ring buffers)
4. `mp_stack_set_top()` / `mp_stack_set_limit()`
5. `gc_init(heap, heap + sizeof(heap))` on a static heap array
6. `mp_init()` → `pyexec_friendly_repl()`
7. Ctrl-D soft reset loops back to step 5 (USB stays enumerated)

Single-threaded superloop, no RTOS — same execution model as `ports/minimal`. USB is serviced from its interrupt handler, so the REPL blocks on the CDC RX ring buffer without polling loops.

## Memory budget (26 KB SRAM)

| Region | Size | Notes |
|---|---|---|
| C stack | 4 KB | top of RAM; limit registered so overflow raises `RuntimeError` |
| MicroPython GC heap | 16 KB | static array; shrink to 14 KB if USB buffers push bss over budget |
| bss/data, USB endpoint + CDC ring buffers, UART buffers | ~6 KB | USB needs ~1 KB (EP0/EP1 DMA buffers + rings); watched via `--print-memory-usage` on every link |

Config posture in `mpconfigport.h`:
- `MICROPY_CONFIG_ROM_LEVEL_CORE_FEATURES`
- No float in v1 (`MICROPY_FLOAT_IMPL_NONE`); revisit after RAM behavior is measured
- Compiler enabled (REPL requires it), `MICROPY_ENABLE_GC`
- Frozen-module support (`boot.py`) once the port is stable

## machine module (v1)

- `machine.Pin` — GPIOA/GPIOB via `CH59x_gpio`; in/out, pull-up/down, open-drain; `Pin("A9")`-style string naming
- `machine.UART` — UART0/2/3 (UART1 stays the debug console); IRQ-driven RX ring buffer, blocking TX
- `machine.PWM` — CH59x PWM channels; `freq()` / `duty_u16()`
- `machine.ADC` — `read_u16()` via `CH59x_adc`
- `machine.reset()`; `time.sleep/sleep_ms/sleep_us` and `time.ticks_ms/ticks_us/ticks_diff` driven by SysTick at 60 MHz

## Error handling

- NLR: upstream `py/nlrrv32.c` (native RV32 support); fallback `MICROPY_NLR_SETJMP` if it misbehaves — verify against the pinned submodule during bring-up
- Hard fault / unhandled IRQ handlers print the fault PC over UART1 and spin — no silent lockups
- Heap exhaustion surfaces as normal Python `MemoryError`

## Build, flash, test

- Toolchain: existing `/opt/gcc-riscv/RISC-V_Embedded_GCC12` (`riscv-none-elf`), `-march=rv32imac -mabi=ilp32`, same flags as the Poki Makefile
- `make` in `ports/ch592`; `make flash` → `wchisp flash build/firmware.elf` (USB ISP bootloader)
- Test hardware: Poki board over its own USB cable (CDC REPL); optional USB-serial adapter on PA9 for the debug console

Verification milestones (phase 0 = 1–3, phase 1 = 4–5):
1. Firmware links within flash/RAM budget
2. Board enumerates as a CDC serial device (`/dev/ttyACM*`)
3. REPL answers simple commands over USB (`1+1`, `print("hi")`, echo, Ctrl-D soft reset)
4. `machine.Pin` blinks an LED on the Poki board
5. Upstream `run-tests.py --device` subset over the CDC REPL where feasible

## Future work (explicitly not v1)

- BLE bindings to the CH59xBLE stack (forces renegotiating the RAM budget — the BLE blob needs its own `MEM_BUF` heap)
- I2C / SPI
- Float support, frozen application modules
