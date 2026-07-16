# CH592 MicroPython Port — Design

**Date:** 2026-07-16
**Status:** Approved

## Goal

A working MicroPython port for the WCH CH592 (CH59x family, QingKe V4C RISC-V, 448 KB flash / 26 KB SRAM), targeting the Poki board. v1 delivers an interactive REPL over UART1 plus a `machine` module covering Pin, UART, PWM, and ADC. BLE, USB, I2C, and SPI are out of scope for v1.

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
│   ├── mphalport.c/.h        # stdin/stdout over UART1, delay/ticks
│   ├── machine_pin.c
│   ├── machine_uart.c
│   ├── machine_pwm.c
│   ├── machine_adc.c
│   ├── modmachine.c
│   └── wch/                  # vendored EVT subset (see below)
└── resources/Poki/           # untouched, reference only (separate git repo)
```

`ports/ch592/wch/` is a **copy** of the needed EVT subset — `startup_CH592.S`, `Link.ld`, `CH592SFR.h`, `CH59x_common.h`, `CH59x_{sys,clk,gpio,uart0..3,pwm,adc}.c/.h`, `RVMSIS/core_riscv.*`, and `libISP592.a` — never a reference into `resources/Poki`. No BLE library, no USB stack, no FreeRTOS in v1.

## Boot flow

`startup_CH592.S` → `main()`:

1. `SetSysClock(CLK_SOURCE_PLL_60MHz)`
2. UART1 init, 115200 8N1 (TX PA9, RX PA8 — the Poki debug header)
3. `mp_stack_set_top()` / `mp_stack_set_limit()`
4. `gc_init(heap, heap + sizeof(heap))` on a static heap array
5. `mp_init()` → `pyexec_friendly_repl()`
6. Ctrl-D soft reset loops back to step 4

Single-threaded superloop, no RTOS — same execution model as `ports/minimal`.

## Memory budget (26 KB SRAM)

| Region | Size | Notes |
|---|---|---|
| C stack | 4 KB | top of RAM; limit registered so overflow raises `RuntimeError` |
| MicroPython GC heap | 16 KB | static array |
| bss/data, UART ring buffers | ~6 KB | watched via `--print-memory-usage` on every link |

Config posture in `mpconfigport.h`:
- `MICROPY_CONFIG_ROM_LEVEL_CORE_FEATURES`
- No float in v1 (`MICROPY_FLOAT_IMPL_NONE`); revisit after RAM behavior is measured
- Compiler enabled (REPL requires it), `MICROPY_ENABLE_GC`
- Frozen-module support (`boot.py`) once the port is stable

## machine module (v1)

- `machine.Pin` — GPIOA/GPIOB via `CH59x_gpio`; in/out, pull-up/down, open-drain; `Pin("A9")`-style string naming
- `machine.UART` — UART0/2/3 (UART1 is the REPL); IRQ-driven RX ring buffer, blocking TX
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
- Test hardware: Poki board, REPL via USB-serial adapter on PA8/PA9

Verification milestones:
1. Firmware links within flash/RAM budget
2. REPL responds on real hardware (`1+1`, echo, Ctrl-D soft reset)
3. `machine.Pin` blinks an LED on the Poki board
4. Upstream `run-tests.py --device` subset over the REPL UART where feasible

## Future work (explicitly not v1)

- BLE bindings to the CH59xBLE stack (forces renegotiating the RAM budget — the BLE blob needs its own `MEM_BUF` heap)
- USB (CDC REPL would remove the USB-serial adapter dependency)
- I2C / SPI
- Float support, frozen application modules
