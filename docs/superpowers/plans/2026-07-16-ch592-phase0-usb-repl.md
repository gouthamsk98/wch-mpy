# CH592 MicroPython Phase 0 (USB CDC REPL) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A MicroPython firmware for the WCH CH592 (Poki board) that enumerates as a USB CDC serial device and answers REPL commands (`1+1`, `print("hi")`) over `/dev/ttyACM*`.

**Architecture:** MicroPython `ports/minimal` skeleton grafted onto the vendored WCH EVT SDK (StdPeriphDriver). REPL stdio binds to a CDC-ACM driver adapted from Poki's proven `main/usb.c` (IRQ captures events, a pump function drains them). UART1 (TX PA9) is the debug/fault console and REPL fallback.

**Tech Stack:** MicroPython (git submodule, latest stable tag), riscv-none-elf GCC 12 at `/opt/gcc-riscv/RISC-V_Embedded_GCC12/bin/`, `-march=rv32imac -mabi=ilp32`, newlib-nano, `wchisp` for flashing.

## Global Constraints

- **RAM budget (hard):** 26 KB total. Every link must run with `-Wl,--print-memory-usage`; **RAM usage must stay ≤ 100%** with the 16 KB heap + 4 KB stack in place. If a task pushes RAM over, shrink `MICROPY_HEAP_SIZE`-equivalent (the static `heap[]` in `main.c`) to 14 KB before any other remedy, and record the numbers in the commit message.
- **Flash budget (soft):** 448 KB — not a concern; do not trade RAM to save flash.
- Toolchain flags must match the Poki reference: `-march=rv32imac -mabi=ilp32 -mcmodel=medany -msmall-data-limit=8 -mno-save-restore -Os -fsigned-char -ffunction-sections -fdata-sections`.
- `resources/Poki/` is read-only reference material — never modify it, never `#include` from it.
- Register/API names cited from the SDK (e.g. `R8_UART1_RFC`) were taken from the CH58x-family convention; when a name fails to compile, find the equivalent in `ports/ch592/wch/StdPeriphDriver/inc/CH592SFR.h` rather than inventing one.
- Hardware steps (flashing, REPL interaction) need the user at the board — pause and ask; never fake the result.

---

### Task 1: MicroPython submodule + repo scaffold

**Files:**
- Create: `.gitmodules`, `micropython/` (submodule)
- Create: `ports/ch592/` (empty dir established by later tasks)

**Interfaces:**
- Produces: `micropython/` checked out at the latest stable `v1.x.y` tag; `$(MPTOP)` target for the port Makefile.

- [ ] **Step 1: Add the submodule**

```bash
cd /home/gsk/Desktop/code/wch-mpy
git submodule add https://github.com/micropython/micropython.git micropython
```

- [ ] **Step 2: Pin to the latest stable release tag (no `-rc`, no preview)**

```bash
cd micropython
git checkout "$(git tag -l 'v1.*' --sort=-v:refname | grep -Ev 'rc|preview' | head -1)"
git describe --tags   # note this tag for the commit message
cd ..
```

- [ ] **Step 3: Sanity-check the port prerequisites exist in this MicroPython version**

```bash
ls micropython/ports/minimal/main.c micropython/py/nlrrv32.c micropython/shared/runtime/pyexec.c
python3 --version
```
Expected: all three files listed; python3 ≥ 3.8 (qstr generation needs it). If `py/nlrrv32.c` is missing, note it — Task 3 must then add `#define MICROPY_NLR_SETJMP (1)` to `mpconfigport.h`.

- [ ] **Step 4: Commit**

```bash
git add .gitmodules micropython
git commit -m "Add MicroPython submodule pinned to <tag from step 2>"
```

---

### Task 2: Vendor the WCH EVT SDK subset

**Files:**
- Create: `ports/ch592/wch/` — copied from `resources/Poki/sdk/`

**Interfaces:**
- Produces: `wch/Startup/startup_CH592.S` (entry + vector table with weak `USB_IRQHandler`), `wch/Ld/Link.ld` (4 KB stack), `wch/StdPeriphDriver/` (drivers + `inc/` headers + `libISP592.a`), `wch/RVMSIS/core_riscv.{c,h}`. All later tasks compile against these paths.

- [ ] **Step 1: Copy the subset (never reference resources/Poki from the build)**

```bash
cd /home/gsk/Desktop/code/wch-mpy
mkdir -p ports/ch592/wch/{Startup,Ld,RVMSIS,StdPeriphDriver}
cp resources/Poki/sdk/Startup/startup_CH592.S ports/ch592/wch/Startup/
cp resources/Poki/sdk/Ld/Link.ld              ports/ch592/wch/Ld/
cp resources/Poki/sdk/RVMSIS/core_riscv.[ch]  ports/ch592/wch/RVMSIS/
cp -r resources/Poki/sdk/StdPeriphDriver/inc  ports/ch592/wch/StdPeriphDriver/
cp resources/Poki/sdk/StdPeriphDriver/libISP592.a ports/ch592/wch/StdPeriphDriver/
for f in sys clk gpio pwr uart0 uart1 uart2 uart3 usbdev adc pwm timer0; do
  cp "resources/Poki/sdk/StdPeriphDriver/CH59x_${f}.c" ports/ch592/wch/StdPeriphDriver/ 2>/dev/null || echo "missing: CH59x_${f}.c"
done
```
Expected: no `missing:` lines (if `timer0` variant differs, list `resources/Poki/sdk/StdPeriphDriver/` and copy the timer file that exists). ADC/PWM/timer are copied now for Phase 1 but NOT compiled in Phase 0.

- [ ] **Step 2: Grow the stack to 4 KB**

In `ports/ch592/wch/Ld/Link.ld` change line 3:

```
__stack_size = 4096;
```
(was `__stack_size = 512;`)

- [ ] **Step 3: Commit**

```bash
git add ports/ch592/wch
git commit -m "Vendor CH592 EVT SDK subset; 4KB stack"
```

---

### Task 3: Buildable minimal port, REPL on UART1

**Files:**
- Create: `ports/ch592/Makefile`
- Create: `ports/ch592/mpconfigport.h`
- Create: `ports/ch592/mphalport.h`
- Create: `ports/ch592/mphalport.c`
- Create: `ports/ch592/main.c`
- Create: `ports/ch592/qstrdefsport.h`
- Test: `make` in `ports/ch592` links `build/firmware.elf` within RAM budget

**Interfaces:**
- Consumes: `wch/` tree from Task 2; `micropython/` from Task 1.
- Produces: `int mp_hal_stdin_rx_chr(void)` and `mp_uint_t mp_hal_stdout_tx_strn(const char *str, mp_uint_t len)` in `mphalport.c` (Task 6 rewires their bodies); `make` / `make flash` targets; static `heap[16*1024]` in `main.c`.

**Reference first:** open `micropython/ports/minimal/{Makefile,main.c,mpconfigport.h,uart_core.c}` and `micropython/docs/develop/porting.rst`. Our files below follow the same shape; where upstream has drifted from this plan (macro renamed, signature changed), match upstream, not the plan.

- [ ] **Step 1: Write `ports/ch592/qstrdefsport.h`**

```c
// qstrs specific to this port - none yet
```

- [ ] **Step 2: Write `ports/ch592/mpconfigport.h`**

Start from `micropython/ports/minimal/mpconfigport.h` (copy it), then make sure the following settings end up with these values (add or edit; keep the rest of minimal's content, including its `mp_int_t`/`mp_uint_t` typedefs and `MICROPY_HW_BOARD_NAME` block):

```c
#define MICROPY_HW_BOARD_NAME "Poki-CH592"
#define MICROPY_HW_MCU_NAME "WCH-CH592"

#define MICROPY_CONFIG_ROM_LEVEL (MICROPY_CONFIG_ROM_LEVEL_MINIMUM)

#define MICROPY_ENABLE_COMPILER (1)
#define MICROPY_ENABLE_GC (1)
#define MICROPY_HELPER_REPL (1)
#define MICROPY_KBD_EXCEPTION (1)
#define MICROPY_ERROR_REPORTING (MICROPY_ERROR_REPORTING_TERSE)
#define MICROPY_FLOAT_IMPL (MICROPY_FLOAT_IMPL_NONE)
#define MICROPY_LONGINT_IMPL (MICROPY_LONGINT_IMPL_MPZ)
```
Delete any `MICROPY_MIN_USE_STM32_MCU` / Cortex-specific blocks. If Task 1 found no `py/nlrrv32.c`, also add `#define MICROPY_NLR_SETJMP (1)`.

- [ ] **Step 3: Write `ports/ch592/mphalport.h`**

```c
#pragma once
#include "py/mpconfig.h"

static inline mp_uint_t mp_hal_ticks_ms(void) {
    return 0; // no time module in phase 0
}
static inline void mp_hal_delay_us(mp_uint_t us) {
    extern void DelayUs(uint16_t t); // wch SDK
    DelayUs(us);
}
```
(`mp_hal_set_interrupt_char` comes from `shared/runtime/interrupt_char.c` — do not stub it here. If upstream's `shared/runtime/pyexec.c` needs more `mp_hal_*` symbols at link time, implement them in `mphalport.c` following `ports/minimal`.)

- [ ] **Step 4: Write `ports/ch592/mphalport.c` (UART1 stdio — Task 6 replaces bodies)**

```c
#include "py/mpconfig.h"
#include "py/mphal.h"
#include "CH59x_common.h"

// Receive single character, blocking until one is available.
int mp_hal_stdin_rx_chr(void) {
    for (;;) {
        if (R8_UART1_RFC) { // RX FIFO count > 0
            return R8_UART1_RBR;
        }
    }
}

// Send the string of given length.
mp_uint_t mp_hal_stdout_tx_strn(const char *str, mp_uint_t len) {
    UART1_SendString((uint8_t *)str, (uint16_t)len);
    return len;
}
```
If `R8_UART1_RFC`/`R8_UART1_RBR` don't compile, grep `wch/StdPeriphDriver/inc/CH592SFR.h` for the UART1 FIFO-count and RX-buffer register names and use those.

- [ ] **Step 5: Write `ports/ch592/main.c`**

```c
#include "py/compile.h"
#include "py/gc.h"
#include "py/mperrno.h"
#include "py/runtime.h"
#include "py/stackctrl.h"
#include "shared/runtime/gchelper.h"
#include "shared/runtime/pyexec.h"
#include "CH59x_common.h"

static char heap[16 * 1024];

int main(void) {
    SetSysClock(CLK_SOURCE_PLL_60MHz);

    // UART1 debug console / REPL: TX=PA9, RX=PA8, 115200 8N1
    GPIOA_SetBits(GPIO_Pin_9);
    GPIOA_ModeCfg(GPIO_Pin_9, GPIO_ModeOut_PP_5mA);
    GPIOA_ModeCfg(GPIO_Pin_8, GPIO_ModeIN_PU);
    UART1_DefInit();

    mp_stack_ctrl_init();
    mp_stack_set_limit(3 * 1024); // 4 KB stack minus safety margin

    for (;;) {
        gc_init(heap, heap + sizeof(heap));
        mp_init();
        pyexec_friendly_repl();
        mp_deinit();
        mp_hal_stdout_tx_strn("MPY: soft reboot\r\n", 18);
    }
}

void gc_collect(void) {
    gc_collect_start();
    gc_helper_collect_regs_and_stack();
    gc_collect_end();
}

mp_lexer_t *mp_lexer_new_from_file(qstr filename) {
    mp_raise_OSError(MP_ENOENT);
}

void nlr_jump_fail(void *val) {
    mp_hal_stdout_tx_strn("FATAL: nlr_jump_fail\r\n", 22);
    for (;;) {
    }
}

// Overrides the weak handler in startup_CH592.S: print faulting PC on UART1, spin.
__attribute__((interrupt("WCH-Interrupt-fast")))
void HardFault_Handler(void) {
    uint32_t pc = __get_MEPC(); // CSR accessor from wch/RVMSIS/core_riscv.h
    static const char hex[] = "0123456789ABCDEF";
    char msg[] = "\r\nHARDFAULT pc=0x????????\r\n";
    for (int i = 0; i < 8; i++) {
        msg[17 + i] = hex[(pc >> (28 - 4 * i)) & 0xF];
    }
    UART1_SendString((uint8_t *)msg, sizeof(msg) - 1);
    for (;;) {
    }
}
```
Match `mp_lexer_new_from_file`'s signature to the pinned upstream (`grep -rn "mp_lexer_new_from_file" micropython/py/lexer.h`). If `__get_MEPC` doesn't exist under that name, grep `wch/RVMSIS/core_riscv.h` for the `mepc` CSR accessor and use it.

- [ ] **Step 6: Write `ports/ch592/Makefile`**

```make
MPTOP := ../../micropython

include $(MPTOP)/py/mkenv.mk

QSTR_DEFS = qstrdefsport.h

include $(TOP)/py/py.mk
include $(TOP)/extmod/extmod.mk

CROSS_COMPILE ?= /opt/gcc-riscv/RISC-V_Embedded_GCC12/bin/riscv-none-elf-

WCH := wch

INC += -I.
INC += -I$(BUILD)
INC += -I$(TOP)
INC += -I$(WCH)/StdPeriphDriver/inc
INC += -I$(WCH)/RVMSIS

ARCHFLAGS := -march=rv32imac -mabi=ilp32 -mcmodel=medany -msmall-data-limit=8 -mno-save-restore

CFLAGS += $(INC) $(ARCHFLAGS) -std=gnu99 -Wall -Os -fsigned-char \
          -ffunction-sections -fdata-sections -fmessage-length=0 -DDEBUG=1

LDFLAGS += $(ARCHFLAGS) -T $(WCH)/Ld/Link.ld -nostartfiles \
           --specs=nano.specs --specs=nosys.specs \
           -Wl,--gc-sections -Wl,--print-memory-usage -Wl,-Map=$(BUILD)/firmware.map

LIBS += -L$(WCH)/StdPeriphDriver -lISP592

SRC_C = \
	main.c \
	mphalport.c \
	$(WCH)/StdPeriphDriver/CH59x_sys.c \
	$(WCH)/StdPeriphDriver/CH59x_clk.c \
	$(WCH)/StdPeriphDriver/CH59x_gpio.c \
	$(WCH)/StdPeriphDriver/CH59x_pwr.c \
	$(WCH)/StdPeriphDriver/CH59x_uart1.c \
	$(WCH)/RVMSIS/core_riscv.c \
	shared/readline/readline.c \
	shared/runtime/gchelper_generic.c \
	shared/runtime/interrupt_char.c \
	shared/runtime/pyexec.c \
	shared/runtime/stdout_helpers.c \

SRC_S = $(WCH)/Startup/startup_CH592.S

OBJ = $(PY_CORE_O)
OBJ += $(addprefix $(BUILD)/, $(SRC_C:.c=.o))
OBJ += $(addprefix $(BUILD)/, $(SRC_S:.S=.o))

all: $(BUILD)/firmware.elf $(BUILD)/firmware.hex

$(BUILD)/firmware.elf: $(OBJ)
	$(ECHO) "LINK $@"
	$(Q)$(CC) $(LDFLAGS) -o $@ $^ $(LIBS)
	$(Q)$(SIZE) $@

$(BUILD)/firmware.hex: $(BUILD)/firmware.elf
	$(Q)$(OBJCOPY) -O ihex $< $@

.PHONY: flash
flash: $(BUILD)/firmware.elf
	wchisp flash $<

include $(TOP)/py/mkrules.mk
```
If linking via `$(CC)` trips over upstream `LDFLAGS` conventions, compare with how `micropython/ports/minimal/Makefile` links and adapt (some versions link with `$(LD)` and pure linker flags). If the SDK `.c` files under `$(WCH)` aren't picked up by mkrules' vpath, add an explicit rule mirroring the one mkrules uses for `shared/`.

- [ ] **Step 7: Build**

```bash
cd /home/gsk/Desktop/code/wch-mpy/ports/ch592 && make -j
```
Expected: `build/firmware.elf` links; `--print-memory-usage` prints a table — **RAM ≤ 26 KB (≤ 100%)**, roughly: 16 KB heap + 4 KB stack + few KB bss. Iterate on compile errors (register names, upstream drift) per the Global Constraints rules. This step is the task's test — there is no host-runnable unit test for a bare-metal link.

- [ ] **Step 8: Commit (record memory numbers)**

```bash
git add ports/ch592
git commit -m "ports/ch592: minimal MicroPython port, REPL on UART1

RAM: <used>/26KB, Flash: <used>/448KB (from --print-memory-usage)"
```

---

### Task 4: Hardware checkpoint A — REPL over UART1 (USER REQUIRED)

**Files:** none (verification only)

**Interfaces:**
- Consumes: `make flash` from Task 3.

- [ ] **Step 1: Ask the user to put the Poki board in bootloader mode and flash**

Board must be in WCH ISP bootloader mode (hold the BOOT/download button while plugging in USB — user knows their board). Then:

```bash
cd /home/gsk/Desktop/code/wch-mpy/ports/ch592 && make flash
```
Expected: `wchisp` reports chip CH592 and flashes successfully.

- [ ] **Step 2: User connects USB-serial adapter (PA9=TX→adapter RX, PA8=RX→adapter TX, GND) and opens a terminal**

```bash
picocom -b 115200 /dev/ttyUSB0
```
Expected: MicroPython banner appears on reset; `1+1` returns `2`; Ctrl-D prints `MPY: soft reboot` and a fresh banner.

**If the user has no USB-serial adapter:** skip this checkpoint, continue to Task 5, and verify everything at Checkpoint B — but say so explicitly in the session log.

- [ ] **Step 3: Record result** — update `README.md` status checklist (`REPL over UART` line) only if it actually passed; commit as `docs: UART REPL verified on hardware`.

---

### Task 5: USB CDC-ACM driver adapted from Poki

**Files:**
- Create: `ports/ch592/usb_cdc.h`
- Create: `ports/ch592/usb_cdc.c` (adapted from `resources/Poki/main/usb.c` — read that file side-by-side)
- Modify: `ports/ch592/Makefile` (add `usb_cdc.c`, `CH59x_usbdev.c` to `SRC_C`)
- Test: `make` links within RAM budget

**Interfaces:**
- Consumes: `wch/StdPeriphDriver/CH59x_usbdev.c`, SDK USB registers, `mp_interrupt_char`/`mp_sched_keyboard_interrupt()` from MicroPython core.
- Produces (used verbatim by Task 6):
  - `void usb_cdc_init(void);` — descriptor/endpoint setup + `PFIC_EnableIRQ(USB_IRQn)`
  - `void usb_cdc_task(void);` — drains IRQ-queued events (Poki's `USB_IRQProcessHandler` renamed)
  - `int usb_cdc_rx_get(void);` — next RX byte or `-1`
  - `bool usb_cdc_connected(void);` — DTR-based `terminal_connected`
  - `size_t usb_cdc_write(const char *buf, size_t len);` — blocking CDC TX (drops when not connected)

- [ ] **Step 1: Write `ports/ch592/usb_cdc.h`**

```c
#pragma once
#include <stdbool.h>
#include <stddef.h>

void usb_cdc_init(void);
void usb_cdc_task(void);
int usb_cdc_rx_get(void);
bool usb_cdc_connected(void);
size_t usb_cdc_write(const char *buf, size_t len);
```

- [ ] **Step 2: Create `usb_cdc.c` from Poki's `usb.c` — keep/drop/rename ledger**

Copy `resources/Poki/main/usb.c` to `ports/ch592/usb_cdc.c`, then:

**Keep (CDC mode only):**
- CDC descriptors: `TAB_USB_CDC_DEV_DES`, `TAB_USB_CDC_CFG_DES`, string descriptors, `TAB_CDC_LINE_CODING`, `My_QueDescr`
- Endpoint buffers `Ep0Buffer`/`Ep1Buffer` and the IRQ event queue (`usb_irq_flag/pid/len` arrays)
- `USB_IRQHandler` (the `WCH-Interrupt-fast` handler) — CDC branches only
- The EP0 setup/control machinery and CDC class requests (line coding, `SET_CONTROL_LINE_STATE` → `terminal_connected`)
- `InitUSBDevPara`, `InitUSBDevice`, `usb_send_data`, `usb_write_buffer`

**Drop:** everything guarded by / branching on vendor mode (`usb_work_mode`, `TAB_USB_VENDOR_*`, `DEF_VEN_UART_*` requests), the CDC↔UART bridge (`cdc_uart_*`), EP2/EP3 vendor endpoints and their buffers, all `#include` of Poki app headers (`parser.h`, `ch_log.h`, `nvs.h`, TMOS/`tmos_memcpy` — replace with `memcpy` from `<string.h>`).

**Rename / rewire:**
- `app_usb_init` → `usb_cdc_init`
- `USB_IRQProcessHandler` → `usb_cdc_task`
- `usb_write_buffer` → `usb_cdc_write` (return `size_t` written)
- In the EP1-OUT (CDC data received) branch of `usb_cdc_task`, where Poki hands bytes to its parser, call `usb_cdc_rx_intake(buf, len)` instead.

- [ ] **Step 3: Add the RX ring + MicroPython glue at the top of `usb_cdc.c`**

```c
#include "py/runtime.h"
#include "shared/runtime/interrupt_char.h"
#include "usb_cdc.h"

#define CDC_RX_RING 256

static uint8_t rx_ring[CDC_RX_RING];
static volatile uint16_t rx_w, rx_r;

static void usb_cdc_rx_intake(const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == mp_interrupt_char) {
            mp_sched_keyboard_interrupt();
            continue;
        }
        uint16_t next = (uint16_t)((rx_w + 1) % CDC_RX_RING);
        if (next != rx_r) { // full: drop newest byte
            rx_ring[rx_w] = buf[i];
            rx_w = next;
        }
    }
}

int usb_cdc_rx_get(void) {
    if (rx_r == rx_w) {
        return -1;
    }
    int c = rx_ring[rx_r];
    rx_r = (uint16_t)((rx_r + 1) % CDC_RX_RING);
    return c;
}
```

- [ ] **Step 4: Add to `Makefile` `SRC_C`:** `usb_cdc.c` and `$(WCH)/StdPeriphDriver/CH59x_usbdev.c`.

- [ ] **Step 5: Build, prune until clean**

```bash
cd /home/gsk/Desktop/code/wch-mpy/ports/ch592 && make -j
```
Expected: links clean. Undefined symbols here mean a dropped Poki dependency still referenced — delete the referencing dead branch (preferred) or inline a local replacement. **Check `--print-memory-usage`: USB buffers should add ~1 KB; if RAM > 100%, shrink `heap[]` to `14 * 1024` in `main.c` per Global Constraints.**

- [ ] **Step 6: Commit (record memory numbers)**

```bash
git add ports/ch592
git commit -m "ports/ch592: USB CDC-ACM driver adapted from Poki usb.c

RAM: <used>/26KB (delta vs task 3: <n> bytes)"
```

---

### Task 6: Bind REPL stdio to USB CDC

**Files:**
- Modify: `ports/ch592/mphalport.c` (replace both function bodies)
- Modify: `ports/ch592/main.c` (call `usb_cdc_init()`)
- Modify: `ports/ch592/mpconfigport.h` (VM hook so Ctrl-C works while code runs)
- Test: `make` links within RAM budget

**Interfaces:**
- Consumes: all five `usb_cdc_*` functions from Task 5, exactly as declared in `usb_cdc.h`.

- [ ] **Step 1: Rewrite `mphalport.c` stdio bodies**

```c
#include "py/mpconfig.h"
#include "py/mphal.h"
#include "CH59x_common.h"
#include "usb_cdc.h"

// Block until a character arrives on USB CDC or the UART1 debug console.
int mp_hal_stdin_rx_chr(void) {
    for (;;) {
        usb_cdc_task();
        int c = usb_cdc_rx_get();
        if (c >= 0) {
            return c;
        }
        if (R8_UART1_RFC) {
            return R8_UART1_RBR;
        }
    }
}

// Mirror output to USB CDC (when a terminal is attached) and UART1.
mp_uint_t mp_hal_stdout_tx_strn(const char *str, mp_uint_t len) {
    UART1_SendString((uint8_t *)str, (uint16_t)len);
    if (usb_cdc_connected()) {
        usb_cdc_write(str, len);
    }
    return len;
}
```

- [ ] **Step 2: In `main.c`, after `UART1_DefInit();` add:**

```c
usb_cdc_init(); // enumerate once; survives REPL soft reset
```
(plus `#include "usb_cdc.h"` at the top). It stays outside the `for (;;)` soft-reset loop deliberately.

- [ ] **Step 3: In `mpconfigport.h` add the VM hook (Ctrl-C + host TX while Python code runs):**

```c
#define MICROPY_VM_HOOK_COUNT (64)
#define MICROPY_VM_HOOK_LOOP \
    do { \
        static unsigned int vm_hook_divisor; \
        if (++vm_hook_divisor >= MICROPY_VM_HOOK_COUNT) { \
            vm_hook_divisor = 0; \
            extern void usb_cdc_task(void); \
            usb_cdc_task(); \
        } \
    } while (0);
#define MICROPY_VM_HOOK_RETURN MICROPY_VM_HOOK_LOOP
```

- [ ] **Step 4: Build; confirm RAM budget holds**

```bash
cd /home/gsk/Desktop/code/wch-mpy/ports/ch592 && make -j
```
Expected: clean link, RAM ≤ 100%.

- [ ] **Step 5: Commit**

```bash
git add ports/ch592
git commit -m "ports/ch592: REPL stdio over USB CDC with UART1 mirror

RAM: <used>/26KB"
```

---

### Task 7: Hardware checkpoint B — phase 0 exit (USER REQUIRED)

**Files:**
- Modify: `README.md` (status checklist + build/flash instructions)

**Interfaces:**
- Consumes: `make flash`, the running firmware.

- [ ] **Step 1: User flashes (bootloader mode) — `make flash`**

- [ ] **Step 2: Enumeration check**

```bash
lsusb | grep -i "serial\|wch\|1a86" ; ls /dev/ttyACM* /dev/ttyUSB*
```
Expected: a new CDC ACM device appears (VID/PID from Poki's descriptors). If it does not enumerate, debug over the UART1 console (that is what it is for) — do not guess-edit descriptors.

- [ ] **Step 3: REPL over USB**

```bash
picocom -b 115200 /dev/ttyACM0
```
Expected — all four, observed by the user:
1. banner + `>>>` prompt
2. `1+1` → `2`
3. `print("hi")` → `hi`
4. `while True: pass` then Ctrl-C → `KeyboardInterrupt`; Ctrl-D → `MPY: soft reboot`, USB stays enumerated

- [ ] **Step 4: Update `README.md`** — mark the REPL milestone done in the status checklist and add a `## Building & flashing` section:

```markdown
## Building & flashing

    git submodule update --init micropython
    cd ports/ch592
    make            # builds build/firmware.elf (watch the RAM usage table)
    make flash      # board must be in WCH ISP bootloader mode
    picocom -b 115200 /dev/ttyACM0
```

- [ ] **Step 5: Final commit**

```bash
git add README.md
git commit -m "Phase 0 complete: USB CDC REPL verified on Poki hardware

RAM: <used>/26KB, Flash: <used>/448KB"
```

---

## After Phase 0

Phase 1 (`machine` Pin/UART/PWM/ADC, time/ticks, frozen `boot.py`) gets its own plan once these checkpoints pass — its RAM headroom and any heap-size decision depend on the real numbers recorded above.
