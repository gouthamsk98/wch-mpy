#!/usr/bin/env python3
"""Electrically verify machine.UART(0) (alternate pins) via the LA rig.

Board: ``UART(0, tx=Pin("A14"), rx=Pin("A15")); u.write(b"LA-RIG-0123456789"
* 6)`` -- 102 bytes at 115200 8N1 on alt TX=A14 (silkscreen T/SI), captured on D5.
This closes phase 1's untested loopback path: the recovered byte stream
from sigrok's `uart` decoder must equal the sent pattern exactly.

CORRECTION carried from the phase-2 wiring photo (resources/poki.jpeg):
the original plan assumed UART3 on A5, but A5 turned out to be the onboard
status LED with no header. C2/A7 (UART2 TX) additionally proved
unprobeable at this bench. The LA UART test therefore uses **UART(0) on
its SFR alternate pins** (tx=A14 / silkscreen T/SI, rx=A15 / R-SO),
captured on **D5** -- see scripts/la/WIRING.md. The status LED is
unaffected, so unlike
the manual-test-guide's UART3 test, no LED flicker is expected here.

A UART write is a one-shot burst (102 bytes @ 115200 baud ~= 8.85 ms), so
this module uses the same arm-then-command pattern as test_i2c.py: arm
rig.capture() in a background thread, sleep past fx2lafw's ~0.5s USB
spin-up, run the board-side write, then join the capture thread.

Runnable standalone (`python3 scripts/la/test_uart.py`) and importable:
`run(board, sr_dir=None) -> list[tuple[name, passed, detail]]` for
scripts/la/run_all.py to call directly with an already-open rig.Board.

Wiring: see scripts/la/WIRING.md (D5 -> T/SI/A14, GND -> GND).
"""
import shutil
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rig

SAMPLE_RATE = "1MHz"
UART_CH = 5  # A14 / silkscreen T/SI, UART0 alternate TX (shared with the WS2812 test channel; tests run sequentially and deinit)

PATTERN = b"LA-RIG-0123456789" * 6  # 102 bytes

# Arm-before-command window: ~0.5s for fx2lafw to enumerate/arm (same
# margin as test_i2c.py), plus the write's own ~8.85ms transmission time,
# plus trailing slack -- 1.0s total keeps the capture (and the CSV
# rig.edges()/decode() have to chew through) small while comfortably
# covering "pre-arm settle + burst + drain".
ARM_DELAY_S = 0.5
CAPTURE_S = 1.0

BOARD_CODE = (
    "from machine import UART, Pin\n"
    "u = UART(0, tx=Pin('A14'), rx=Pin('A15'))\n"
    f"n = u.write({PATTERN!r})\n"
    "print(n)\n"
    "u.deinit()\n"
)


def _capture_armed(sr_path, board):
    """Arm rig.capture() in a background thread, wait ARM_DELAY_S for
    fx2lafw USB spin-up, then run the UART write on `board`, then join the
    capture thread. Returns board.exec()'s stdout."""
    cap_exc = []

    def _cap():
        try:
            rig.capture({"uart_tx": UART_CH}, SAMPLE_RATE, CAPTURE_S, sr_path)
        except Exception as e:
            cap_exc.append(e)

    t = threading.Thread(target=_cap)
    t.start()
    time.sleep(ARM_DELAY_S)
    try:
        stdout = board.exec(BOARD_CODE)
    finally:
        t.join()
    if cap_exc:
        raise cap_exc[0]
    return stdout


def _parse_uart_decode(text):
    """Defensively parse sigrok's `uart` decoder text output into a bytes
    object of the recovered RX data bytes, in order.

    Assumptions verified against /usr/share/libsigrokdecode/decoders/uart/pd.py
    (sigrok-cli 0.7.2 / libsigrokdecode 0.5.3) source, not a live capture:
      - Every annotation line has the shape "<decoder-id>: <text>".
      - `rx`/`tx` are each optional channels (pd.py's `optional_channels`);
        since only `rx=D4` is passed to `-P uart:...`, the tx side is never
        processed and only rx-* annotations appear.
      - The decoder's `format` option defaults to `'hex'` (NOT `'ascii'` --
        this contradicts the informal assumption in rig.py's own decode()
        docstring example, see the finding logged in this task's report),
        so a received data byte is annotated as a *bare two-digit uppercase
        hex string with no 0x prefix*, e.g. "4C" for 'L' (0x4C) -- pd.py's
        `format_value()`: `digits=(bits+4-1)//4; "{:02X}".format(v)`.
      - Individual bit values (the `rx-data-bits` row) are annotated as a
        single character, "0" or "1" -- always length 1, so they cannot be
        confused with the length-2 hex-byte annotation.
      - Every other rx-* annotation (start bit, stop bit, frame/parity
        errors, warnings) is a multi-word phrase (contains a space), so it
        cannot match a bare 2-hex-digit token either.
    Parsing rule: for each line, split off everything after the first ':',
    strip it, and treat it as a data byte iff it is *exactly* 2 hex digits
    (regex `^[0-9A-Fa-f]{2}$`) -- this line-shape is disjoint from every
    other annotation the decoder emits (per the source-level reasoning
    above), so no allowlist/order tracking beyond "each match is the next
    received byte" is needed.
    ASSUMPTION FOR THE LIVE RUN TO VERIFY: this shape holds against a real
    fx2lafw capture at 1MHz/115200 baud (~8.68 samples/bit -- plenty for
    the decoder's per-bit midpoint sampling), not just against the pd.py
    source; this task's sigrok-cli experimentation was time-boxed before a
    from-scratch synthetic-capture confirmation completed (see report).
    """
    import re

    byte_re = re.compile(r"^[0-9A-Fa-f]{2}$")
    out = bytearray()
    for line in text.splitlines():
        line = line.strip()
        if not line or ":" not in line:
            continue
        _prefix, _, rest = line.partition(":")
        rest = rest.strip()
        if byte_re.match(rest):
            out.append(int(rest, 16))
    return bytes(out)


def run(board, sr_dir=None):
    """Run the UART TX loopback-decode test against an already-open
    rig.Board. Returns a list of (name, passed, detail) tuples. See
    test_pwm.run()'s docstring for the sr_dir/evidence-keeping convention
    this mirrors.
    """
    owns_dir = sr_dir is None
    d = Path(tempfile.mkdtemp(prefix="la_uart_")) if owns_dir else Path(sr_dir)
    d.mkdir(parents=True, exist_ok=True)

    results = []
    detail_prefix = ""
    try:
        sr_path = str(d / "uart_tx.sr")
        detail_prefix = f"sr={sr_path}"
        stdout = _capture_armed(sr_path, board)
        detail_prefix = f"board_out={stdout!r} sr={sr_path}"

        decode_text = rig.decode(sr_path, "uart", {"rx": f"D{UART_CH}", "baudrate": 115200})
        recovered = _parse_uart_decode(decode_text)
        detail_prefix = (
            f"board_out={stdout!r} recovered={len(recovered)}B/{len(PATTERN)}B sr={sr_path}"
        )

        write_ok = stdout.strip().splitlines()[0] == str(len(PATTERN)) if stdout.strip() else False
        results.append(
            (
                "uart_write_len_102",
                write_ok,
                f"{detail_prefix} (u.write() must report {len(PATTERN)})",
            )
        )

        match_ok = recovered == PATTERN
        results.append(
            (
                "uart_decode_matches_pattern",
                match_ok,
                f"{detail_prefix} (want recovered stream == sent pattern)",
            )
        )
    except Exception as e:
        results.append(("uart_write_len_102", False, f"EXCEPTION: {e} {detail_prefix}"))
        results.append(("uart_decode_matches_pattern", False, f"EXCEPTION: {e} {detail_prefix}"))

    if owns_dir:
        if all(passed for _, passed, _ in results):
            shutil.rmtree(d, ignore_errors=True)
        else:
            print(f".sr files kept for inspection: {d}")

    return results


def main():
    board = rig.Board()
    try:
        sr_dir = Path(tempfile.mkdtemp(prefix="la_uart_"))
        results = run(board, sr_dir=sr_dir)
    finally:
        board.close()

    print()
    print(f"{'TEST':<28} {'RESULT':<6} DETAIL")
    all_pass = True
    for name, passed, detail in results:
        status = "PASS" if passed else "FAIL"
        if not passed:
            all_pass = False
        print(f"{name:<28} {status:<6} {detail}")
    print()
    print(f".sr files kept in: {sr_dir}")
    print("OVERALL:", "PASS" if all_pass else "FAIL")
    return 0 if all_pass else 1


if __name__ == "__main__":
    sys.exit(main())
