# Poki MicroPython — Example Programs

Copy-paste examples for the Poki board. Companion to the
[manual test guide](manual-test-guide.md), which covers setup and terminals.

> **Paste limit (read first):** the board's USB receive buffer is 256 bytes, so
> pasting more than ~200 characters in one go can silently drop characters.
> For every multi-line example here: press **Ctrl-E** first (paste mode),
> paste **one block at a time**, then **Ctrl-D** to run. For the longer
> examples (marked ⚠️), prefer `mpremote run file.py` from your PC — it has
> flow control and no size limit. If an example behaves strangely after a
> paste, assume a dropped character: soft-reset with Ctrl-D and re-paste in
> smaller pieces.

> **Build notes:** this firmware has **no floating point** (use integer math —
> `time.sleep_ms(500)` not `time.sleep(0.5)`), no f-strings (use `%` or `+`),
> and no `random` module (examples use `time.ticks_us()` for pseudo-randomness).
> `input()`, `enumerate()`, and `gc` (`gc.mem_free()`) are available.

## Board aliases

Named pins from the Poki pin map — use these instead of raw pin numbers:

| Alias | Pin | Notes |
|---|---|---|
| `LED`, `STATUS_LED` | A5 | status LED (shared with UART3 TX) |
| `B1`, `B2` | A8, B23 | push buttons (B1 shares the debug-console RX) |
| `SERVO1`, `SERVO2` | A13, B4 | PWM-capable |
| `MOTOR1_A`, `MOTOR1_B` | A9, A11 | PWM-capable (TMR0/TMR2); A9 shares debug-console TX |
| `MOTOR2_A`, `MOTOR2_B` | B7, B6 | both PWM-capable |
| `ADC1`, `ADC2` | A12, B0 | ADC-capable connectors |
| `IR` | A10 | IR receiver; also PWM-capable (TMR1) — using PWM here while reading IR input doesn't make sense; not enforced |
| `C1`, `C2`, `D1`, `D2` | A6, A7, B13, A4 | general connectors |
| `SDA`, `SCL` | B14, B15 | hardware `I2C(0)` (100 kHz default, 400 kHz max) |
| `MISO`, `MOSI` | A15, A14 | SPI pads; MOSI feeds the WS2812 strip |

```python
from machine import Pin
print(Pin("LED"), Pin("B1"), Pin("SERVO1"))   # aliases resolve to real pins
```

## 1. Blink the status LED

```python
from machine import Pin
import time
led = Pin("LED", Pin.OUT)
while True:
    led.value(not led.value())
    time.sleep_ms(500)
```
Ctrl-C stops it (LED may stay on — `led.off()` to clear).

## 2. SOS morse blinker

```python
from machine import Pin
import time
led = Pin("LED", Pin.OUT)

def flash(ms):
    led.on(); time.sleep_ms(ms); led.off(); time.sleep_ms(200)

for _ in range(3):
    for ms in (150, 150, 150, 500, 500, 500, 150, 150, 150):
        flash(ms)
    time.sleep_ms(1000)
```

## 3. Read the buttons

```python
from machine import Pin
b1 = Pin("B1", Pin.IN, Pin.PULL_UP)
b2 = Pin("B2", Pin.IN, Pin.PULL_UP)
print("B1 pressed:", b1.value() == 0, "| B2 pressed:", b2.value() == 0)
```

## 4. LED follows button (hold B1 to light)

```python
from machine import Pin
import time
led = Pin("LED", Pin.OUT)
b1 = Pin("B1", Pin.IN, Pin.PULL_UP)
while True:
    led.value(0 if b1.value() else 1)
    time.sleep_ms(20)
```

## 5. Button press counter (with debounce)

```python
from machine import Pin
import time
b1 = Pin("B1", Pin.IN, Pin.PULL_UP)
count = 0
last = 1
while True:
    v = b1.value()
    if last == 1 and v == 0:      # falling edge = press
        count += 1
        print("presses:", count)
        time.sleep_ms(30)          # debounce
    last = v
    time.sleep_ms(10)
```

## 6. User input: blink N times ⚠️

Type answers in the terminal when prompted.

```python
from machine import Pin
import time
led = Pin("LED", Pin.OUT)
name = input("your name? ")
n = int(input("how many blinks? "))
print("ok " + name + ", blinking " + str(n) + "x")
for _ in range(n):
    led.on(); time.sleep_ms(200)
    led.off(); time.sleep_ms(200)
```

## 7. Reaction-time game ⚠️

LED lights after a random-ish delay — press **B1** as fast as you can.

```python
from machine import Pin
import time
led = Pin("LED", Pin.OUT)
b1 = Pin("B1", Pin.IN, Pin.PULL_UP)
print("get ready...")
led.off()
time.sleep_ms(1000 + time.ticks_us() % 2000)   # pseudo-random 1-3 s
led.on()
t0 = time.ticks_ms()
while b1.value():
    pass
print("reaction:", time.ticks_diff(time.ticks_ms(), t0), "ms")
led.off()
```

## 8. Live ADC readout (millivolts, integer math)

Reads the ADC1 connector twice a second; Ctrl-C stops.

```python
from machine import Pin, ADC
import time
adc = ADC(Pin("ADC1"))
while True:
    raw = adc.read_u16()
    print("raw:", raw, "=", raw * 3300 // 65535, "mV")
    time.sleep_ms(500)
```

## 9. Servo sweep

Hobby servos need a 50 Hz PWM signal (20 ms period) with the pulse width
somewhere in roughly 1.0-2.0 ms encoding the target angle. The PWM driver's
16-bit cycle mode reaches down to 4 Hz, so 50 Hz just works — pass
`freq=50` and a `duty_u16` computed from the desired pulse width in
microseconds: `duty_u16 = pulse_us * 65535 // 20000` (20000 = the 20 ms
period in microseconds). 1.5 ms (neutral/center for most servos) is
`1500 * 65535 // 20000` = `4915`.

```python
from machine import Pin, PWM
import time

PERIOD_US = 20000  # 20 ms = 50 Hz

def pulse_duty(pulse_us):
    return pulse_us * 65535 // PERIOD_US

servo = PWM(Pin("SERVO1"), freq=50, duty_u16=pulse_duty(1500))
time.sleep_ms(500)

# Sweep the pulse width 1.0 ms -> 2.0 ms and back, 50 us at a time.
while True:
    for pulse_us in range(1000, 2001, 50):
        servo.duty_u16(pulse_duty(pulse_us))
        time.sleep_ms(20)
    for pulse_us in range(2000, 999, -50):
        servo.duty_u16(pulse_duty(pulse_us))
        time.sleep_ms(20)
```

Only `SERVO1`/`SERVO2` and the PWM-capable pins wired to CH_PWM4-CH_PWM9
support 16-bit/servo-range frequencies (below 922 Hz) — see
[manual test guide §8](manual-test-guide.md) for the full range and the
two pins that don't.

## 9b. I2C scan / OLED probe

Hardware I2C on the SDA/SCL header pins (B14/B15). With nothing on the bus,
`scan()` returns `[]`; with a device (e.g. an SSD1306 OLED) it returns the
address(es).

```python
from machine import I2C
i2c = I2C(0)                 # SDA=B14, SCL=B15, 100 kHz (freq=400000 for fast mode)
print(i2c.scan())            # e.g. [60] if an SSD1306 (0x3C) is connected
```

Reading/writing a device register (device required):

```python
i2c.writeto(0x3C, b"\x00\xaf")            # SSD1306: command 0xAF = display on
data = i2c.readfrom_mem(0x3C, 0x00, 1)     # read 1 byte from register 0
```

Errors are Pythonic: no device at the address raises `OSError(19)` (ENODEV);
a stuck bus raises `OSError(110)` (ETIMEDOUT) within ~50 ms.

## 10. Motor 2 speed ramp ⚠️

**Safety: the motor will spin.** Secure the robot/wheels first. Uses MOTOR2
(both pins PWM-capable). One direction only in this example.

```python
from machine import Pin, PWM
import time
fwd = PWM(Pin("MOTOR2_A"), freq=1000, duty_u16=0)
rev = Pin("MOTOR2_B", Pin.OUT)
rev.off()                          # keep reverse side low
for d in range(0, 65536, 4096):    # ramp up
    fwd.duty_u16(d)
    time.sleep_ms(150)
fwd.duty_u16(0)
fwd.deinit()
```
Motor1 (`MOTOR1_A`/`MOTOR1_B`, pins A9/A11) now supports the same
`machine.PWM` API via the CH592's separate TMR0/TMR2 hardware — swap
`MOTOR2_A`/`MOTOR2_B` for `MOTOR1_A`/`MOTOR1_B` in the example above and it
works identically, with one difference: Motor1's two pins are on
*independent* PWM channels (no shared-block frequency), so each can run at
its own frequency with no `ValueError`. Note A9 is shared with the debug
console TX, so expect console noise while driving it.

## 11. IR receiver raw level

Point a TV remote at the board and hold a button — the line toggles.

```python
from machine import Pin
import time
ir = Pin("IR", Pin.IN)
for _ in range(50):
    print(ir.value(), end="")
    time.sleep_ms(20)
print()
```

## 12. UART3 loopback echo (jumper A5↔A4)

Needs a jumper wire between the A5 and A4 pads. Note: A5 is also the status
LED, which will flicker with traffic — that's normal.

```python
from machine import UART
import time
u = UART(3)
u.write(b"poki says hi")
time.sleep_ms(50)
print(u.read())
u.deinit()
```
Expected: `b'poki says hi'`

## 13. Stopwatch (B1 = start/stop)

```python
from machine import Pin
import time
b1 = Pin("B1", Pin.IN, Pin.PULL_UP)

def wait_press():
    while b1.value(): time.sleep_ms(5)
    while not b1.value(): time.sleep_ms(5)   # wait release

print("press B1 to start")
wait_press()
t0 = time.ticks_ms()
print("running... press B1 to stop")
wait_press()
ms = time.ticks_diff(time.ticks_ms(), t0)
print("elapsed:", ms // 1000, "s", ms % 1000, "ms")
```

## Running whole files instead of pasting

From your PC, with the terminal closed:

```bash
pip install mpremote
mpremote run examples/reaction.py    # runs a local file on the board
mpremote exec "print(1+1)"           # one-liners
```
