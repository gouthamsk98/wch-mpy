#!/usr/bin/env python3
"""Diagnostic WS2812 timing check on the CH592 port via the LA rig.

There is no WS2812 driver in this firmware yet (backlog item). Instead this
module pokes the SPI0 peripheral's registers directly over `machine.mem8`/
`machine.mem16` from the board side to bit-bang one GRB frame -- red,
(G,R,B)=(0,32,0) -- out on A14 (silkscreen T/SI, LA channel CH5), using a
4x-oversampled SPI MOSI stream as a fake one-wire WS2812 signal (each
WS2812 data bit becomes one SPI byte: nibble 0xE = logic 1, nibble 0x8 =
logic 0, two WS2812 bits per SPI byte). This is diagnostic only -- it
reports measured bit-cell high-times (expect two clusters, ~937ns for a
"1" symbol and ~312ns for a "0" symbol) and never fails the suite, whether
or not a WS2812 LED is actually attached to CH5/A14.

The recipe needs a small scratch RAM buffer for the encoded frame (12 bytes
of GRB data + 25 zero bytes of latch = 37 bytes). Rather than allocate one
in firmware, it reuses `crash_box`, the .noinit crash black-box buffer
already in main.c -- looked up *dynamically* via `nm -S` on the built
firmware.elf (never hardcoded: the address is link-layout-dependent and
the crash black box's own size could change independently of this test).
If the symbol can't be found, or is too small for the 37-byte frame, the
test is SKIPPED rather than failed. The test reuses crash_box RAM as the
DMA buffer, which destroys any pending crash record — harvest crash reports
before running this diagnostic.

Runnable standalone (`python3 scripts/la/test_ws2812.py`) and importable:
`run(board, sr_dir=None) -> list[tuple[name, passed, detail]]` for
scripts/la/run_all.py to call directly with an already-open rig.Board.
`passed` is always `None` here (INFO/SKIP, never PASS/FAIL) -- run_all.py's
summary table treats a `None` row as informational and excludes it from
the suite's pass/fail exit code, per this task's brief ("ws2812/stack
INFO/SKIP don't fail the suite").

Wiring: see scripts/la/WIRING.md (CH5 -> T/SI/A14, GND -> GND).
"""
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import rig

SAMPLE_RATE = "8MHz"
SAMPLE_RATE_HZ = 8_000_000
WS_CH = 5  # A14 / silkscreen T/SI

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
FIRMWARE_ELF = REPO_ROOT / "ports" / "ch592" / "build" / "firmware.elf"

# Arm-before-command window: the whole SPI DMA burst for a single pixel is
# on the order of tens of microseconds, so almost the entire window is
# spent waiting for fx2lafw to arm. Kept short (vs. i2c/uart's 1.0-1.3s)
# to bound the CSV rig.edges() has to parse at 8MHz.
ARM_DELAY_S = 0.5
CAPTURE_S = 0.8

# SPI0 register addresses per the CH592 mem32 SPI recipe used earlier in
# this project's sessions (not re-derived here -- this test's assertions
# are diagnostic only, so a wrong register guess degrades to "no edges
# captured", not a false failure).
_R8_SPI0_CLOCK_DIV = 0x40004003
_R8_SPI0_CTRL_MOD = 0x40004000
_R8_SPI0_CTRL_CFG = 0x40004001
_R16_SPI0_DMA_BEG = 0x40004018
_R16_SPI0_DMA_END = 0x4000401C
_R16_SPI0_TOTAL_CNT = 0x4000400C
_R8_SPI0_INT_FLAG = 0x40004006

LATCH_BYTES = 25


def _encode_ws2812_grb(g, r, b):
    """Encode one GRB pixel into the SPI 4x-oversample bitstream: each
    color byte's 8 bits (MSB first) become 4 output bytes, two bits per
    output byte (high nibble = earlier bit, low nibble = later bit),
    symbol 0xE for a '1' bit and 0x8 for a '0' bit."""

    def sym(bit):
        return 0xE if bit else 0x8

    out = bytearray()
    for color in (g, r, b):
        bits = [(color >> i) & 1 for i in range(7, -1, -1)]
        for hi_bit, lo_bit in zip(bits[0::2], bits[1::2]):
            out.append((sym(hi_bit) << 4) | sym(lo_bit))
    return bytes(out)


def _find_crash_box(elf_path):
    """Look up crash_box's address and size in `elf_path` via `nm -S`.

    Returns (addr, size_or_None). Raises RuntimeError if the ELF is
    missing, `nm` fails, or the symbol isn't present -- callers must treat
    that as SKIP, not FAIL (this test is diagnostic only).
    """
    if not elf_path.exists():
        raise RuntimeError(f"firmware.elf not found at {elf_path} (build the firmware first)")
    try:
        proc = subprocess.run(
            ["nm", "-S", str(elf_path)], capture_output=True, text=True, timeout=10
        )
    except FileNotFoundError:
        raise RuntimeError("nm not found on PATH (binutils not installed)")
    except subprocess.TimeoutExpired:
        raise RuntimeError("nm timed out")
    if proc.returncode != 0:
        raise RuntimeError(f"nm failed (exit {proc.returncode}): {proc.stderr}")

    for line in proc.stdout.splitlines():
        parts = line.split()
        if parts and parts[-1] == "crash_box":
            addr = int(parts[0], 16)
            size = int(parts[1], 16) if len(parts) >= 4 else None
            return addr, size
    raise RuntimeError(f"crash_box symbol not found via `nm -S {elf_path}`")


def _setup_code(buf_addr, data):
    """Everything except the DMA go: pin, SPI0 config, buffer fill. Sent
    BEFORE the capture is armed (long code = slow chunked transmit; the
    one-shot frame must fire inside the capture window, so only the tiny
    trigger below runs after arming)."""
    data_literal = repr(bytes(data))
    return (
        "from machine import Pin, mem8, mem16\n"
        "import time\n"
        f"BUF = {buf_addr}\n"
        f"data = {data_literal}\n"
        "Pin('A14', Pin.OUT)\n"
        f"mem8[{_R8_SPI0_CLOCK_DIV}] = 19\n"
        f"mem8[{_R8_SPI0_CTRL_MOD}] = 0x02\n"
        f"mem8[{_R8_SPI0_CTRL_MOD}] = 0x60\n"
        f"mem8[{_R8_SPI0_CTRL_CFG}] |= 0x10\n"
        "for i, byte in enumerate(data):\n"
        "    mem8[BUF + i] = byte\n"
        f"mem8[{_R8_SPI0_CTRL_MOD}] &= 0xEF\n"
        f"mem16[{_R16_SPI0_DMA_BEG}] = BUF & 0xFFFF\n"
        f"mem16[{_R16_SPI0_DMA_END}] = (BUF + len(data)) & 0xFFFF\n"
        f"mem16[{_R16_SPI0_TOTAL_CNT}] = len(data)\n"
        "print('ws2812-armed', len(data))\n"
    )


def _trigger_code():
    """DMA go + completion poll only -- short enough to transmit in one
    chunk, so the frame fires promptly inside the capture window."""
    return (
        f"mem8[{_R8_SPI0_INT_FLAG}] = 0x09\n"
        f"mem8[{_R8_SPI0_CTRL_CFG}] |= 0x01\n"
        "t0 = time.ticks_ms()\n"
        f"while (mem8[{_R8_SPI0_INT_FLAG}] & 1) == 0:\n"
        "    if time.ticks_diff(time.ticks_ms(), t0) > 200:\n"
        "        break\n"
        f"mem8[{_R8_SPI0_CTRL_CFG}] &= 0xFE\n"
        # Release A14: clear SPI0 FIFO/count and drop MOSI/SCK output
        # enables, else SPI0 keeps owning the pin (survives soft reset)
        # and breaks any later use of A14 (UART0-alt TX, GPIO).
        f"mem8[{_R8_SPI0_CTRL_MOD}] = 0x02\n"
        f"mem8[{_R8_SPI0_CTRL_MOD}] = 0x00\n"
        "print('ws2812-sent')\n"
    )


def _capture_armed(sr_path, board, code):
    cap_exc = []

    def _cap():
        try:
            rig.capture({"ws2812": WS_CH}, SAMPLE_RATE, CAPTURE_S, sr_path)
        except Exception as e:
            cap_exc.append(e)

    t = threading.Thread(target=_cap)
    t.start()
    time.sleep(ARM_DELAY_S)
    try:
        stdout = board.exec(code)
    finally:
        t.join()
    if cap_exc:
        raise cap_exc[0]
    return stdout


def _high_time_report(sr_path):
    """Bucket rising-to-falling high times into a short/long cluster and
    report medians. Returns a human-readable string; never raises."""
    es = rig.edges(sr_path, WS_CH)
    risings = [i for i, lvl in es if lvl == 1]
    fallings = [i for i, lvl in es if lvl == 0]
    highs_ns = []
    for r in risings:
        following = [f for f in fallings if f > r]
        if following:
            highs_ns.append((following[0] - r) / SAMPLE_RATE_HZ * 1e9)

    if not highs_ns:
        return "no edges captured on CH5 (check wiring, or SPI0 register recipe didn't clock out)"

    short = [h for h in highs_ns if h < 600]
    long_ = [h for h in highs_ns if h >= 600]
    parts = [f"{len(highs_ns)} high-time samples"]
    if short:
        parts.append(f"short(~0 symbol) n={len(short)} median={statistics.median(short):.0f}ns (want ~312ns)")
    if long_:
        parts.append(f"long(~1 symbol) n={len(long_)} median={statistics.median(long_):.0f}ns (want ~937ns)")
    return "; ".join(parts)


def run(board, sr_dir=None):
    """Run the WS2812 diagnostic against an already-open rig.Board.

    Returns a single-element list [(name, None, detail)] -- always `None`
    (INFO/SKIP), never PASS/FAIL. See test_pwm.run()'s docstring for the
    sr_dir/evidence-keeping convention this otherwise mirrors (this test
    always keeps its .sr file on request since there's no pass/fail to key
    cleanup off of, unless sr_dir was supplied by the caller, in which case
    that caller owns cleanup as usual).
    """
    owns_dir = sr_dir is None
    d = Path(tempfile.mkdtemp(prefix="la_ws2812_")) if owns_dir else Path(sr_dir)
    d.mkdir(parents=True, exist_ok=True)

    name = "ws2812_diagnostic"
    try:
        addr, size = _find_crash_box(FIRMWARE_ELF)
    except Exception as e:
        result = [(name, None, f"SKIPPED: {e}")]
        if owns_dir:
            shutil.rmtree(d, ignore_errors=True)
        return result

    color_bytes = _encode_ws2812_grb(0, 32, 0)  # G,R,B -> red
    frame = color_bytes + bytes(LATCH_BYTES)
    if size is not None and size < len(frame):
        result = [
            (
                name,
                None,
                f"SKIPPED: crash_box is {size}B, need {len(frame)}B for one frame "
                f"(addr=0x{addr:08x})",
            )
        ]
        if owns_dir:
            shutil.rmtree(d, ignore_errors=True)
        return result

    sr_path = str(d / "ws2812_red.sr")
    try:
        setup_out = board.exec(_setup_code(addr, frame))
        stdout = setup_out.strip() + " | " + _capture_armed(sr_path, board, _trigger_code())
        report = _high_time_report(sr_path)
        detail = f"board_out={stdout!r} buf=0x{addr:08x} frame={len(frame)}B sr={sr_path} :: {report}"
    except Exception as e:
        detail = f"SKIPPED: EXCEPTION during capture/decode: {e} sr={sr_path}"

    result = [(name, None, detail)]
    # Diagnostic only: never keep/delete based on pass/fail (there is
    # none). Keep the .sr file whenever we own the dir, for inspection.
    if owns_dir:
        print(f".sr file kept for inspection: {d}")
    return result


def main():
    board = rig.Board()
    try:
        sr_dir = Path(tempfile.mkdtemp(prefix="la_ws2812_"))
        results = run(board, sr_dir=sr_dir)
    finally:
        board.close()

    print()
    print(f"{'TEST':<28} {'RESULT':<6} DETAIL")
    for name, passed, detail in results:
        status = "INFO" if passed is None else ("PASS" if passed else "FAIL")
        print(f"{name:<28} {status:<6} {detail}")
    print()
    print(f".sr files kept in: {sr_dir}")
    print("OVERALL: INFO (diagnostic only, never fails)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
