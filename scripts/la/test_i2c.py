#!/usr/bin/env python3
"""Electrically verify machine.I2C(0) on the CH592 port via the LA rig.

Board: ``from machine import I2C; i2c = I2C(0); i2c.scan()`` (100 kHz,
SDA=B14/CH2, SCL=B15/CH3) -- a zero-length-write probe of every address
0x08-0x77, so it generates real bus traffic (START + 7-bit address + R/W
bit + ACK/NACK) whether or not any device answers. An empty bus is a PASS:
the decoder still sees the probes. If a device answers (e.g. an SSD1306 at
0x3C), `i2c.writeto()` is also exercised and its outcome reported.

Unlike PWM (continuous signal, capture can start any time), an I2C scan is
a one-shot burst that finishes in well under a second. sigrok-cli/fx2lafw
needs on the order of 0.5 s to enumerate over USB and arm before it is
actually acquiring samples (rig.capture()'s docstring: "for one-shot
stimuli ... the caller must arm the capture *before* issuing the board
command"), so this module arms rig.capture() in a background thread, sleeps
past that startup window, *then* runs the board-side scan, then joins the
capture thread.

Runnable standalone (`python3 scripts/la/test_i2c.py`) and importable:
`run(board, sr_dir=None) -> list[tuple[name, passed, detail]]` for
scripts/la/run_all.py to call directly with an already-open rig.Board.

Wiring: see scripts/la/WIRING.md (CH2 -> SDA/B14, CH3 -> SCL/B15,
GND -> GND).
"""
import shutil
import statistics
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rig

SAMPLE_RATE = "4MHz"
SAMPLE_RATE_HZ = 4_000_000

SDA_CH = 2  # B14
SCL_CH = 3  # B15

# Arm-before-command window: sigrok-cli/fx2lafw needs ~0.5s to enumerate
# and start acquiring before the one-shot scan burst can safely run. Total
# capture length budgets that startup margin, plus generous headroom for a
# 112-address 100kHz scan (each probe is a handful of 10us bit-times; a
# full sweep is expected to take well under 100ms on a healthy bus, and the
# firmware's per-op I2C timeouts are bounded at 50ms each per the phase-2
# I2C driver report -- 1.3s total leaves wide margin without over-growing
# the CSV that rig.edges() has to parse for the SCL-frequency measurement).
ARM_DELAY_S = 0.5
CAPTURE_S = 1.3

BOARD_CODE = (
    "from machine import I2C\n"
    "i2c = I2C(0)\n"
    "found = i2c.scan()\n"
    "print(found)\n"
    "try:\n"
    "    i2c.writeto(0x3C, b'\\x00')\n"
    "    print('writeto_0x3C: ack')\n"
    "except OSError as e:\n"
    "    print('writeto_0x3C: err', e)\n"
)


def _capture_armed(sr_path, board):
    """Arm rig.capture() in a background thread, wait ARM_DELAY_S for
    fx2lafw USB spin-up, then run the I2C scan on `board`, then join the
    capture thread. Returns board.exec()'s stdout."""
    cap_exc = []

    def _cap():
        try:
            rig.capture({"sda": SDA_CH, "scl": SCL_CH}, SAMPLE_RATE, CAPTURE_S, sr_path)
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


def _scl_frequency_hz(sr_path):
    """Median SCL toggle-to-toggle period (one half-cycle -> Hz), from the
    edge list on SCL_CH. Returns None if too few edges to measure."""
    es = rig.edges(sr_path, SCL_CH)
    if len(es) < 4:
        return None
    # Full period = two consecutive same-direction edges (rise-to-rise).
    risings = [i for i, lvl in es if lvl == 1]
    if len(risings) < 2:
        return None
    periods = [(b - a) / SAMPLE_RATE_HZ for a, b in zip(risings, risings[1:])]
    period = statistics.median(periods)
    return 1.0 / period if period > 0 else None


def _parse_i2c_decode(text):
    """Defensively parse sigrok's `i2c` decoder text output.

    Assumptions verified against /usr/share/libsigrokdecode/decoders/i2c/pd.py
    (sigrok-cli 0.7.2 / libsigrokdecode 0.5.3) source, not a live capture:
      - Every annotation line has the shape "<decoder-id>: <text>", e.g.
        "i2c-1: Start", "i2c-1: Address write: 47".
      - START condition -> the literal long annotation "Start" (pd.py's
        `proto['START'] = [0, 'Start', 'S']`).
      - Address bytes -> "Address write: XX" / "Address read: XX" (pd.py's
        `'%s: %02X' % (proto[cmd][1], d)`), hex, no 0x prefix, uppercase.
      - ACK / NACK bytes -> the bare literal "ACK" / "NACK".
    ASSUMPTION FOR THE LIVE RUN TO VERIFY: this text-annotation shape is
    stable across libsigrokdecode versions and unaffected by capture
    content (only verified by reading the decoder source, not exercising
    it against a real capture, per this task's time-boxed sigrok-cli
    experimentation).
    """
    has_start = False
    addresses = []
    for line in text.splitlines():
        line = line.strip()
        if not line or ":" not in line:
            continue
        _prefix, _, rest = line.partition(":")
        rest = rest.strip()
        if rest == "Start" or rest == "Start repeat":
            has_start = True
        elif rest.startswith("Address write:") or rest.startswith("Address read:"):
            hexpart = rest.split(":", 1)[1].strip()
            try:
                addresses.append(int(hexpart, 16))
            except ValueError:
                pass
    return has_start, addresses


def run(board, sr_dir=None):
    """Run the I2C scan/decode test against an already-open rig.Board.

    Returns a list of (name, passed, detail) tuples. See test_pwm.run()'s
    docstring for the sr_dir/evidence-keeping convention this mirrors.
    """
    owns_dir = sr_dir is None
    d = Path(tempfile.mkdtemp(prefix="la_i2c_")) if owns_dir else Path(sr_dir)
    d.mkdir(parents=True, exist_ok=True)

    results = []
    detail_prefix = ""
    try:
        sr_path = str(d / "i2c_scan.sr")
        detail_prefix = f"sr={sr_path}"
        stdout = _capture_armed(sr_path, board)
        detail_prefix = f"board_out={stdout!r} sr={sr_path}"

        decode_text = rig.decode(sr_path, "i2c", {"scl": f"D{SCL_CH}", "sda": f"D{SDA_CH}"})
        has_start, addresses = _parse_i2c_decode(decode_text)
        detail_prefix = (
            f"board_out={stdout!r} probed_addrs={[hex(a) for a in addresses]} "
            f"sr={sr_path}"
        )

        results.append(
            (
                "i2c_decode_has_start",
                has_start,
                f"{detail_prefix} (want a START condition in the decode)",
            )
        )
        results.append(
            (
                "i2c_decode_has_address_frame",
                len(addresses) >= 1,
                f"{detail_prefix} (want >=1 address frame)",
            )
        )

        freq_hz = _scl_frequency_hz(sr_path)
        if freq_hz is None:
            results.append(
                ("i2c_scl_freq_100kHz", False, f"no SCL edges captured {detail_prefix}")
            )
        else:
            freq_ok = abs(freq_hz - 100_000) <= 100_000 * 0.10
            results.append(
                (
                    "i2c_scl_freq_100kHz",
                    freq_ok,
                    f"SCL~{freq_hz:.0f}Hz {detail_prefix} (want 100000Hz +-10%)",
                )
            )

        if "writeto_0x3C: ack" in stdout:
            results.append(("i2c_device_ack_0x3C", True, f"device ACKed at 0x3C {detail_prefix}"))
        # else: no device on the bus at 0x3C -- not a failure, not reported
        # as a separate row (an OSError here is the expected empty-bus path).
    except Exception as e:
        results.append(("i2c_decode_has_start", False, f"EXCEPTION: {e} {detail_prefix}"))
        results.append(("i2c_decode_has_address_frame", False, f"EXCEPTION: {e} {detail_prefix}"))
        results.append(("i2c_scl_freq_100kHz", False, f"EXCEPTION: {e} {detail_prefix}"))

    if owns_dir:
        if all(passed for _, passed, _ in results):
            shutil.rmtree(d, ignore_errors=True)
        else:
            print(f".sr files kept for inspection: {d}")

    return results


def main():
    board = rig.Board()
    try:
        sr_dir = Path(tempfile.mkdtemp(prefix="la_i2c_"))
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
