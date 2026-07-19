#!/usr/bin/env python3
"""Wiring self-check: toggle each wired pin and confirm the pulses appear on
the expected analyzer channel (catches swapped/loose probes before a suite run).

Usage: python3 scripts/la/check_wiring.py
"""
import os
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rig

# WIRING.md channel map: LA channel -> (silkscreen, chip pin)
CHANNEL_MAP = [
    (6, "S2", "B4"),
    (1, "S1", "A13"),
    (2, "SDA", "B14"),
    (3, "SCL", "B15"),
    (5, "T/SI", "A14"),
    # C2/A7 (D7): header unprobeable at this bench (see WIRING.md) — excluded.
]

TOGGLES = 20          # edges expected ~= 2 * TOGGLES
SAMPLERATE = "100k"
WINDOW_S = 1.5


def main():
    board = rig.Board()
    tmpdir = tempfile.mkdtemp(prefix="la_wiring_")
    channels = {f"D{ch}": ch for ch, _, _ in CHANNEL_MAP}
    all_ok = True

    # Drive every mapped pin low so idle channels are quiet, not floating.
    pins = ", ".join(f"'{pin}'" for _, _, pin in CHANNEL_MAP)
    board.exec(
        "from machine import Pin\n"
        f"for name in ({pins},):\n"
        "    Pin(name, Pin.OUT).off()\n"
        "print('all low')\n"
    )

    for ch, label, pin in CHANNEL_MAP:
        sr = os.path.join(tmpdir, f"wiring_ch{ch}.sr")
        cap_exc = []

        def _cap():
            try:
                rig.capture(channels, SAMPLERATE, WINDOW_S, sr)
            except Exception as e:  # surfaced below
                cap_exc.append(e)

        t = threading.Thread(target=_cap)
        t.start()
        time.sleep(0.5)  # fx2lafw spin-up
        board.exec(
            "from machine import Pin\n"
            "import time\n"
            f"p = Pin('{pin}', Pin.OUT)\n"
            f"for i in range({TOGGLES}):\n"
            "    p.on(); time.sleep_ms(5)\n"
            "    p.off(); time.sleep_ms(5)\n"
            "print('toggled')\n"
        )
        t.join(timeout=WINDOW_S + 15)
        if cap_exc:
            print(f"CH{ch} ({label}/{pin}): CAPTURE ERROR: {cap_exc[0]}")
            all_ok = False
            continue

        counts = {}
        for c, _, _ in CHANNEL_MAP:
            counts[c] = max(0, len(rig.edges(sr, c)) - 1)  # ignore initial level entry if any
        got = counts[ch]
        others = {c: n for c, n in counts.items() if c != ch and n > 4}
        ok = got >= TOGGLES and not others
        all_ok &= ok
        status = "OK " if ok else "BAD"
        extra = f"  cross-talk: {others}" if others else ""
        print(f"CH{ch} ({label:4s}/{pin:3s}): {status} {got} edges{extra}")

    board.close()
    if all_ok:
        print("WIRING: all channels verified")
    else:
        print(f"WIRING: FAILURES — captures kept in {tmpdir}")
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
