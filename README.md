# wch-mpy

MicroPython port for the **WCH CH592** — a RISC-V Bluetooth LE microcontroller from WCH's **CH59x family**. The REPL runs over the chip's native USB (CDC-ACM, `/dev/ttyACM*`) with UART1 (TX PA9, 115200) as a debug mirror.

## Target microcontroller

| | |
|---|---|
| Chip | WCH CH592 (CH59x series) |
| Core | QingKe V4C RISC-V (`rv32imac`, ilp32 ABI) |
| Flash | 448 KB code flash |
| RAM | 26 KB SRAM |
| System clock | 60 MHz (PLL) |
| Wireless | Bluetooth LE (WCH CH59x BLE stack) |
| Peripherals | 4× UART, SPI, I2C, ADC, PWM, timers, GPIO, USB 2.0 full-speed device/host, LCD driver, RTC |

## Building & flashing

Requires the WCH-patched xPack RISC-V GCC 12 (expected via the `tools/riscv-gcc`
symlink → your local install) and [`wchisp`](https://github.com/ch32-rs/wchisp).

    git submodule update --init micropython
    cd ports/ch592
    make            # builds build/firmware.elf (watch the RAM usage table)
    make flash      # board must be in WCH ISP bootloader mode (hold BOOT, plug USB)
    picocom -b 115200 /dev/ttyACM0

## Repository layout

- `ports/ch592/` — the MicroPython port (out-of-tree; builds against the `micropython/` submodule). `ports/ch592/wch/` holds the vendored WCH EVT SDK subset.
- `micropython/` — MicroPython v1.28.0 (git submodule).
- `docs/superpowers/` — design spec and implementation plans.
- `resources/Poki/` — reference firmware for the CH592/Poki board (untracked; hardware/SDK reference only).

## Memory budget

26 KB SRAM total: 16 KB MicroPython GC heap + 4 KB C stack + USB/UART buffers and
bss. Current firmware: **RAM 24828 B (93.25%)**, flash 138 KB (30%). Every link
prints the memory table (`--print-memory-usage`).

## Status

- [x] Identify target MCU and SDK from reference project
- [x] Define port goals and scope ([design spec](docs/superpowers/specs/2026-07-16-ch592-micropython-port-design.md))
- [x] Phase 0: REPL over native USB CDC — verified on hardware
- [ ] Phase 1: peripheral bindings (`machine.Pin`, `machine.UART`, PWM, ADC), time/ticks, frozen `boot.py`
- [ ] BLE support
