# Poki MicroPython — Manual Test Guide

For testers exercising a Poki board flashed with this repo's firmware.
Every test lists the code to paste and the expected result. Work top to
bottom; each test assumes the previous ones passed. Mark PASS/FAIL as you go.

## 0. Setup

1. Plug the board into USB (no buttons held). Within ~2 s it appears as a
   serial device: `ls /dev/ttyACM*` on Linux (macOS: `/dev/cu.usbmodem*`).
2. Open a terminal at 115200 baud, e.g. `picocom -b 115200 /dev/ttyACM0`
   (exit picocom later with Ctrl-A then Ctrl-X).
3. Press Enter once. **Expected:** a `>>>` prompt.

> If the board ever stops responding: unplug/replug and reconnect the
> terminal. Before power-cycling after a suspected crash, run the
> "Crash report" snippet at the bottom and include its output in your report
> — unplugging erases the crash record.

## 1. REPL basics

```python
1+1
```
**Expected:** `2`

```python
import sys; sys.implementation
```
**Expected:** `('micropython', (1, 28, 0, ''), 'Poki-CH592 with WCH-CH592')`

**Ctrl-D** at the prompt.
**Expected:** `MPY: soft reboot` followed by the MicroPython banner; the USB
connection stays up (no replug needed).

## 2. Ctrl-C interrupts running code

```python
while True: pass
```
(press Enter twice to start it, then press **Ctrl-C**)
**Expected:** `KeyboardInterrupt` and a fresh `>>>` prompt. Typing still works.

```python
import time
time.sleep(30)
```
(press **Ctrl-C** after a couple of seconds)
**Expected:** `KeyboardInterrupt` well before the 30 s elapse.

## 3. Status LED (alias `LED`, pin A5)

```python
from machine import Pin
import time
led = Pin("LED", Pin.OUT)
for i in range(10):
    led.value(i % 2)
    time.sleep_ms(300)
led.off()
```
**Expected:** the status LED blinks 5 times, ends off.

```python
print(led)
```
**Expected:** `Pin(A5, mode=OUT)`

## 4. Buttons `B1` and `B2`

```python
b1 = Pin("B1", Pin.IN, Pin.PULL_UP)
b2 = Pin("B2", Pin.IN, Pin.PULL_UP)
print(b1.value(), b2.value())
```
**Expected:** `1 1` while nothing is pressed.

LED-follows-button (hold **B1** — LED lights; release — LED off; Ctrl-C to stop):
```python
while True:
    led.value(0 if b1.value() else 1)
    time.sleep_ms(20)
```
**Expected:** LED mirrors the button in real time; Ctrl-C exits cleanly.

## 5. Board aliases resolve

```python
for name in ("LED", "IR", "MOTOR1_A", "MOTOR2_B", "SERVO1", "SERVO2",
             "B1", "B2", "C1", "D2", "ADC1", "SDA", "SCL", "MISO", "MOSI"):
    print(name, "->", Pin(name))
```
**Expected:** each prints a pin (`LED -> Pin(A5, ...)`, `B1 -> Pin(A8, ...)`,
`SERVO1 -> Pin(A13, ...)` etc.). No errors.

```python
Pin("NOPE")
```
**Expected:** `ValueError: Pin(NOPE) doesn't exist`

## 6. GPIO electrical self-test (no wiring needed)

```python
p = Pin("A4", Pin.IN, Pin.PULL_UP);  print(p.value(), p)
p = Pin("A4", Pin.IN, Pin.PULL_DOWN); print(p.value(), p)
```
**Expected:** first line `1 Pin(A4, mode=IN, pull=PULL_UP)`, second
`0 Pin(A4, mode=IN, pull=PULL_DOWN)`.

```python
Pin("A4", Pin.OUT, Pin.PULL_UP)
```
**Expected:** `ValueError: OUT incompatible with pull`

## 7. ADC

Self-test via internal pulls (no wiring):
```python
from machine import ADC
adc = ADC(Pin("A4"))
Pin("A4", Pin.IN, Pin.PULL_UP);   print("high rail:", adc.read_u16())
Pin("A4", Pin.IN, Pin.PULL_DOWN); print("low rail:",  adc.read_u16())
```
**Expected:** high rail ≥ 60000 (typically 65535); low rail ≤ 2000.

With a known voltage on the **ADC1 connector** (optional, needs bench supply):
```python
adc1 = ADC(Pin("ADC1"))
print(adc1.read_u16())
```
**Expected:** reading within ±10% of `voltage / 3.3 * 65535`.

## 8. PWM / servo

API + shared-frequency rule (no wiring needed):
```python
from machine import PWM
pwm = PWM(Pin("SERVO1"), freq=1000, duty_u16=32768)
print(pwm)
PWM(Pin("SERVO2"), freq=2000)
```
**Expected:** the repr prints, then the second call raises
`ValueError: PWM freq is shared; deinit other channels first`.

```python
pwm.deinit()
servo = PWM(Pin("SERVO1"), freq=50, duty_u16=4915)  # 50 Hz, 1.5 ms pulse
print(servo)
```
**Expected:** the repr prints `PWM(A13, freq=50, duty_u16=4915)` (`SERVO1`
resolves to pin A13; the repr always shows the underlying pin name) — no
error. 50 Hz uses the chip's 16-bit PWM cycle mode (div=20, cycle=60000),
which reaches down to 4 Hz; `SERVO1`/`SERVO2` are wired to channels that
support it. See [examples.md §9](examples.md) for a full sweep.

```python
servo.deinit()
PWM(Pin("SERVO1"), freq=2)
```
**Expected:** `ValueError: PWM freq out of range (4-235294 Hz)` — 2 Hz is
below even 16-bit mode's floor (the smallest (div, cycle) pair that hits a
target frequency without clamping lands at 4 Hz; anything below that starts
drifting more than ~19% off the requested frequency, so it's rejected
rather than silently producing a wrong signal).

Two of the eight PWM channels have no 16-bit (servo-range) hardware at
all — `SDA` (pin B14, CH_PWM10) and `B2` (pin B23, CH_PWM11). They still
work fine for ordinary 8-bit PWM (922 Hz - 235294 Hz), just not below
922 Hz:
```python
from machine import Pin, PWM
PWM(Pin("SDA"), freq=50)
```
**Expected:** `ValueError: PWM 16-bit mode (freq<922Hz) not supported on
this pin` — CH59x_pwm.c's `PWMX_16bit_ACTOUT()` only has data registers for
CH_PWM4-CH_PWM9; a 16-bit-range request on CH_PWM10/CH_PWM11 would
silently drive an undefined pulse width if not rejected. `SERVO1`/`SERVO2`
(the two board-labeled servo connectors) are both wired to CH_PWM4-CH_PWM9
channels and are unaffected — use those two pins for servo work.

## 9. UART

```python
from machine import UART
u = UART(3)
print(u)
```
**Expected:** `UART(3, baudrate=115200, ... tx=A5, rx=A4, ... rxbuf=64)`
Note: UART3's TX is the status-LED line (A5) — the LED may glow/flicker
while UART3 is in use. That is normal.

```python
UART(1)
```
**Expected:** `ValueError: UART(1) is the console`

```python
print(u.read(10), u.any())
```
**Expected:** `None 0` (non-blocking read with no data).

Timed 100-byte write (FIFO drain check):
```python
import time
t0 = time.ticks_ms(); n = u.write(b"x"*100)
print(n, "bytes in", time.ticks_diff(time.ticks_ms(), t0), "ms")
```
**Expected:** `100 bytes in 8..12 ms` (must be 100, not 8).

Loopback (optional, needs a jumper wire between **A5 (TX)** and **A4 (RX)**):
```python
u.write(b"hello"); time.sleep_ms(50); print(u.read())
```
**Expected:** `b'hello'`

```python
u.deinit()
```

## 10. time module

```python
import time
t0 = time.ticks_ms(); time.sleep(1); print(time.ticks_diff(time.ticks_ms(), t0))
```
**Expected:** `1000` (±2).

```python
time.ticks_ms() < time.ticks_ms() or "monotonic-ish ok"
```
**Expected:** `'monotonic-ish ok'`

## 11. Pasting multi-line code

Pasting a code block straight at the `>>>` prompt usually breaks on
indentation (the REPL auto-indents on top of your paste). Use one of these:

**Paste mode (Ctrl-E) — recommended for humans.**
Press **Ctrl-E**. **Expected:** `paste mode; Ctrl-C to cancel, Ctrl-D to finish`
and a `===` prompt. Now paste your block, e.g.:

```python
def greet(n):
    return 'hi ' + n

print(greet('tester'))
```

then press **Ctrl-D**. **Expected:** `hi tester` and a fresh `>>>`.

**Raw REPL (Ctrl-A) — the machine protocol** (what `mpremote` uses).
Press **Ctrl-A**. **Expected:** `raw REPL; CTRL-B to exit` and a `>` prompt.
Paste or type code (there is no echo — that's normal), press **Ctrl-D** to
run it. **Expected:** `OK` followed by the output. Press **Ctrl-B** to get the
normal `>>>` back.

> **picocom users:** Ctrl-A is picocom's own escape key. To send a literal
> Ctrl-A to the board, press **Ctrl-A twice**. (Ctrl-E for paste mode is not
> affected — prefer it.)

> **Size limit:** paste at most ~200 characters per go, or paste in chunks —
> the board's USB receive buffer is 256 bytes and very large single pastes can
> drop characters (a known limitation, fix planned). For whole files, use
> `mpremote run yourfile.py`, which has flow control and no size limit.

(If `mpremote` is installed: `mpremote exec "print(1+1)"` should print `2`.)

## 12. Scripted smoke test (from a PC, optional)

With the terminal **closed** (port free):
```bash
pip install pyserial          # once
python3 scripts/blink_test.py            # external LED on A12, or:
python3 scripts/blink_test.py A5 8       # blinks the status LED 8 s
```
**Expected:** ends with `PASS`.

### Automated LA verification (optional, needs a logic analyzer)

For testers with an fx2lafw-compatible 8-channel USB logic analyzer wired
per `scripts/la/WIRING.md`, the electrical test suite (PWM/servo timing,
I2C bus decode, UART TX loopback decode, a WS2812 bit-timing diagnostic,
and a stack-use report) runs unattended from a PC:

```bash
pip install pyserial          # once
python3 scripts/la/run_all.py
```
**Expected:** a PASS/FAIL/INFO table, ending `OVERALL: PASS` (the WS2812
and stack-use rows are informational and never fail the suite on their
own). See `scripts/la/WIRING.md` for the channel map and one-time
sigrok/udev setup.

## Captured waveforms (reference)

What correct output looks like, captured from a real board with the LA rig:
`docs/waveforms/pwm_servo.png` (1 kHz PWM + microsecond-exact servo pulses) and
`docs/waveforms/i2c_uart_ws2812.png` (I2C scan traffic, UART byte stream,
WS2812 frame). Regenerate with the rig captures + matplotlib if hardware or
firmware behavior changes.

## Crash report (only if something hangs or reboots by itself)

If the board reboots on its own, or stops responding and then works after a
terminal reconnect, run this **before unplugging** and include the output in
your bug report (with the firmware version / git commit):

```python
import machine
print(" ".join(hex(machine.mem32[0x200049d8 + 4*i] & 0xFFFFFFFF) for i in range(16)))
```

If the first value is `0xdeadfa11` the board hard-faulted and recorded where —
that line is exactly what the developers need. (The address above is for the
current firmware build; if it prints garbage on a newer build, ask a developer
for the current `crash_box` address from the map file.)
