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
> `input()`, `enumerate()`, and `gc` (`gc.mem_free()`) are available. `max()`
> and `min()` are **not** available (ROM level below `CORE_FEATURES`) — clamp
> with explicit `if`/`elif` instead.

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

## 10. Motor 1 — bidirectional speed control ⚠️

**Safety: the motor will spin.** Secure the robot/wheels first. Uses
`MOTOR1_A`/`MOTOR1_B` (A9/A11), driven by the CH592's TMR0/TMR2 hardware —
two fully **independent** PWM channels, no shared-block frequency
restriction between them. Pattern: whichever side is driving gets a duty,
the other side is held at `duty_u16(0)` (steady low) — never both sides
active at once. Note A9 is shared with the debug console TX, so expect
console noise while driving it. One-way trade-off: once `MOTOR1_A` has
been used, the *secondary* UART1 console echo on that pin goes silent for
the rest of the session (a hardware side effect of how `deinit()` holds
the pin low — see `machine_pwm.c`'s TMR0 branch) — this doesn't affect the
USB-serial REPL you're using right now, which is a separate channel.

```python
from machine import Pin, PWM
import time

m1_fwd = PWM(Pin("MOTOR1_A"), freq=1000, duty_u16=0)
m1_rev = PWM(Pin("MOTOR1_B"), freq=1000, duty_u16=0)

def motor1_speed(speed):
    """speed: -65535 (full reverse) .. 65535 (full forward); 0 = stop."""
    if speed < -65535:
        speed = -65535
    elif speed > 65535:
        speed = 65535
    if speed >= 0:
        m1_rev.duty_u16(0)
        m1_fwd.duty_u16(speed)
    else:
        m1_fwd.duty_u16(0)
        m1_rev.duty_u16(-speed)

for s in range(0, 65536, 8192):     # ramp forward
    motor1_speed(s)
    time.sleep_ms(150)
motor1_speed(0)
time.sleep_ms(300)
for s in range(0, 65536, 8192):     # ramp reverse
    motor1_speed(-s)
    time.sleep_ms(150)
motor1_speed(0)

m1_fwd.deinit()
m1_rev.deinit()
```

## 10b. Motor 2 — bidirectional speed control ⚠️

Same pattern on `MOTOR2_A`/`MOTOR2_B` (B7/B6), the CH592's PWMX block. Unlike
Motor1, these two channels **share one clock** — that's fine here since both
are constructed at the same `freq=1000`; requesting *different* frequencies
on `m2_fwd` and `m2_rev` at the same time would raise `ValueError` (see the
[servo example](#9-servo-sweep) for the shared-frequency rule).

```python
from machine import Pin, PWM
import time

m2_fwd = PWM(Pin("MOTOR2_A"), freq=1000, duty_u16=0)
m2_rev = PWM(Pin("MOTOR2_B"), freq=1000, duty_u16=0)

def motor2_speed(speed):
    """speed: -65535 (full reverse) .. 65535 (full forward); 0 = stop."""
    if speed < -65535:
        speed = -65535
    elif speed > 65535:
        speed = 65535
    if speed >= 0:
        m2_rev.duty_u16(0)
        m2_fwd.duty_u16(speed)
    else:
        m2_fwd.duty_u16(0)
        m2_rev.duty_u16(-speed)

for s in range(0, 65536, 8192):     # ramp forward
    motor2_speed(s)
    time.sleep_ms(150)
motor2_speed(0)
time.sleep_ms(300)
for s in range(0, 65536, 8192):     # ramp reverse
    motor2_speed(-s)
    time.sleep_ms(150)
motor2_speed(0)

m2_fwd.deinit()
m2_rev.deinit()
```

## 10c. Both motors — two-wheel differential-drive project ⚠️

**Safety: the robot will move.** Give it clear space on the floor. Combines
10 and 10b into forward/backward/turn/stop for a simple two-wheel rover —
Motor1 (independent TMR channels) as the left wheel, Motor2 (shared-block
PWMX channels, both at the same `freq`) as the right wheel; the two motors
never interact since they're on entirely different hardware peripherals.

```python
from machine import Pin, PWM
import time

FREQ = 1000
left_fwd  = PWM(Pin("MOTOR1_A"), freq=FREQ, duty_u16=0)   # left wheel  (TMR0)
left_rev  = PWM(Pin("MOTOR1_B"), freq=FREQ, duty_u16=0)   # left wheel  (TMR2)
right_fwd = PWM(Pin("MOTOR2_A"), freq=FREQ, duty_u16=0)   # right wheel (PWMX)
right_rev = PWM(Pin("MOTOR2_B"), freq=FREQ, duty_u16=0)   # right wheel (PWMX, same block as right_fwd)

def _drive(fwd_pwm, rev_pwm, speed):
    if speed < -65535:
        speed = -65535
    elif speed > 65535:
        speed = 65535
    if speed >= 0:
        rev_pwm.duty_u16(0)
        fwd_pwm.duty_u16(speed)
    else:
        fwd_pwm.duty_u16(0)
        rev_pwm.duty_u16(-speed)

def left(speed):
    _drive(left_fwd, left_rev, speed)

def right(speed):
    _drive(right_fwd, right_rev, speed)

def forward(speed=32768):
    left(speed)
    right(speed)

def backward(speed=32768):
    left(-speed)
    right(-speed)

def turn_left(speed=32768):    # spin in place
    left(-speed)
    right(speed)

def turn_right(speed=32768):   # spin in place
    left(speed)
    right(-speed)

def stop():
    left(0)
    right(0)

# demo sequence
forward(30000)
time.sleep_ms(800)
stop()
time.sleep_ms(300)
turn_right(30000)
time.sleep_ms(500)
stop()
time.sleep_ms(300)
backward(30000)
time.sleep_ms(800)
stop()

for p in (left_fwd, left_rev, right_fwd, right_rev):
    p.deinit()
```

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
