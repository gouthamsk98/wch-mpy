MPTOP := ../../micropython

include $(MPTOP)/py/mkenv.mk

QSTR_DEFS = qstrdefsport.h

# Frozen boot.py (Task 7). Must be set before py.mk is included: py.mk (not
# mkrules.mk) is what adds $(BUILD)/frozen_content.o to $(PY_O) when
# FROZEN_MANIFEST is non-empty, and this port's OBJ is built from $(PY_O)
# further down -- if FROZEN_MANIFEST were set after py.mk's include, the
# frozen_content.o rule (defined later, in mkrules.mk) would still exist,
# but it would never get linked in. Same placement samd/minimal use.
FROZEN_MANIFEST ?= manifest.py

# mkrules.mk's frozen_content.c recipe unconditionally does
# `test -e "$(MPY_LIB_DIR)/README.md"` (see py/mkrules.mk:230) before running
# makemanifest.py -- even though this port's manifest.py only freezes
# $(PORT_DIR)/modules and never references $(MPY_LIB_DIR). mkenv.mk defaults
# MPY_LIB_DIR to $(TOP)/lib/micropython-lib, which in this checkout is an
# uninitialized git submodule (no README.md), so the recipe fails with
# "Error: micropython-lib submodule is not initialized" before it ever gets
# to the part we actually use. Repointing MPY_LIB_DIR at $(TOP) (the
# micropython checkout root, which does have a README.md) satisfies that
# guard without requiring the submodule and without touching micropython/
# itself. This also makes the `ifeq ($(MPY_LIB_DIR),$(MPY_LIB_SUBMODULE_DIR))`
# check in mkrules.mk false, so it correctly does not add
# lib/micropython-lib to GIT_SUBMODULES (we don't need it).
# WARNING: this port's manifest must never use require() without first
# initializing the real micropython-lib submodule and pointing MPY_LIB_DIR at it.
MPY_LIB_DIR := $(TOP)

include $(TOP)/py/py.mk
include $(TOP)/extmod/extmod.mk

CROSS_COMPILE ?= ../../tools/riscv-gcc/bin/riscv-wch-elf-

WCH := wch

INC += -I.
INC += -I$(BUILD)
INC += -I$(TOP)
# Repo root: MICROPY_PY_TIME_INCLUDEFILE is set to "ports/ch592/modtime.c",
# following the same repo-relative-path convention every in-tree port uses
# (e.g. ports/samd/modtime.c). Those ports live under $(TOP)/ports/..., so
# $(TOP) alone resolves it; this port lives one level up, as a sibling of
# micropython/, so it needs the repo root on the quote-include search path
# too (verified: without this, `#include "ports/ch592/modtime.c"` in
# extmod/modtime.c fails with "No such file or directory").
INC += -I$(TOP)/..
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
	pins.c \
	machine_pin.c \
	machine_i2c.c \
	usb_cdc.c \
	$(WCH)/StdPeriphDriver/CH59x_sys.c \
	$(WCH)/StdPeriphDriver/CH59x_clk.c \
	$(WCH)/StdPeriphDriver/CH59x_adc.c \
	$(WCH)/StdPeriphDriver/CH59x_gpio.c \
	$(WCH)/StdPeriphDriver/CH59x_i2c.c \
	$(WCH)/StdPeriphDriver/CH59x_pwm.c \
	$(WCH)/StdPeriphDriver/CH59x_timer0.c \
	$(WCH)/StdPeriphDriver/CH59x_timer1.c \
	$(WCH)/StdPeriphDriver/CH59x_timer2.c \
	$(WCH)/StdPeriphDriver/CH59x_timer3.c \
	$(WCH)/StdPeriphDriver/CH59x_pwr.c \
	$(WCH)/StdPeriphDriver/CH59x_uart0.c \
	$(WCH)/StdPeriphDriver/CH59x_uart1.c \
	$(WCH)/StdPeriphDriver/CH59x_uart2.c \
	$(WCH)/StdPeriphDriver/CH59x_uart3.c \
	$(WCH)/StdPeriphDriver/CH59x_usbdev.c \
	$(WCH)/RVMSIS/core_riscv.c \
	shared/readline/readline.c \
	shared/runtime/gchelper_generic.c \
	shared/runtime/interrupt_char.c \
	shared/runtime/pyexec.c \
	shared/runtime/stdout_helpers.c

SRC_QSTR += shared/readline/readline.c shared/runtime/pyexec.c
# pins.c/machine_pin.c are compiled via SRC_C above but, unlike samd's
# Makefile (`SRC_QSTR += $(SRC_C) ...`), this port's SRC_C isn't blanket
# -added to SRC_QSTR, so files that reference MP_QSTR_* (pin names, Pin
# method/constant names) need to be listed explicitly, same as the two
# shared/ files above. modmachine.c is deliberately NOT listed here: it's an
# INCLUDEFILE (like modtime.c), inlined into extmod/modmachine.c by the
# preprocessor, so its qstr usage is already captured when extmod.mk adds
# extmod/modmachine.c to SRC_QSTR. machine_uart.c (task-4-brief.md said to
# add it to SRC_QSTR, but that's wrong for the same reason as modmachine.c:
# it's MICROPY_PY_MACHINE_UART_INCLUDEFILE, inlined into
# extmod/machine_uart.c, which extmod.mk already adds to SRC_QSTR) is
# likewise deliberately NOT listed here -- confirmed root_pointers.h picks
# up its MP_REGISTER_ROOT_POINTER() and qstr.i.last picks up its MP_QSTR_*
# usage without any Makefile change.
# machine_i2c.c (unlike machine_uart.c/modmachine.c) is a standalone
# compiled source, not an INCLUDEFILE spliced into an already-SRC_QSTR'd
# extmod/*.c -- see mpconfigport.h's I2C section for why. Its own MP_QSTR_*
# usage (id/freq/sda/scl) needs to be listed explicitly, same as pins.c/
# machine_pin.c below.
SRC_QSTR += pins.c machine_pin.c machine_i2c.c

SRC_S = $(WCH)/Startup/startup_CH592.S

# extmod.mk (included above) puts extmod/*.c objects into $(PY_O), not
# $(PY_CORE_O) — MICROPY_PY_TIME_INCLUDEFILE only works if extmod/modtime.o
# is actually linked (it provides mp_module_time, which
# MP_REGISTER_EXTENSIBLE_MODULE wires into the builtin module table
# regardless). Every other port links the whole $(PY_O) (e.g. samd's
# `OBJ += $(PY_O)`), and that's what's done here too: measured — linking
# only extmod/modtime.o vs. the entire $(PY_O) extmod set (modbluetooth,
# modnetwork, vfs_*, ...) makes no RAM difference (22748 B either way; the
# disabled MICROPY_PY_* files really do compile to near-empty translation
# units) and the full $(PY_O) set even links ~1 KB smaller in flash, so
# there's no reason to hand-pick objects.
OBJ = $(PY_O)
OBJ += $(addprefix $(BUILD)/, $(SRC_C:.c=.o))
OBJ += $(addprefix $(BUILD)/, $(SRC_S:.S=.o))

# Suppress -Woverflow for the vendored I2C driver (masks CCR to 12 bits).
$(BUILD)/$(WCH)/StdPeriphDriver/CH59x_i2c.o: CFLAGS += -Wno-overflow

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
