# wch-mpy

MicroPython port for the **WCH CH592** — a RISC-V Bluetooth LE microcontroller from WCH's **CH59x family**.

> 🚧 Early stage. Goals and scope are still being defined.

## Target microcontroller

| | |
|---|---|
| Chip | WCH CH592 (CH59x series) |
| Core | QingKe V4C RISC-V (`rv32imac`, ilp32 ABI) |
| Flash | 448 KB code flash |
| RAM | 26 KB SRAM |
| System clock | 60 MHz (PLL, as configured in the reference SDK) |
| Wireless | Bluetooth LE (WCH CH59x BLE stack) |
| Peripherals | 4× UART, SPI, I2C, ADC, PWM, timers, GPIO, USB 2.0 full-speed device/host, LCD driver, RTC |

## Repository layout

- `resources/Poki/` — reference firmware project for the CH592, including the WCH SDK (`StdPeriphDriver`, BLE stack, `RVMSIS`, startup code, and linker script). Used as the hardware/SDK reference for the port.

## Toolchain

The reference project builds with:

- **Compiler:** RISC-V embedded GCC (`riscv-none-elf`), `-march=rv32imac -mabi=ilp32`
- **Flashing:** [`wchisp`](https://github.com/ch32-rs/wchisp) over the chip's USB ISP bootloader

## Status

- [x] Identify target MCU and SDK from reference project
- [ ] Define port goals and scope
- [ ] Bring up MicroPython minimal port (REPL over UART)
- [ ] Peripheral bindings (`machine.Pin`, `machine.UART`, …)
- [ ] BLE support
