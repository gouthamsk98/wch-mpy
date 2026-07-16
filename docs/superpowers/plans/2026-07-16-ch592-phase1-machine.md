# CH592 MicroPython Phase 1 (RAM Diet + machine + time) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Free ~2.2 KB static RAM, then add `machine.Pin/UART/PWM/ADC`, a SysTick-backed `time` module, and frozen `boot.py` support to the CH592 port.

**Architecture:** Upstream extmod `INCLUDEFILE` pattern — each peripheral is a port hook file compiled into `extmod/machine_*.c` scaffolding (`micropython/ports/samd` is the structural reference). Peripheral instances live in the GC heap; static RAM growth budget for the whole phase is ~300 B.

**Tech Stack:** MicroPython v1.28.0 (submodule), vendored WCH CH59x SDK (`ports/ch592/wch/`), WCH xPack GCC 12.2.0 via `CROSS_COMPILE = ../../tools/riscv-gcc/bin/riscv-wch-elf-`, `wchisp` flashing.

## Global Constraints

- **RAM hard gate:** every link runs `-Wl,--print-memory-usage` (already in LDFLAGS); RAM ≤ 100% of 26624 B with the **14 KB** heap. Record RAM/flash numbers in every commit message (same format as prior commits).
- **Regression gate:** the USB CDC REPL must still build after every task; hardware re-verification happens once, at Task 8.
- `resources/Poki/` is read-only reference; never modified, never `#include`d by the build. `micropython/` submodule never modified.
- Port files compile warning-free under `-Wall`. Vendored SDK files keep their existing `-Wno` handling.
- Where this plan's literal code conflicts with upstream v1.28.0 (macro names, protocol signatures), **upstream wins** — read the corresponding `extmod/` scaffold and `ports/samd/` hook file first, then adapt.
- Pin/channel numbers for UART/PWM/ADC **must be verified against `ports/ch592/wch/StdPeriphDriver/inc/` headers and the Poki reference code** (`resources/Poki/sdk/api/ch_pwm.c`, `ch_adc.c`) before use — do not trust this plan's examples blindly; the SFR header is authoritative. Note: several vendored headers contain GBK-encoded comments that trip grep's binary heuristic — use `grep -a`.
- Hardware steps live only in Task 8; never fake hardware results.

---

### Task 1: RAM diet

**Files:**
- Modify: `ports/ch592/main.c` (heap size)
- Modify: `ports/ch592/usb_cdc.c` (`ep0_send_buf`, `USB_IRQ_FLAG_NUM`, EP4 comment)

**Interfaces:**
- Produces: 14 KB heap (`static char heap[14 * 1024];`), ~3.9 KB free static RAM for later tasks. No API changes.

- [ ] **Step 1: Shrink the heap.** In `ports/ch592/main.c` change `static char heap[16 * 1024];` → `static char heap[14 * 1024];`.

- [ ] **Step 2: Right-size `ep0_send_buf`.** In `ports/ch592/usb_cdc.c` find `ep0_send_buf` (currently 256 B). Change its size to 128 and add a comment: largest payload ever staged is the 67-byte CDC configuration descriptor; 128 leaves headroom for string descriptors. Then check every `memcpy`/staging site into `ep0_send_buf` for a length that could exceed 128 (string descriptors are the risk — compute the largest one from the descriptor tables; if any exceeds 128, clamp at the staging site the way the original clamped at 256).

- [ ] **Step 3: Bump the IRQ event queue.** Find `USB_IRQ_FLAG_NUM` (or the literal `4` sizing `usb_irq_flag/pid/len`); set depth to 8. Verify the write-index wrap arithmetic uses the constant, not a hard-coded 4.

- [ ] **Step 4: Comment the EP4 landmine.** At `Ep0Buffer`'s definition add: `// NOTE: R8_UEP4_1_MOD enables EP4 TX whose DMA window is Ep0Buffer+64. EP4 IN must never be armed while this buffer is 64 B — resize to 2*MAX_PACKET_SIZE first.`

- [ ] **Step 5: Build & verify.** `cd ports/ch592 && make -j`. Expected: clean link; RAM drops from 24828 B to ≈ 22640 B (−2048 heap, −128 buffer, +12 queue, ±alignment). Confirm with the printed memory table.

- [ ] **Step 6: Commit** with before/after numbers:

```bash
git add ports/ch592
git commit -m "ports/ch592: RAM diet — 14KB heap, 128B ep0_send_buf, 8-deep IRQ queue

RAM: <new>/26624 B (<pct>%), was 24828 B (93.25%)"
```

---

### Task 2: SysTick time base + time module

**Files:**
- Modify: `ports/ch592/mphalport.h` (real ticks/delay decls)
- Modify: `ports/ch592/mphalport.c` (SysTick init, handler, ticks, delays)
- Create: `ports/ch592/modtime.c`
- Modify: `ports/ch592/mpconfigport.h` (enable `MICROPY_PY_TIME`)
- Modify: `ports/ch592/Makefile` (add `modtime.c` to `SRC_QSTR` if the extmod scaffold requires — check how samd's Makefile handles it)

**Interfaces:**
- Consumes: weak `SysTick_Handler` slot in `wch/Startup/startup_CH592.S:36`; `SysTick` register struct in `wch/RVMSIS/core_riscv.h` (64-bit CNT/CMP, CTLR bits `SysTick_CTLR_INIT`, `_MODE`, `_STRE`; read the header — this core's SysTick is WCH-flavored, not ARM).
- Produces (later tasks + REPL rely on): `mp_hal_ticks_ms(void)`, `mp_hal_ticks_us(void)`, `mp_hal_delay_ms(mp_uint_t)`, `mp_hal_delay_us(mp_uint_t)` — real implementations replacing the phase-0 stubs.

- [ ] **Step 1: Read first.** `micropython/extmod/modtime.c` (the scaffold: what `MICROPY_PY_TIME_INCLUDEFILE` must provide — for tick-only ports it is nearly nothing), `micropython/ports/samd/modtime.c`, and `wch/RVMSIS/core_riscv.h` SysTick section.

- [ ] **Step 2: SysTick driver in `mphalport.c`.** Configure SysTick free-running at HCLK (60 MHz), compare-match every 1 ms, IRQ increments a counter:

```c
#include "CH59x_common.h"

static volatile uint32_t systick_ms;

void systick_init(void) {
    SysTick->CMP = (FREQ_SYS / 1000) - 1;   // 1 ms
    SysTick->CNT = 0;
    SysTick->SR = 0;
    SysTick->CTLR = SysTick_CTLR_INIT | SysTick_CTLR_STRE
                  | SysTick_CTLR_STCLK | SysTick_CTLR_STIE | SysTick_CTLR_STE;
    PFIC_EnableIRQ(SysTick_IRQn);
}

__attribute__((interrupt("WCH-Interrupt-fast")))
void SysTick_Handler(void) {
    SysTick->SR = 0;
    systick_ms++;
}

mp_uint_t mp_hal_ticks_ms(void) {
    return systick_ms;
}

mp_uint_t mp_hal_ticks_us(void) {
    uint32_t ms0, ms1, cnt;
    do {                       // overflow-safe read
        ms0 = systick_ms;
        cnt = (uint32_t)SysTick->CNT;
        ms1 = systick_ms;
    } while (ms0 != ms1);
    return ms0 * 1000 + cnt / (FREQ_SYS / 1000000);
}

void mp_hal_delay_ms(mp_uint_t ms) {
    uint32_t start = systick_ms;
    while ((uint32_t)(systick_ms - start) < ms) {
        extern void usb_cdc_task(void);
        usb_cdc_task();          // keep USB + Ctrl-C alive
        mp_handle_pending(true); // raises KeyboardInterrupt if scheduled
    }
}
```
Exact CTLR bit names/semantics: **verify against `core_riscv.h`** (names above are from its `SysTick_CTLR_*` defines; the up/down count mode and reload behavior differ from ARM — STRE is auto-reload on compare). If CNT counts up from 0 and auto-reloads at CMP, the `ticks_us` math above is right; if it counts down, invert. Call `systick_init()` from `main()` right after `UART1_DefInit()`.

- [ ] **Step 3: Fix `mp_hal_delay_us` truncation** in `mphalport.h` (reviewer-flagged): chunk values > 65535:

```c
static inline void mp_hal_delay_us(mp_uint_t us) {
    extern void mDelayuS(uint16_t t);
    while (us > 60000) { mDelayuS(60000); us -= 60000; }
    mDelayuS(us);
}
```
Move `mp_hal_ticks_ms` out of `mphalport.h` (it's now real, in `mphalport.c`) — declare it there instead.

- [ ] **Step 4: `modtime.c` + config.** Create `ports/ch592/modtime.c` modeled on samd's (tick-only: no RTC, so provide the minimal localtime/time stubs the scaffold demands — check what `extmod/modtime.c` requires when `MICROPY_PY_TIME_TIME_TIME_NS` is 0). In `mpconfigport.h`:

```c
#define MICROPY_PY_TIME (1)
#define MICROPY_PY_TIME_INCLUDEFILE "ports/ch592/modtime.c"
```
(plus whatever tick-enable macros upstream requires — samd's mpconfigport.h is the checklist).

- [ ] **Step 5: Build.** `make -j` → clean link, RAM delta ≤ ~50 B vs Task 1. `import time` must appear in the qstr build without error.

- [ ] **Step 6: Commit** (`ports/ch592: SysTick time base + time module`, numbers in body).

---

### Task 3: pins table + machine.Pin + modmachine skeleton

**Files:**
- Create: `ports/ch592/pins.h`, `ports/ch592/pins.c`
- Create: `ports/ch592/machine_pin.c`
- Create: `ports/ch592/modmachine.c`
- Modify: `ports/ch592/mpconfigport.h`, `ports/ch592/Makefile`

**Interfaces:**
- Consumes: `GPIOA_ModeCfg/GPIOB_ModeCfg`, `GPIOA_SetBits/ResetBits/ReadPortPin` etc. from `wch/StdPeriphDriver/inc/CH59x_gpio.h`.
- Produces (Tasks 4–6 rely on): `typedef struct { qstr name; uint8_t port; uint32_t mask; uint8_t adc_ch; uint8_t pwm_ch; } machine_pin_obj_t;` ROM table `machine_pin_obj[]` in pins.c; lookup `const machine_pin_obj_t *pin_find(mp_obj_t obj);` (accepts Pin object or string like "A9"); sentinel `PIN_NO_ADC`/`PIN_NO_PWM` = 0xFF. The Pin type is `machine_pin_type`.

- [ ] **Step 1: Read first.** `ports/samd/machine_pin.c` + `ports/samd/modmachine.c` + `extmod/modmachine.c` (what `MICROPY_PY_MACHINE_INCLUDEFILE` must define: `mp_machine_get_freq`, `mp_machine_set_freq`, `mp_machine_idle`, `mp_machine_unique_id`, reset hooks — exact set per the `#if` guards you enable).

- [ ] **Step 2: pins table.** `pins.h` declares the struct + `pin_find`; `pins.c` defines a ROM table for GPIOA PA0–PA15 and GPIOB PB0–PB23 (verify PB range in `CH592SFR.h` with `grep -a GPIOB`). ADC/PWM capability columns filled from `CH59x_adc.h` channel comments and `resources/Poki/sdk/api/ch_pwm.c` mapping (read them; fill only what the datasheet confirms — unknown = sentinel).

- [ ] **Step 3: machine.Pin.** Implement `machine_pin.c` following samd's structure: `Pin(id, mode=-1, pull=-1, value=None)` where id is `"A9"`-style string, index into the table, or an existing Pin; modes `IN`/`OUT`/`OPEN_DRAIN` map to `GPIO_ModeIN_Floating`, `GPIO_ModeOut_PP_5mA`, open-drain mode from `CH59x_gpio.h`; pulls map to `GPIO_ModeIN_PU`/`GPIO_ModeIN_PD`. Implement print, `init`, `value`, `on`, `off`, and the pin protocol (`mp_pin_p_t` ioctl) so `machine.Signal` etc. work. Pin objects ARE the ROM table entries (return `MP_OBJ_FROM_PTR(&machine_pin_obj[i])`) — zero heap per pin.

- [ ] **Step 4: modmachine.** `modmachine.c` provides: `mp_machine_get_freq` → `MP_OBJ_NEW_SMALL_INT(FREQ_SYS)`; `mp_machine_set_freq` → raise `NotImplementedError`; `mp_machine_idle` → `usb_cdc_task()` + `__WFI()`-equivalent skipped (just the task pump; WFI interacts with USB — defer); `mp_machine_unique_id` → read the 6-byte MAC from flash via `GetMACAddress()` (in `ISP592.h`); machine.reset → `SYS_ResetExecute()` (check name in `CH59x_sys.h`). In `mpconfigport.h`:

```c
#define MICROPY_PY_MACHINE (1)
#define MICROPY_PY_MACHINE_INCLUDEFILE "ports/ch592/modmachine.c"
#define MICROPY_PY_MACHINE_PIN_MAKE_NEW mp_pin_make_new
#define MICROPY_PY_MACHINE_RESET (1)
```
(exact extra-entries mechanism for registering the Pin type in the machine module: copy samd's `MICROPY_PY_MACHINE_EXTRA_ENTRIES` pattern.)

- [ ] **Step 5: Makefile.** Add `pins.c machine_pin.c` to `SRC_C`; add `modmachine.c machine_pin.c` (and the extmod scaffolds if not already in `PY_CORE_O`) to `SRC_QSTR` per samd's Makefile conventions.

- [ ] **Step 6: Build.** `make -j` → clean; RAM delta expected < 100 B (ROM table is flash-resident `const`). Grep the map: `grep -a "machine_pin_obj" build/firmware.map` — must land in FLASH, not RAM; if it's in `.data`, a missing `const` is the bug.

- [ ] **Step 7: Commit** (`ports/ch592: machine module with Pin (extmod framework)`, numbers in body).

---

### Task 4: machine.UART

**Files:**
- Create: `ports/ch592/machine_uart.c`
- Modify: `ports/ch592/mpconfigport.h` (`MICROPY_PY_MACHINE_UART*`), `ports/ch592/Makefile`

**Interfaces:**
- Consumes: `pin_find` from Task 3; UART0/2/3 SDK functions (`UARTx_DefInit`, `UARTx_BaudRateCfg`, `UARTx_ByteTrigCfg`, `UARTx_INTCfg`, FIFO registers `R8_UARTx_RFC/_RBR/_THR/_TFC/_LSR` — verify each in `CH592SFR.h`); weak `UART0/2/3_IRQHandler` vector slots; GC heap (`m_new`) for RX rings.
- Produces: `machine.UART(id, ...)` for id ∈ {0,2,3}; `UART(1)` raises `ValueError("UART(1) is the console")`.

- [ ] **Step 1: Read first.** `extmod/machine_uart.c` (protocol function list) and `ports/samd/machine_uart.c` (a complete ring-buffer implementation to crib the structure from — it uses `shared/runtime/mpirq` optionally; skip IRQ callbacks, we only need the ring). Protocol functions to implement: `mp_machine_uart_print`, `_init_helper`, `_make_new`, `_deinit`, `_any`, `_txdone`, `_read`, `_write`, `_ioctl` (check the exact required set — it's the functions `extmod/machine_uart.c` calls under the options you enable; disable `sendbreak`/`irq` options in mpconfigport.h to shrink the contract).

- [ ] **Step 2: Implement.** Per-instance struct holds uart id, register base choice (use small dispatch switch — the SDK duplicates functions per UART rather than parameterizing), config, and heap-allocated ring (`self->rxbuf = m_new(uint8_t, rxbuf_len)`). Constructor: validate id (0/2/3), default 115200 8N1, `rxbuf=64`; configure GPIO for that UART's default pins (verify pin mapping via `grep -a -B2 -A2 "UART0\|UART2\|UART3" ports/ch592/wch/StdPeriphDriver/inc/CH59x_uart.h` and the SFR header; Poki used UART3 with PA5 area pins — confirm); enable RX FIFO-trigger + line-status IRQ via `UARTx_INTCfg`, `PFIC_EnableIRQ(UARTx_IRQn)`. IRQ handlers (one per UART, `WCH-Interrupt-fast`, thin): drain RX FIFO into the ring, drop on full. `_read`: block with timeout (default `timeout=0` → non-blocking per upstream semantics — check extmod defaults) pulling from ring with IRQs briefly masked around index updates; `_write`: blocking FIFO stuff; `_any`: ring count; `_ioctl`: POLL_RD when ring non-empty, POLL_WR when TX FIFO not full.
**Interrupt-safety rule:** ring indices `volatile`; consumer masks that UART's IRQ (PFIC_DisableIRQ/EnableIRQ) only around the index read-modify-write, never around copies.

- [ ] **Step 3: Config.** `mpconfigport.h`: `MICROPY_PY_MACHINE_UART (1)`, `MICROPY_PY_MACHINE_UART_INCLUDEFILE "ports/ch592/machine_uart.c"`, leave `_SENDBREAK`/`_IRQ`/`_READCHAR` options 0 unless the scaffold demands them. Makefile: add to `SRC_QSTR` (extmod scaffold is already compiled via `extmod.mk`).

- [ ] **Step 4: Build.** `make -j` clean; RAM delta < 100 B static (rings are heap). Check the map for accidental static buffers.

- [ ] **Step 5: Commit** (`ports/ch592: machine.UART for UART0/2/3`, numbers in body).

---

### Task 5: machine.PWM

**Files:**
- Create: `ports/ch592/machine_pwm.c`
- Modify: `ports/ch592/mpconfigport.h`, `ports/ch592/Makefile`

**Interfaces:**
- Consumes: `pin_find` (+ `pwm_ch` column) from Task 3; SDK `PWMX_CLKCfg`, `PWMX_CycleCfg`/`PWMX_16bit_CycleCfg`, `PWMX_ACTOUT(ch, duty, polarity, ENABLE/DISABLE)` from `CH59x_pwm.h`; `resources/Poki/sdk/api/ch_pwm.c` as the worked example of channel↔pin↔GPIO-mode setup.
- Produces: `machine.PWM(pin, freq=1000, duty_u16=0)`.

- [ ] **Step 1: Read first.** `extmod/machine_pwm.c` (required protocol: `mp_machine_pwm_print/_make_new/_deinit/_freq_get/_freq_set/_duty_get_u16/_duty_set_u16` — duty_ns optional, disable it) and `ports/samd/machine_pwm.c`; then `CH59x_pwm.h` + Poki's `ch_pwm.c` for the real init sequence (clock config, cycle range, polarity).

- [ ] **Step 2: Implement with the block-global freq rule.** File-scope state: `static uint32_t pwm_block_freq; static uint8_t pwm_active_mask;`. `freq_set`: if `pwm_active_mask` has other channels and requested freq ≠ `pwm_block_freq` → `mp_raise_ValueError(MP_ERROR_TEXT("PWM freq is shared; deinit other channels first"))`; else program divider + cycle (`PWMX_CLKCfg(FREQ_SYS / (freq * cycle))` — derive from how ch_pwm.c computes it; cycle 255 for 8-bit duty resolution). `duty_set_u16`: scale 0–65535 → 0–cycle with rounding, `PWMX_ACTOUT(ch, duty8, High_Level, ENABLE)`. `deinit`: `PWMX_ACTOUT(ch, 0, High_Level, DISABLE)`, clear mask bit; when mask hits 0, reset `pwm_block_freq = 0`. Constructor: `pin_find`, check `pwm_ch != PIN_NO_PWM`, set GPIO to PP output, mark mask.

- [ ] **Step 3: Config + build.** `MICROPY_PY_MACHINE_PWM (1)` + `_INCLUDEFILE`; SRC_QSTR. `make -j` clean; static delta ≤ 16 B (the two file-scope vars).

- [ ] **Step 4: Commit** (`ports/ch592: machine.PWM on the PWMX block`, numbers in body).

---

### Task 6: machine.ADC

**Files:**
- Create: `ports/ch592/machine_adc.c`
- Modify: `ports/ch592/mpconfigport.h`, `ports/ch592/Makefile`

**Interfaces:**
- Consumes: `pin_find` (+ `adc_ch` column); SDK `ADC_ExtSingleChSampInit(SampleFreq_3_2, ADC_PGA_0)`, `ADC_ChannelCfg(ch)`, `ADC_ExcutSingleConver()` (12-bit result), `ADC_DataCalib_Rough()` (name-check in `CH59x_adc.h`) — plus `ADC_InterBATSampInit()` for the battery channel.
- Produces: `machine.ADC(pin).read_u16()`; `machine.ADC(machine.ADC.CORE_VBAT)` if extmod's class-constant mechanism is available (samd exposes extra constants via `MICROPY_PY_MACHINE_ADC_CLASS_CONSTANTS` or table entries — check; if unsupported cleanly, VBAT is dropped, pin-only).

- [ ] **Step 1: Read first.** `extmod/machine_adc.c` (protocol: `mp_machine_adc_print/_make_new/_read_u16`, options for `_deinit`/block off) and `ports/samd/machine_adc.c`; `CH59x_adc.h` for channel↔pin comments (`grep -a` — GBK).

- [ ] **Step 2: Implement.** Lazy one-time init (`static bool adc_inited`): `ADC_ExtSingleChSampInit` + rough calibration once, offset stored. `read_u16`: `ADC_ChannelCfg(self->ch); uint16_t raw = ADC_ExcutSingleConver();` apply calibration offset, clamp, return `raw * 65535 / 4095` (verify 12-bit max — if the SDK returns 12-bit in a 16-bit reg with sign quirks, follow `ch_adc.c`'s handling). Constructor: `pin_find`, require `adc_ch != PIN_NO_ADC`, set pin to floating input (`GPIO_ModeIN_Floating`).

- [ ] **Step 3: Config + build.** `MICROPY_PY_MACHINE_ADC (1)` + `_INCLUDEFILE`; SRC_QSTR. `make -j` clean; static delta ≤ 8 B.

- [ ] **Step 4: Commit** (`ports/ch592: machine.ADC single-shot reads`, numbers in body).

---

### Task 7: frozen boot.py

**Files:**
- Create: `ports/ch592/manifest.py`, `ports/ch592/modules/boot.py`
- Modify: `ports/ch592/Makefile`, `ports/ch592/mpconfigport.h`, `ports/ch592/main.c`

**Interfaces:**
- Consumes: `py/mkrules.mk` FROZEN_MANIFEST machinery (needs `mpy-cross` host tool built).
- Produces: frozen `boot.py` executed at startup before the REPL.

- [ ] **Step 1: Build mpy-cross once.** `make -C ../../micropython/mpy-cross -j` (host gcc). Verify: `../../micropython/mpy-cross/build/mpy-cross --version`.

- [ ] **Step 2: Manifest + module.** `manifest.py`: `freeze("$(PORT_DIR)/modules")`. `modules/boot.py`: `# boot.py — frozen into flash; runs before the REPL` (comment only). Makefile: `FROZEN_MANIFEST ?= manifest.py` **before** the `include $(TOP)/py/py.mk` line (mkrules keys off it; samd/minimal Makefiles show placement). mpconfigport.h: the frozen defines mkrules doesn't auto-set — check `py/mkrules.mk:205` block; typically `MICROPY_MODULE_FROZEN_MPY (1)` + `MICROPY_QSTR_EXTRA_POOL mp_qstr_frozen_const_pool` are injected automatically via CFLAGS; add manually only if the build errors ask for them. Also now enable `#define MICROPY_ENABLE_EXTERNAL_IMPORT (1)` (needed for import of frozen modules; `mp_lexer_new_from_file` stub stays — frozen import doesn't hit the filesystem).

- [ ] **Step 3: Execute at boot.** In `main.c` after `mp_init()` + `usb_cdc_set_mp_ready(true)`:

```c
pyexec_frozen_module("boot.py", false);
```
(signature check: `shared/runtime/pyexec.h` — second arg is `allow_keyboard_interrupt` in v1.28; errors print and fall through to the REPL).

- [ ] **Step 4: Build & prove frozenness.** `make -j` clean. Evidence: `grep -a "frozen" build/genhdr/*.h | head` shows the frozen pool; RAM delta ≤ 50 B (qstr pool pointer); flash grows slightly.

- [ ] **Step 5: Commit** (`ports/ch592: frozen boot.py support`, numbers in body).

---

### Task 8: Hardware checkpoint — Phase 1 exit (USER REQUIRED)

**Files:**
- Modify: `README.md` (status checklist, machine-module examples)

**Interfaces:**
- Consumes: `make flash` (user puts board in ISP bootloader mode), USB CDC REPL at `/dev/ttyACM0`.

- [ ] **Step 1: Flash.** User holds BOOT + replug; `make flash`.

- [ ] **Step 2: REPL regression.** Banner, `1+1`, Ctrl-C on `while True: pass`, Ctrl-D soft reboot with USB alive. (Also closes the outstanding Phase-0 Ctrl-C/Ctrl-D confirmation.)

- [ ] **Step 3: time (T).** `import time; time.ticks_ms()` twice ≥ 5 s apart (monotonic, delta ≈ wall clock); `time.sleep(1)` ≈ 1 s; Ctrl-C breaks `time.sleep(30)` promptly.

- [ ] **Step 4: Pin (P).** Identify a Poki LED pin from `resources/Poki` (grep its `led`/`gpio` init) — user may know it directly. `from machine import Pin; p = Pin("<led>", Pin.OUT); p.on(); p.off()` — visible change.

- [ ] **Step 5: UART (U).** Jumper UART3 TX↔RX (pins from Task 4's verified mapping; tell the user exactly which two pads). `u = UART(3); u.write(b"hello"); time.sleep_ms(50); u.read()` → `b'hello'`.

- [ ] **Step 6: PWM (W).** On the LED pin (if PWM-capable): duty sweep `for d in range(0,65536,8192): pwm.duty_u16(d); time.sleep_ms(200)` — visible brightness ramp. Then `PWM(other_pin, freq=2000)` while first is active at 1000 → expect `ValueError`.

- [ ] **Step 7: ADC (A).** `ADC(pin).read_u16()` on a known rail or the VBAT channel — value within ±10% of expected; two reads within 5%.

- [ ] **Step 8: Soak.** If time permits: `../../micropython/tests/run-tests.py --device /dev/ttyACM0 -d basics` from `ports/ch592` (path-check the runner's invocation; skip gracefully if the harness needs features we don't have — record which).

- [ ] **Step 9: README + final commit.** Update status checklist (Phase 1 done), add a short "Using machine" example block. Commit: `Phase 1 complete: machine + time verified on hardware` with final RAM/flash numbers.

---

## After Phase 1

Phase 1.5 candidates (tracked in ledger, each needs its own spec/plan): `Pin.irq`, USB RX back-pressure, I2C/SPI, float decision, BLE (major RAM renegotiation).
