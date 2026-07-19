#!/usr/bin/env python3
"""Electrically verify machine.PWM on the CH592 port via the LA rig.

Test A (8-bit mode): PWM(Pin("B4"), freq=1000, duty_u16=32768) on CH0 (S2 header).
  Asserts period 1000 us +-1%, duty 50% +-2%, over >= 100 cycles.
Test B (16-bit / servo mode): PWM(Pin("SERVO1"), freq=50, ...) on CH1.
  Asserts period 20 ms +-1%, pulse 1500 us +-10 us (duty_u16=4915), then
  re-checks pulse width for duty_u16=3277 (1.0 ms) and 6553 (2.0 ms), each
  +-10 us, over >= 20 cycles.

Runnable standalone (`python3 scripts/la/test_pwm.py`) and importable:
`run(board) -> list[tuple[name, passed, detail]]` for scripts/la/run_all.py
(Task 5) to call directly with an already-open rig.Board.

Wiring: see scripts/la/WIRING.md (D6 -> B4/S2, D1 -> A13/S1, GND -> GND).
"""
import shutil
import statistics
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rig

SAMPLE_RATE = "1MHz"
SAMPLE_RATE_HZ = 1_000_000

PWM_CH0 = 6  # B4 (S2 header) on analyzer D6 — D0 wire found faulty at the bench; AIN1/A12 is analog-conditioned (no digital edges at its header)
SERVO_CH1 = 1  # A13 / SERVO1


def _median_period_and_high(edges, samplerate_hz, min_cycles):
    """From a transition list [(sample_index, level), ...], return the
    median (period_s, high_time_s) across full cycles.

    A "cycle" is one rising edge paired with the next rising edge (period)
    and the next falling edge after it (high time). Raises ValueError if
    fewer than `min_cycles` full cycles are present in `edges` (e.g. bad
    wiring, wrong channel, or too-short a capture window).
    """
    risings = [i for i, lvl in edges if lvl == 1]
    fallings = [i for i, lvl in edges if lvl == 0]

    if len(risings) < min_cycles + 1:
        raise ValueError(
            f"only {len(risings)} rising edges captured, need >= {min_cycles + 1} "
            f"(check wiring/channel)"
        )

    periods = [(b - a) / samplerate_hz for a, b in zip(risings, risings[1:])]

    highs = []
    for r in risings:
        following_falls = [f for f in fallings if f > r]
        if following_falls:
            highs.append((following_falls[0] - r) / samplerate_hz)

    if len(highs) < min_cycles:
        raise ValueError(
            f"only {len(highs)} high-time samples captured, need >= {min_cycles}"
        )

    return statistics.median(periods), statistics.median(highs)


def _test_8bit(board, sr_dir, results):
    detail_prefix = ""
    try:
        board.exec(
            "from machine import Pin, PWM\n"
            "pwm = PWM(Pin('B4'), freq=1000, duty_u16=32768)\n"
        )
        sr_path = str(sr_dir / "pwm_8bit_a12.sr")
        detail_prefix = f"sr={sr_path}"  # set before any op that can fail, so FAILs still show it
        try:
            rig.capture({"pwm_b4": PWM_CH0}, SAMPLE_RATE, 1.0, sr_path)

            edges = rig.edges(sr_path, PWM_CH0)
            period_s, high_s = _median_period_and_high(edges, SAMPLE_RATE_HZ, min_cycles=100)
            period_us = period_s * 1e6
            duty_pct = high_s / period_s * 100
            detail_prefix = f"period={period_us:.2f}us duty={duty_pct:.2f}% sr={sr_path}"

            period_ok = abs(period_us - 1000) <= 1000 * 0.01
            results.append(
                ("pwm_8bit_period_1kHz", period_ok, f"{detail_prefix} (want 1000us +-1%)")
            )

            duty_ok = abs(duty_pct - 50) <= 2
            results.append(
                ("pwm_8bit_duty_50pct", duty_ok, f"{detail_prefix} (want 50% +-2%)")
            )
        finally:
            board.exec("pwm.deinit()\n")
    except Exception as e:
        results.append(("pwm_8bit_period_1kHz", False, f"EXCEPTION: {e} {detail_prefix}"))
        results.append(("pwm_8bit_duty_50pct", False, f"EXCEPTION: {e} {detail_prefix}"))


def _servo_point(board, sr_dir, results, tag, duty_u16, want_pulse_us, check_period):
    detail_prefix = ""
    try:
        board.exec(f"pwm.duty_u16({duty_u16})\n")
        sr_path = str(sr_dir / f"servo_{tag}.sr")
        detail_prefix = f"sr={sr_path}"  # set before any op that can fail, so FAILs still show it
        rig.capture({"servo_a13": SERVO_CH1}, SAMPLE_RATE, 0.6, sr_path)  # ~30 cycles @ 50Hz

        edges = rig.edges(sr_path, SERVO_CH1)
        period_s, high_s = _median_period_and_high(edges, SAMPLE_RATE_HZ, min_cycles=20)
        period_us = period_s * 1e6
        pulse_us = high_s * 1e6
        detail_prefix = f"period={period_us:.2f}us pulse={pulse_us:.2f}us sr={sr_path}"

        if check_period:
            period_ok = abs(period_us - 20000) <= 20000 * 0.01
            results.append(
                ("servo_period_50Hz", period_ok, f"{detail_prefix} (want 20000us +-1%)")
            )

        pulse_ok = abs(pulse_us - want_pulse_us) <= 10
        results.append(
            (
                f"servo_pulse_{tag}",
                pulse_ok,
                f"{detail_prefix} (want {want_pulse_us}us +-10us)",
            )
        )
    except Exception as e:
        name = "servo_period_50Hz" if check_period else f"servo_pulse_{tag}"
        results.append((name, False, f"EXCEPTION: {e} {detail_prefix}"))
        if check_period:
            results.append((f"servo_pulse_{tag}", False, f"EXCEPTION: {e} {detail_prefix}"))


def _test_servo(board, sr_dir, results):
    try:
        board.exec(
            "from machine import Pin, PWM\n"
            "pwm = PWM(Pin('SERVO1'), freq=50, duty_u16=4915)\n"
        )
    except Exception as e:
        results.append(("servo_period_50Hz", False, f"EXCEPTION setting up servo PWM: {e}"))
        results.append(("servo_pulse_1500us", False, f"EXCEPTION setting up servo PWM: {e}"))
        return

    _servo_point(board, sr_dir, results, "1500us", 4915, 1500, check_period=True)
    _servo_point(board, sr_dir, results, "1000us", 3277, 1000, check_period=False)
    _servo_point(board, sr_dir, results, "2000us", 6553, 2000, check_period=False)

    try:
        board.exec("pwm.deinit()\n")
    except Exception as e:
        results.append(("servo_deinit", False, f"EXCEPTION: {e}"))


def run(board, sr_dir=None):
    """Run all PWM/servo tests against an already-open rig.Board.

    Returns a list of (name, passed, detail) tuples, one per assertion.

    If `sr_dir` is given, .sr files are written there and never deleted by
    this function (caller owns cleanup). If `sr_dir` is None (e.g. Task 5's
    run_all.py calling `run(board)` directly), a private temp dir is
    created for this run: it is deleted automatically if every assertion
    passed, but kept (and its path printed) if anything failed, so failure
    evidence survives the call instead of being wiped by a
    TemporaryDirectory context exit.
    """
    owns_dir = sr_dir is None
    d = Path(tempfile.mkdtemp(prefix="la_pwm_")) if owns_dir else Path(sr_dir)
    d.mkdir(parents=True, exist_ok=True)

    results = []
    _test_8bit(board, d, results)
    _test_servo(board, d, results)

    if owns_dir:
        if all(passed for _, passed, _ in results):
            shutil.rmtree(d, ignore_errors=True)
        else:
            print(f".sr files kept for inspection: {d}")

    return results


def main():
    board = rig.Board()
    try:
        # Pass an explicit sr_dir so run() always keeps the .sr files here
        # (pass or fail) for interactive post-mortem inspection.
        sr_dir = Path(tempfile.mkdtemp(prefix="la_pwm_"))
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
