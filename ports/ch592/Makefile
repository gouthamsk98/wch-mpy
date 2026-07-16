MPTOP := ../../micropython

include $(MPTOP)/py/mkenv.mk

QSTR_DEFS = qstrdefsport.h

include $(TOP)/py/py.mk
include $(TOP)/extmod/extmod.mk

CROSS_COMPILE ?= ../../tools/riscv-gcc/bin/riscv-wch-elf-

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
	usb_cdc.c \
	$(WCH)/StdPeriphDriver/CH59x_sys.c \
	$(WCH)/StdPeriphDriver/CH59x_clk.c \
	$(WCH)/StdPeriphDriver/CH59x_gpio.c \
	$(WCH)/StdPeriphDriver/CH59x_pwr.c \
	$(WCH)/StdPeriphDriver/CH59x_uart1.c \
	$(WCH)/StdPeriphDriver/CH59x_usbdev.c \
	$(WCH)/RVMSIS/core_riscv.c \
	shared/readline/readline.c \
	shared/runtime/gchelper_generic.c \
	shared/runtime/interrupt_char.c \
	shared/runtime/pyexec.c \
	shared/runtime/stdout_helpers.c

SRC_QSTR += shared/readline/readline.c shared/runtime/pyexec.c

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
