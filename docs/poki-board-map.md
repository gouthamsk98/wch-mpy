# Poki Board Connector Map

Derived from the board photo (`resources/poki.jpeg`) and the component pin
map (`resources/poki_pin_map.png`); header behavior verified electrically
with a logic analyzer (2026-07-19).

## Connectors (silkscreen → chip pin)

| Silkscreen | Chip pin | MicroPython alias | Notes |
|---|---|---|---|
| S1 (- + S1) | A13 | `Pin("SERVO1")` | servo header; PWM-capable (16-bit servo mode verified: 1.0/1.5/2.0 ms exact) |
| S2 (S2 + -) | B4 | `Pin("SERVO2")` | servo header; PWM-capable |
| AIN1 (- + AIN1) | A12 | `Pin("ADC1")` | **analog-conditioned** — does not pass digital edges to the header |
| AIN2 (- + AIN2) | B0 | `Pin("ADC2")` | analog-conditioned, same as AIN1 |
| SCL | B15 | `Pin("SCL")` | hardware I2C(0) clock (100 kHz verified) |
| SDA | B14 | `Pin("SDA")` | hardware I2C(0) data |
| C1 | A6 | `Pin("C1")` | also UART2 default RX |
| C2 | A7 | `Pin("C2")` | also UART2 default TX (header unprobeable at our bench — see WIRING.md) |
| B1 | A8 | `Pin("B1")` | button; shares UART1 debug-console RX |
| B2 | B23 | `Pin("B2")` | button |
| D1 | B13 | `Pin("D1")` | |
| D2 | A4 | `Pin("D2")` | also UART3 default RX |
| T/SI | A14 | `Pin("MOSI")` | SPI MOSI, WS2812 strip data, UART0 **alternate** TX (verified) |
| R/SO | A15 | `Pin("MISO")` | SPI MISO, UART0 alternate RX |
| M1 | A9/A11 | `Pin("MOTOR1_A"/"MOTOR1_B")` | PWM-capable (TMR0/TMR2); A9 shares UART1 debug-console TX |
| M2 | B7/B6 | `Pin("MOTOR2_A"/"MOTOR2_B")` | also UART0 default TX/…; PWM-capable |
| +5V / +3.3V / − | — | — | power rails / ground |
| PWR / SW0 | — | — | power + boot buttons (top) |

Onboard: status LED = A5 (`Pin("LED")`, shared with UART3 default TX),
WS2812 strip on A14, IR receiver on A10 (`Pin("IR")`; also PWM-capable via TMR1 — using PWM here while reading IR input doesn't make sense; not enforced).
