#!/usr/bin/env python3
"""Blink an LED on the CH592 MicroPython board and verify the REPL stays alive.

Usage:
    python3 scripts/blink_test.py [PIN] [SECONDS]

Defaults: PIN=A12, SECONDS=10. Needs pyserial (pip install pyserial).
Watch the LED (or a multimeter) on the chosen pin while it runs; the script
then sends Ctrl-C and checks the REPL still answers. Exit code 0 = PASS.
"""
import glob
import sys
import time

import serial

PIN = sys.argv[1] if len(sys.argv) > 1 else "A12"
SECONDS = int(sys.argv[2]) if len(sys.argv) > 2 else 10

BLINK = (
    "from machine import Pin\r\n"
    "import time\r\n"
    f"led = Pin('{PIN}', Pin.OUT)\r\n"
    "while True:\r\n"
    "    led.value(not led.value())\r\n"
    "    time.sleep_ms(500)\r\n"
    "\r\n"
)


def find_port():
    ports = sorted(glob.glob("/dev/ttyACM*"))
    if not ports:
        sys.exit("FAIL: no /dev/ttyACM* device — is the board plugged in?")
    return ports[0]


def drain(s, quiet_ms=400):
    out = b""
    last = time.time()
    while (time.time() - last) * 1000 < quiet_ms:
        b = s.read(256)
        if b:
            out += b
            last = time.time()
    return out


def main():
    port = find_port()
    print(f"port: {port}")
    s = serial.Serial(port, 115200, timeout=0.3)

    s.write(b"\x03")  # interrupt anything already running
    drain(s)

    print(f"blinking {PIN} for {SECONDS}s — watch the LED...")
    s.write(BLINK.encode())
    drain(s, 600)
    time.sleep(SECONDS)

    print("sending Ctrl-C...")
    s.write(b"\x03")
    out = drain(s, 600).decode(errors="replace")
    if "KeyboardInterrupt" not in out:
        print(f"FAIL: no KeyboardInterrupt in response: {out!r}")
        sys.exit(1)
    print("KeyboardInterrupt: OK")

    s.write(b"print('repl alive', 1+1)\r\n")
    out = drain(s, 600).decode(errors="replace")
    if "repl alive 2" not in out:
        print(f"FAIL: REPL not responding after Ctrl-C: {out!r}")
        sys.exit(1)
    print("REPL after Ctrl-C: OK")

    # turn the LED off and leave a clean prompt
    s.write(f"Pin('{PIN}', Pin.OUT).off()\r\n".encode())
    drain(s)
    print("PASS")


if __name__ == "__main__":
    main()
