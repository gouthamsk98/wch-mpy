# CH592 MicroPython — TMR-Based PWM for Motor1 (A9/A11) — Design

**Date:** 2026-07-20
**Status:** Approved
**Builds on:** Phase 2 ([spec](2026-07-18-ch592-phase2-design.md)) — `machine.PWM` on the 8-channel PWMX block.

## Goal

`machine.PWM(Pin("MOTOR1_A"))` (and `MOTOR1_B`) currently raises "no PWM" because A9/A11 aren't wired to the PWMX block. The real Poki firmware (`resources/project/sdk/api/ch_pwm.c`, cross-checked against the user-supplied authoritative `config.h`) proves the CH592 does support PWM on these pins — through a *different* peripheral, the TMR0–3 timer-PWM hardware. This work wires that peripheral into our port so it dispatches transparently through the existing `machine.PWM` API.

## Hardware facts (verified against vendored/reference source)

- TMR0–3 are four **independent** single-channel PWM generators — not a shared block like PWMX. Each has its own 26-bit period register (`R32_TMRn_CNT_END`, direct 60 MHz clock ticks, no divider) and its own 26-bit duty register (`R32_TMRn_FIFO`).
- Fixed pin mapping (`CH59x_timer.h`): TMR0→A9, TMR1→A10, TMR2→A11, TMR3→B22.
- Reference init sequence (`ch_pwm.c:timer_ledc_enable`/`timer_servo_enable`): `TMRn_PWMInit(High_Level, PWM_Times_1)` → `TMRn_PWMCycleCfg(cycle)` → `TMRn_PWMActDataWidth(duty)` → `TMRn_PWMEnable()` → `TMRn_Enable()`. Polarity and repeat-count are hardcoded in the reference (never varied) — this port does the same; not exposed to Python (YAGNI).
- Frequency: `freq = 60_000_000 / cycle`, `cycle` ∈ roughly `[2, 2^26-1]` — practical range ~0.9 Hz up to several hundred kHz (upper end limited by duty resolution, not the register). No shared-frequency constraint across the 4 channels (unlike PWMX's block-wide freq).

## Scope

All four TMR-backed pins get PWM support: A9, A10, A11, B22. A10 already carries the `IR` alias (IR receiver input) — driving PWM on it while also reading it as IR input doesn't make sense, but the port doesn't police that (same precedent as A9's UART1-console / A8's console-RX sharing, which are documented, not enforced). A note goes in `pins.c` and the tester docs.

## API

No new Python-facing class. `machine.PWM(pin, freq=..., duty_u16=...)` works identically whether `pin` is PWMX-backed or TMR-backed — the constructor checks `pin->pwm_ch` first (existing path, untouched), then `pin->tmr_ch`. `freq()`, `duty_u16()`, `duty_ns()`, `deinit()` all behave the same from the caller's side. The one visible behavioral difference (documented, not hidden): **TMR channels never raise the PWMX "freq is shared" error**, since each is independent — calling `.freq()` on a TMR-backed PWM only ever affects that one channel.

## Static-RAM constraint: zero bytes added

This is a hard constraint from the user, satisfied by construction rather than by trimming elsewhere:

- **Pin table column** (`tmr_ch`, mirroring `adc_ch`/`pwm_ch`, sentinel `PIN_NO_TMR = 0xFF`) lives in the existing `const machine_pin_obj_t machine_pin_obj[]` table — flash-resident (verified `.rodata` placement in phase 1), not RAM.
- **Per-channel cycle/duty state** does NOT need a new static side-table (unlike PWMX's `pwm_ch_duty_u16[8]`, which exists only because PWMX's shared clock forces cross-channel duty re-latching on every frequency change — a TMR channel's frequency change never affects another channel). Instead, `machine_pwm_obj_t` (already heap-allocated per Python instance) gains two fields for TMR-backed instances: `uint32_t tmr_cycle;` and reuses the existing `duty_u16` field. This cost comes out of the already-existing GC heap pool (unchanged by this work), not the static/`--print-memory-usage` budget.
- **Soft-reset cleanup**: extend `machine_pwm_deinit_all()` to unconditionally disable all four TMR peripherals (`TMRn_PWMActDataWidth(0); TMRn_PWMDisable(); TMRn_Disable();` for n=0..3), mirroring the existing PWMX cleanup's own unconditional `R8_PWM_OUT_EN = 0` (no active-mask check today) — so no new "which TMR channels are active" bitmask is needed either.

Net static-RAM delta: **0 bytes**. Verified against the phase-2 precedent (`--print-memory-usage` + heap floor `ASSERT`) as part of this task's build verification.

## Implementation surface

- **Vendor**: `CH59x_timer1.c`, `CH59x_timer2.c`, `CH59x_timer3.c` from `resources/project/sdk/StdPeriphDriver/` into `ports/ch592/wch/StdPeriphDriver/` (byte-identical copy; `CH59x_timer0.c` already vendored, unused until now). Add to `Makefile` `SRC_C`.
- **`pins.c`/`pins.h`**: add `tmr_ch` column; populate the 4 rows (A9/A10/A11/B22); `PIN_NO_TMR` sentinel; comment on A10/IR overlap.
- **`machine_pwm.c`**: extend the constructor's pin-capability check (`pwm_ch` → `tmr_ch` → error); new static helper functions for the TMR init/freq/duty sequence (`tmr_program_freq`, `tmr_apply_duty`, mirroring the existing `pwm_program_freq`/`pwm_apply_duty` naming); extend `mp_machine_pwm_freq_set`/`duty_set_u16`/`duty_set_ns`/`deinit` to dispatch on which backend the instance uses; extend `machine_pwm_deinit_all`.

## Testing

- **Math verification**: hand-compute `freq = 60_000_000 / cycle` at boundary points (min/max cycle, a representative servo-like value) the same way phase 2's servo PWM work did, checked in the task report.
- **Build verification**: `--print-memory-usage` before/after must show identical static RAM; the phase-2 heap-floor `ASSERT` must still pass.
- **Hardware verification** (if the logic analyzer is still wired up): electrical measurement of `MOTOR1_A`'s waveform (period/duty), reusing `scripts/la/` infrastructure — same rigor as phase 2's PWM/servo verification. If the LA isn't available, a bench functional check (motor spins, responds to duty changes) is the fallback, explicitly noted as lower-confidence in the task report.

## Out of scope

- Exposing `PWM_RepeatTsTypeDef` (repeat count) or polarity to Python — hardcoded to match the reference firmware's only-ever-used values.
- TMR-based input capture (`TMR0_CapInit` etc.) — unrelated peripheral mode, not needed here.
- Resolving the A10 IR/PWM pin-sharing conflict at the software level (e.g., raising an error if both are in use) — documented only, consistent with how this port already handles other pin-sharing cases.
