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

26 KB SRAM total: linker-derived GC heap (everything between static data and the
4 KB C stack — currently ~17.5 KB, `gc.mem_free()` ≈ 16960 after boot) with a
16 KB floor asserted at link time. Flash ~157 KB (35%). Every link prints the
memory table (`--print-memory-usage`).

## Using machine

```python
from machine import Pin, UART, PWM, ADC, I2C
import time, gc

p = Pin("A4", Pin.IN, Pin.PULL_UP)   # GPIOA/GPIOB, "A0".."B23"
led = Pin("LED", Pin.OUT)             # Poki aliases: LED/STATUS_LED, IR, MOTOR1_A/B,
btn = Pin("B1", Pin.IN, Pin.PULL_UP)  #   MOTOR2_A/B, SERVO1/2, B1/B2 (buttons), C1/C2,
                                      #   D1/D2, ADC1/2, SDA/SCL, MISO/MOSI.
                                      #   NB: button aliases B1/B2 shadow GPIO pins
                                      #   B1/B2 (unbonded); use Pin(17)/Pin(18) for those.
adc = ADC(Pin("A4"))                  # 12-bit, read_u16()
pwm = PWM(Pin("A12"), freq=1000, duty_u16=32768)  # 4-235294 Hz; freq shared across the block
pwm.deinit()                          # release the block before switching frequency
servo = PWM(Pin("SERVO1"), freq=50, duty_u16=4915)  # 16-bit mode: 1.5 ms pulse, us-exact
i2c = I2C(0)                          # hardware I2C, SDA=B14/SCL=B15, 100/400 kHz
i2c.scan()                            # probe the bus (OSError(19) = no device, expected)
u = UART(3)                           # UART 0/2/3 (UART1 is the console); UART0 also has
                                      #   alt pins tx=A14/rx=A15 (the T/SI + R/SO headers)
time.sleep_ms(100); time.ticks_ms()   # SysTick-backed
gc.mem_free()                         # ~16960 after boot (17.9 KB linker-derived heap)
```

A frozen `boot.py` (ports/ch592/modules/boot.py) runs at every (soft-)reset.
Diagnostics: a hard fault stores mepc/ra/sp/stack in a reset-surviving black box
(`crash_box` in the map) and auto-resets; read it with `machine.mem32`.

## Verified on real silicon

Every peripheral is regression-tested electrically with a logic analyzer
(`scripts/la/run_all.py`, see [scripts/la/WIRING.md](scripts/la/WIRING.md)).
Captured from a live board:

![PWM and servo waveforms](docs/waveforms/pwm_servo.png)
*1 kHz PWM (999 µs / 50.15% measured) and 16-bit servo mode — pulses measure
1500.00 / 1000.00 / 2000.00 µs, exact to the analyzer's resolution.*

![I2C, UART and WS2812 waveforms](docs/waveforms/i2c_uart_ws2812.png)
*Hardware I2C scan at 100 kHz, UART stream (102/102 bytes recovered by
sigrok's decoder), and a WS2812 frame clocked out via SPI0.*

## Status

- [x] Identify target MCU and SDK from reference project
- [x] Define port goals and scope ([design spec](docs/superpowers/specs/2026-07-16-ch592-micropython-port-design.md))
- [x] Phase 0: REPL over native USB CDC — verified on hardware
- [x] Phase 1: `machine` (Pin/UART/PWM/ADC), `time`, frozen `boot.py`, raw REPL — verified on hardware ([spec](docs/superpowers/specs/2026-07-16-ch592-phase1-machine-design.md))
- [x] Phase 2: linker-derived heap (~17.9 KB, 16 KB link-asserted floor), servo PWM (4–235294 Hz, µs-exact), hardware `I2C(0)`, `gc` module, logic-analyzer test rig (`scripts/la/`, suite green on hardware) — ([spec](docs/superpowers/specs/2026-07-18-ch592-phase2-design.md))
- [ ] Backlog: `Pin.irq`, WS2812/neopixel driver, USB RX back-pressure, SPI, I2C data-read verification vs a real device, I2C bus recovery
- [ ] BLE support
