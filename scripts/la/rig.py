#!/usr/bin/env python3
"""Logic-analyzer test rig core for the CH592 MicroPython port.

Two host-side responsibilities, kept in one small module because every LA
test needs both together:

1. ``Board`` -- talk to the board's USB-CDC REPL using the raw REPL wire
   protocol (the same conventions ``scripts/blink_test.py`` uses informally,
   generalized into a reusable ``.exec()``).
2. ``capture`` / ``edges`` / ``decode`` -- drive the fx2lafw-compatible USB
   logic analyzer via ``sigrok-cli`` and turn its output into Python data.

Stdlib + pyserial only. No firmware/board-side code lives here.

Raw REPL wire protocol (see ``docs`` at
https://docs.micropython.org/en/latest/reference/repl.html#raw-mode ):
  - ``\\x03`` interrupts whatever is currently running.
  - ``\\x01`` enters raw REPL; the board answers with a banner ending in
    ``"raw REPL; CTRL-B to exit\\r\\n>"``.
  - Each command is: write the code, write ``\\x04``. The board replies
    ``"OK"``, then stdout, then ``\\x04`` (end of stdout), then stderr (a
    traceback, or empty), then ``\\x04`` (end of stderr), then a bare ``>``
    prompt ready for the next command.
  - ``\\x02`` returns to the friendly (non-raw) REPL.

The board's USB CDC RX ring is 256 B with no flow control, so code is sent
in small chunks with gaps between them (``CHUNK_SIZE`` / ``CHUNK_GAP_S``
below) rather than as one big write.
"""
import glob
import subprocess
import sys
import time

import serial

# --- Board.exec() chunking -------------------------------------------------
CHUNK_SIZE = 48
CHUNK_GAP_S = 0.02

BAUDRATE = 115200
RAW_REPL_BANNER = b"raw REPL; CTRL-B to exit\r\n>"
HANDSHAKE_TIMEOUT_S = 3

# Extra time (beyond the requested capture length) sigrok-cli is given to
# start up, arm the device, and flush the .sr file to disk before capture()
# gives up and reports a timeout.
CAPTURE_JOIN_MARGIN_S = 10


def find_port():
    """Return the first /dev/ttyACM* device, or raise if none is present."""
    ports = sorted(glob.glob("/dev/ttyACM*"))
    if not ports:
        raise RuntimeError("no /dev/ttyACM* device found -- is the board plugged in?")
    return ports[0]


class Board:
    """A CH592 MicroPython board, talked to over USB CDC raw REPL."""

    def __init__(self, port=None):
        self.port = port or find_port()
        self.ser = serial.Serial(self.port, BAUDRATE, timeout=0.3)
        self._enter_raw_repl()

    def _read_for(self, seconds):
        """Read whatever arrives on the serial port for up to `seconds`."""
        out = b""
        deadline = time.time() + seconds
        while time.time() < deadline:
            chunk = self.ser.read(256)
            if chunk:
                out += chunk
        return out

    def _enter_raw_repl(self):
        # Interrupt any running program (e.g. a leftover blink loop) first.
        self.ser.write(b"\x03")
        self._read_for(0.3)

        self.ser.write(b"\x01")
        banner = b""
        deadline = time.time() + HANDSHAKE_TIMEOUT_S
        while time.time() < deadline:
            chunk = self.ser.read(256)
            if chunk:
                banner += chunk
                if banner.endswith(RAW_REPL_BANNER):
                    break
        if not banner.endswith(RAW_REPL_BANNER):
            raise RuntimeError(f"failed to enter raw REPL, got: {banner!r}")

    def exec(self, code, wait=8):
        """Run `code` on the board via raw REPL, return its stdout (stripped).

        Raises RuntimeError if the board reports an exception (its stderr
        stream is non-empty), or TimeoutError if no complete response is
        seen within `wait` seconds.
        """
        data = code.encode("utf-8")
        for i in range(0, len(data), CHUNK_SIZE):
            self.ser.write(data[i : i + CHUNK_SIZE])
            time.sleep(CHUNK_GAP_S)
        self.ser.write(b"\x04")

        buf = b""
        deadline = time.time() + wait
        while time.time() < deadline:
            chunk = self.ser.read(256)
            if chunk:
                buf += chunk
                if buf.count(b"\x04") >= 2:
                    break

        if not buf.startswith(b"OK"):
            raise RuntimeError(f"raw REPL: no OK ack for code {code!r}, got {buf!r}")
        if buf.count(b"\x04") < 2:
            raise TimeoutError(
                f"raw REPL: exec() timed out after {wait}s for code {code!r}, "
                f"partial response {buf!r}"
            )

        body = buf[2:]
        stdout_part, rest = body.split(b"\x04", 1)
        stderr_part, _trailing = rest.split(b"\x04", 1)
        stdout = stdout_part.decode(errors="replace")
        stderr = stderr_part.decode(errors="replace")
        if stderr.strip():
            raise RuntimeError(f"board raised an exception for code {code!r}:\n{stderr}")
        return stdout.strip()

    def close(self):
        try:
            self.ser.write(b"\x02")  # back to friendly REPL
            self._read_for(0.2)
        finally:
            self.ser.close()


def _run_sigrok(args, timeout=30):
    """Run sigrok-cli with `args`, return stdout; raise with stderr on failure."""
    cmd = ["sigrok-cli"] + args
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    except FileNotFoundError:
        raise RuntimeError("sigrok-cli not found on PATH (sudo apt install sigrok-cli)")
    except subprocess.TimeoutExpired as e:
        raise RuntimeError(f"sigrok-cli timed out after {timeout}s: {' '.join(cmd)}") from e
    if proc.returncode != 0:
        raise RuntimeError(
            f"sigrok-cli failed (exit {proc.returncode}): {' '.join(cmd)}\n"
            f"stderr:\n{proc.stderr}"
        )
    return proc.stdout


def capture(channels, samplerate, seconds, out_sr):
    """Capture `seconds` of digital signal to `out_sr` via sigrok-cli/fx2lafw.

    `channels`: dict mapping a descriptive label (unused by sigrok-cli,
    e.g. {"pwm": 0}) to the fx2lafw digital channel index (0-7, i.e. D0-D7).
    `samplerate`: sigrok-cli config string, e.g. "1MHz" or "1000000".
    `out_sr`: destination .sr path.

    This call blocks until sigrok-cli exits (it runs via subprocess.Popen,
    started immediately and joined with a generous margin over `seconds`).
    fx2lafw has no trigger worth relying on, so for one-shot stimuli (not
    needed by the PWM/servo tests here, which are continuous signals) the
    caller must arm the capture *before* issuing the board command that
    produces it -- e.g. by running capture() in a background thread,
    sleeping briefly to let sigrok-cli arm, then calling board.exec(), then
    joining the thread to get the returned path.
    """
    chan_indices = sorted(set(channels.values()))
    chan_arg = ",".join(f"D{n}" for n in chan_indices)
    time_ms = max(1, round(seconds * 1000))
    cmd = [
        "sigrok-cli",
        "--driver",
        "fx2lafw",
        "--config",
        f"samplerate={samplerate}",
        "--time",
        f"{time_ms}ms",
        "--channels",
        chan_arg,
        "-o",
        out_sr,
    ]
    # Back-to-back captures can transiently fail with "Unable to claim USB
    # interface" while the previous sigrok-cli's handle is still being
    # released (observed live on fx2lafw clones). Retry a couple of times
    # before treating it as real.
    for claim_attempt in range(3):
        try:
            proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        except FileNotFoundError:
            raise RuntimeError("sigrok-cli not found on PATH (sudo apt install sigrok-cli)")

        join_timeout = seconds + CAPTURE_JOIN_MARGIN_S
        try:
            _stdout, stderr = proc.communicate(timeout=join_timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            _stdout, stderr = proc.communicate()
            raise RuntimeError(
                f"sigrok-cli capture did not finish within {join_timeout}s: {' '.join(cmd)}\n"
                f"stderr:\n{stderr}"
            )
        if proc.returncode != 0 and "claim" in stderr and claim_attempt < 2:
            time.sleep(1.0)
            continue
        break
    if proc.returncode != 0:
        raise RuntimeError(
            f"sigrok-cli capture failed (exit {proc.returncode}): {' '.join(cmd)}\n"
            f"stderr:\n{stderr}"
        )
    return out_sr


def edges(sr_path, channel):
    """Decode digital channel `channel` (int, 0-based -> D<channel>) from
    `sr_path` into a list of (sample_index, level) transitions.

    `sample_index` is the 0-based row position in sigrok-cli's CSV dump,
    i.e. the sample count from the start of the capture -- divide by the
    capture's samplerate (in Hz) to get seconds. Only actual level changes
    are included (not the starting level, which is not itself a
    transition); consumers that need the starting level can read
    `edges(...)[0][1] ^ 1` (the transition's new level is the opposite of
    what came before it) or just re-derive it from the raw CSV if needed.

    Parsing notes (verified against sigrok-cli 0.7.2 + libsigrok 0.5.2 with
    the built-in `demo` driver, since no physical analyzer was available
    while writing this):
      - `sigrok-cli -i <file> -O csv:label=channel` is used (not the
        default `-O csv`, whose header row is just the literal string
        "logic" repeated per channel rather than the channel names) so the
        channel-name-to-column mapping below is robust regardless of the
        order channels were requested in during capture().
      - Comment/metadata lines start with ';' and are skipped; the first
        non-comment line is the header row (e.g. "D0,D1"); every line after
        that is one data row per sample, values 0/1, in requested-channel
        order.
      - No sample-number or time column is requested (sigrok-cli's `time`
        and `trigger` CSV options both default to off), so each data line
        is exactly `len(header)` comma-separated 0/1 fields.
      - Duplicate consecutive rows are NOT dropped (sigrok-cli's `dedup`
        CSV option defaults to off), so row count is a direct proxy for
        sample count -- this is required for the sample_index arithmetic
        above to be correct.
      ASSUMPTION FOR THE LIVE RUN TO VERIFY: the real fx2lafw hardware
      capture's CSV output follows this same shape (header + one row per
      sample, no extra columns) -- confirmed against the `demo` driver
      only, not the physical analyzer.
    """
    out = _run_sigrok(["-i", sr_path, "-O", "csv:label=channel"])
    header = None
    data_lines = []
    for line in out.splitlines():
        if not line or line.startswith(";"):
            continue
        if header is None:
            header = [c.strip() for c in line.split(",")]
            continue
        data_lines.append(line)

    if header is None:
        raise RuntimeError(f"no CSV header found in sigrok-cli output for {sr_path}")

    col_name = f"D{channel}"
    try:
        col = header.index(col_name)
    except ValueError:
        raise RuntimeError(f"channel {col_name} not present in CSV header {header}")

    result = []
    prev = None
    for i, line in enumerate(data_lines):
        fields = line.split(",")
        level = int(fields[col])
        if prev is not None and level != prev:
            result.append((i, level))
        prev = level
    return result


def decode(sr_path, decoder, opts=None):
    """Run a sigrok protocol decoder over `sr_path`, return its text output.

    `decoder`: sigrok decoder id, e.g. "uart" or "i2c".
    `opts`: dict of decoder options, e.g. {"rx": "D4", "baudrate": 115200},
    passed as `-P decoder:key=value:...`. Channel values must be the "D<n>"
    label string, not an int.
    """
    spec = decoder
    if opts:
        spec += ":" + ":".join(f"{k}={v}" for k, v in opts.items())
    return _run_sigrok(["-i", sr_path, "-P", spec])


if __name__ == "__main__":
    # Minimal smoke test: connect, run a trivial expression, disconnect.
    b = Board()
    print("port:", b.port)
    print("1+1 =", b.exec("print(1+1)"))
    b.close()
    sys.exit(0)
