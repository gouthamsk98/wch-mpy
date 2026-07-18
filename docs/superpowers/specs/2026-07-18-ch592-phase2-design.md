# CH592 MicroPython Phase 2 — Servo PWM, I2C, LA Test Rig, Linker-Derived Heap

**Date:** 2026-07-18
**Status:** Approved
**Builds on:** Phase 1 ([spec](2026-07-16-ch592-phase1-machine-design.md)). Phase 1's branch `ch592-phase1` is merged to `main` first (it is fully reviewed and hardware-verified; the pending merge is executed at phase-2 kickoff), then phase 2 works on a new branch `ch592-phase2` off `main`.

## Goal

Four deliverables: (1) the GC heap becomes linker-derived and grows ~3.5 KB "for free"; (2) `machine.PWM` gains 16-bit mode for servo frequencies (50 Hz); (3) hardware `machine.I2C(0)` on the board's SDA/SCL pins; (4) an automated logic-analyzer test rig that verifies waveforms electrically — the port's hardware-truth regression suite.

New references (read-only): `resources/project/sdk/api/ch_pwm.c` (servo register recipe), `ch_i2c_bus.c` (I2C recipe), `resources/project/sdk/StdPeriphDriver/CH59x_i2c.c` (driver to vendor). Test hardware: fx2lafw-compatible 8-ch USB logic analyzer (`lsusb` 0925:3881), driven via `sigrok-cli` (user installs: `sudo apt install sigrok-cli`).

## Part 1: Linker-derived heap

- Remove `static char heap[14*1024]` from `main.c`. `gc_init()` gets the region between the end of static allocation and the stack bottom, via linker symbols (Link.ld already PROVIDEs `_end` after `.noinit` and `_heap_end` at the stack boundary — verify exact names/ordering at implementation; `.noinit`/crash_box must stay outside the heap).
- Alignment: round the start up to 4 (or MICROPY_BYTES_PER_GC_BLOCK multiple if upstream requires).
- **Link-time heap floor:** an `ASSERT(_heap_end - _end >= 16K, "GC heap below 16 KB floor")` in Link.ld fails any build whose static growth starves the heap.
- Expected result today: ~17.5 KB heap (25% more object space). Commit messages now record heap bytes + RAM%.
- Hardware verification: `import gc; gc.mem_free()` at the REPL (enable `MICROPY_PY_GC` if not already on — check; `gc` may need `MICROPY_ENABLE_GC` only).
- Stack stays 4 KB. Add to the rig's soak test a stack high-water readout (pattern-fill the stack region at boot up to the current SP, report untouched bytes via a helper or mem32 script) — measurement only, no shrink this phase.

## Part 2: Servo-capable PWM (16-bit mode)

- `machine_pwm.c`: frequency < 922 Hz selects 16-bit block mode — `PWMX_CLKCfg(div)` + `PWMX_16bit_CycleCfg(cycle)` + `PWMX_16bit_ACTOUT(ch, duty, High_Level, ENABLE)`. The canonical servo point (from `ch_pwm.c:pwm_servo_enable`): div=20, cycle=60000 → exactly 50 Hz, duty tick = 1/3 µs.
- General low-range math: choose div/cycle to hit the requested freq with cycle as large as possible for resolution (freq = 60 MHz / (div × cycle), div ∈ [1,255], cycle ∈ [2,65535]); achievable range extends to ~≥ 4 Hz (60e6/255/65535); update the out-of-range error message to the real combined range.
- ≥ 922 Hz keeps the existing 8-bit path (Cycle_255) untouched.
- Mode is block-global like frequency: mixing frequencies across modes still raises the existing shared-freq ValueError. `duty_u16` scales 0..65535 onto the active cycle with rounding; endpoints exact (0 → off, 65535 → cycle).
- `deinit()` of the last channel resets mode/freq state so the next `PWM()` may pick either mode.
- Docs: restore a real servo example (`freq=50, duty_u16=4915` = 1.5 ms; angle mapping 500–2500 µs), replacing the "not supported" notes in `docs/examples.md` §9 and `docs/manual-test-guide.md` §8. Regenerate the tester PDF.

## Part 3: Hardware machine.I2C(0) (+ SoftI2C only if free)

- Vendor `CH59x_i2c.c` + its header from `resources/project/sdk/StdPeriphDriver/` into `ports/ch592/wch/StdPeriphDriver/` (byte-identical copy, same rules as phase 0 vendoring).
- `ports/ch592/machine_i2c.c` implements the extmod hardware-I2C protocol (read `extmod/machine_i2c.c` for the exact `mp_machine_i2c_p_t` contract in v1.28.0 — transfer/transfer_single — and a hardware reference port such as samd or mimxrt). Register/init sequence from `resources/project/sdk/api/ch_i2c_bus.c` (read-only reference).
- `I2C(0)`: fixed pins SDA=B14, SCL=B15 (board's I2C connector; no remap in v1 — passing sda=/scl= raises ValueError unless they match), `freq=100000` default, 400 kHz supported. NACK → `OSError(ENODEV)` so `i2c.scan()` behaves per upstream semantics. Timeouts bounded (no infinite waits on a stuck bus; clock-stretch tolerance with a ms-scale cap).
- `SoftI2C`: enable `MICROPY_PY_MACHINE_SOFTI2C` only if the required `mp_hal_pin_*` glue (open-drain write/read on arbitrary pins) drops onto the existing Pin layer without new driver work; otherwise defer without ceremony.
- End-to-end: `i2c.scan()` over the LA (decoder must show the transactions); if an SSD1306 is attached at 0x3C, scan finds it (user confirms availability at checkpoint).

## Part 4: Logic-analyzer test rig (`scripts/la/`)

- `scripts/la/rig.py` — library combining: board control over USB CDC raw REPL (port autodetect, chunked writes ≤ 48 B / 20 ms — reuse the session-proven approach from scripts/blink_test.py lineage) and capture via `sigrok-cli --driver fx2lafw` (sample rate per test: 1 MHz for PWM/servo/UART, 4-8 MHz for I2C@400k and WS2812; capture window sized per test).
- `scripts/la/run_all.py` — sequential tests, each: arm capture → send board commands → stop → decode → assert → print PASS/FAIL:
  1. **PWM 8-bit:** 1 kHz, duty_u16=32768 on A12 (CH0). Assert period 1000 µs ±1%, high time 500 µs ±2%.
  2. **Servo:** 50 Hz on A13 (CH1), duty for 1.5 ms. Assert period 20 ms ±1%, pulse 1500 µs ±10 µs; then 1.0 ms and 2.0 ms points.
  3. **I2C:** `I2C(0).scan()` + `writeto` attempt on B14/B15 (CH2/CH3) at 100 kHz. Assert sigrok `i2c` decoder yields START + expected address bits + stop; SCL freq within 10%.
  4. **UART3:** 100-byte pattern write at 115200 on A5 (CH4). Assert sigrok `uart` decoder recovers the exact bytes (this also closes Phase 1's untested-loopback gap — the LA is the receiver; no jumper needed).
  5. **WS2812 (diagnostic only):** one red frame via the mem32 SPI recipe on A14 (CH6); report measured bit timings, no hard assert.
  6. **Stack high-water (soak add-on):** report untouched stack bytes after the suite.
- `scripts/la/WIRING.md`: CH0→A12, CH1→A13, CH2→B14, CH3→B15, CH4→A5, CH5→A4 (spare/RX), CH6→A14, GND→GND. One-page card for the bench.
- Rig failures print the decoded capture path (kept as .sr files in a temp dir) for debugging.

## Part 5: Budgets, gates, verification

- **Link gate:** heap floor ≥ 16 KB (linker ASSERT). RAM% and heap bytes recorded per commit.
- **Regression gates:** USB CDC REPL builds and answers after every task; `scripts/blink_test.py` passes at checkpoint.
- **Phase-2 exit checkpoint:** user wires the LA per WIRING.md, installs sigrok-cli, then `python3 scripts/la/run_all.py` runs green end-to-end; `gc.mem_free()` shows ≥ 16 KB free after boot.
- Static-RAM additions budget for the phase: ≤ 300 B (I2C driver statics; rig is host-side).
- Deferred (unchanged backlog): WS2812 driver, Pin.irq, USB RX back-pressure, SPI, float decision, BLE (heap gains here are BLE-compatible: the linker-derived heap shrinks automatically when BLE's static MEM_BUF arrives).
