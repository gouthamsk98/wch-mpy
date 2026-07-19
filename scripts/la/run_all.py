#!/usr/bin/env python3
"""Run the full CH592 logic-analyzer test suite: pwm -> i2c -> uart ->
ws2812 -> a stack-use report. This is the phase-2 hardware exit checkpoint.

Opens a single rig.Board and a single shared evidence directory, passes
both to each test module's `run(board, sr_dir=...)` in turn (mirroring
each module's own standalone-run conventions, but without each one opening
its own port/tempdir), then prints one PASS/FAIL/INFO summary table.

Exit code is nonzero iff any *hard* assertion (pwm/i2c/uart) failed.
ws2812 and the closing stack-use check are diagnostic/INFO-or-SKIP rows
(`passed is None`) and never affect the exit code, per this task's brief.

Runnable standalone: `python3 scripts/la/run_all.py`.
"""
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rig
import test_i2c
import test_pwm
import test_uart
import test_ws2812

STACK_USE_CODE = "import micropython\nprint(micropython.stack_use())\n"
STACK_USE_GATING_MACRO = "MICROPY_PY_MICROPYTHON_STACK_USE"


def _stack_use_report(board):
    """Ask the board for micropython.stack_use(); report SKIPPED if the
    current mpconfigport.h ROM level doesn't provide it (this port builds
    at MICROPY_CONFIG_ROM_LEVEL_MINIMUM, so MICROPY_PY_MICROPYTHON_MEM_INFO
    -- and therefore MICROPY_PY_MICROPYTHON_STACK_USE, which defaults to
    it, per micropython/py/mpconfig.h -- is off; `micropython.stack_use`
    is expected not to exist). Never pokes the live stack from Python (the
    brief explicitly forbids that as unsafe) -- this only calls the
    upstream-provided read-only introspection function, if present.

    Returns a single (name, passed, detail) tuple, `passed` always `None`
    (INFO/SKIP -- never fails the suite).
    """
    name = "stack_use"
    try:
        stdout = board.exec(STACK_USE_CODE)
        return (name, None, f"stack_use() = {stdout} bytes")
    except RuntimeError as e:
        msg = str(e)
        if "AttributeError" in msg or "ImportError" in msg:
            return (name, None, f"STACK: SKIPPED (needs {STACK_USE_GATING_MACRO})")
        return (name, None, f"STACK: SKIPPED (unexpected exception: {e})")
    except Exception as e:
        return (name, None, f"STACK: SKIPPED (unexpected exception: {e})")


def run(board, sr_dir):
    """Run every test module in order against `board`, writing all .sr
    evidence into `sr_dir`. Returns the combined list of
    (name, passed, detail) tuples from every module, plus the stack-use
    row."""
    results = []
    results += test_pwm.run(board, sr_dir=sr_dir)
    results += test_i2c.run(board, sr_dir=sr_dir)
    results += test_uart.run(board, sr_dir=sr_dir)
    results += test_ws2812.run(board, sr_dir=sr_dir)
    results.append(_stack_use_report(board))
    return results


def main():
    board = rig.Board()
    sr_dir = Path(tempfile.mkdtemp(prefix="la_run_all_"))
    try:
        results = run(board, sr_dir)
    finally:
        board.close()

    print()
    print(f"{'TEST':<32} {'RESULT':<6} DETAIL")
    any_fail = False
    for name, passed, detail in results:
        if passed is None:
            status = "INFO"
        elif passed:
            status = "PASS"
        else:
            status = "FAIL"
            any_fail = True
        print(f"{name:<32} {status:<6} {detail}")

    print()
    if any_fail:
        print(f".sr files kept for inspection: {sr_dir}")
    else:
        shutil.rmtree(sr_dir, ignore_errors=True)

    print("OVERALL:", "FAIL" if any_fail else "PASS")
    return 1 if any_fail else 0


if __name__ == "__main__":
    sys.exit(main())
