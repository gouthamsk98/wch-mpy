# wch-mpy
claude --resume 509c5dc5-c729-4d45-85b0-d6f4afc67d36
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

26 KB SRAM total: 14 KB MicroPython GC heap + 4 KB C stack + USB/UART buffers and
bss. Current firmware: **RAM 23064 B (86.63%)**, flash 151 KB (33.6%). Every link
prints the memory table (`--print-memory-usage`).

## Using machine

```python
from machine import Pin, UART, PWM, ADC
import time

p = Pin("A4", Pin.IN, Pin.PULL_UP)   # GPIOA/GPIOB, "A0".."B23"
led = Pin("LED", Pin.OUT)             # Poki aliases: LED/STATUS_LED, IR, MOTOR1_A/B,
btn = Pin("B1", Pin.IN, Pin.PULL_UP)  #   MOTOR2_A/B, SERVO1/2, B1/B2 (buttons), C1/C2,
                                      #   D1/D2, ADC1/2, SDA/SCL, MISO/MOSI.
                                      #   NB: button aliases B1/B2 shadow GPIO pins
                                      #   B1/B2 (unbonded); use Pin(17)/Pin(18) for those.
adc = ADC(Pin("A4"))                  # 12-bit, read_u16()
pwm = PWM(Pin("A12"), freq=1000, duty_u16=32768)  # PWMX block: freq shared across channels
u = UART(3)                           # UART 0/2/3 (UART1 is the console); tx=A5 rx=A4 for UART3
time.sleep_ms(100); time.ticks_ms()   # SysTick-backed
```

A frozen `boot.py` (ports/ch592/modules/boot.py) runs at every (soft-)reset.
Diagnostics: a hard fault stores mepc/ra/sp/stack in a reset-surviving black box
(`crash_box` in the map) and auto-resets; read it with `machine.mem32`.

## Status

- [x] Identify target MCU and SDK from reference project
- [x] Define port goals and scope ([design spec](docs/superpowers/specs/2026-07-16-ch592-micropython-port-design.md))
- [x] Phase 0: REPL over native USB CDC — verified on hardware
- [x] Phase 1: `machine` (Pin/UART/PWM/ADC), `time`, frozen `boot.py`, raw REPL — verified on hardware ([spec](docs/superpowers/specs/2026-07-16-ch592-phase1-machine-design.md)); UART loopback still untested (needs a PA5↔PA4 jumper)
- [ ] Phase 1.5 candidates: `Pin.irq`, WS2812/neopixel driver, USB RX back-pressure, I2C/SPI
- [ ] BLE support
