// machine.I2C(0) for ports/ch592 -- hardware I2C on SDA=B14/SCL=B15.
//
// Task 3 of the CH592 MicroPython Phase 2 plan.
//
// DEVIATION from task-3-brief.md's Step 4: there is NO
// MICROPY_PY_MACHINE_I2C_INCLUDEFILE hook in this v1.28.0 tree (grepped
// py/mpconfig.h and every extmod/*.c/.h -- only MICROPY_PY_MACHINE_I2C
// itself exists, defaulting to 0 at py/mpconfig.h:2075). Unlike
// UART/PWM/ADC, extmod/machine_i2c.c is NOT a template that ports splice
// themselves into via #include; it is unconditionally compiled by
// extmod.mk whenever MICROPY_PY_MACHINE_I2C is set (extmod.mk:9, folded
// into SRC_QSTR/PY_O), and it exports:
//   - mp_machine_i2c_locals_dict      (the scan/readfrom/writeto/... method table)
//   - mp_machine_i2c_transfer_adaptor (turns a single-buffer transfer_single
//                                      into the multi-buffer `transfer` slot
//                                      writeto_mem/readfrom_mem etc. need)
// A port instead provides a standalone .c file (added directly to SRC_C,
// same as any other port source) that defines machine_i2c_type using those
// two exports plus its own mp_machine_i2c_p_t protocol struct. This is
// exactly the ports/samd/machine_i2c.c pattern (read as the "reference
// hardware port" per the brief) -- this file follows it. See
// task-3-report.md for the full trail.
//
// Hardware driver: wch/StdPeriphDriver/CH59x_i2c.c (vendored byte-identical
// from resources/project/sdk/StdPeriphDriver/CH59x_i2c.c; its header
// inc/CH59x_i2c.h, vendored in phase 0, diffed byte-identical against the
// same resources/ tree -- no changes needed). Worked recipe (READ-ONLY):
// resources/project/sdk/api/ch_i2c_bus.c -- its GPIO setup
// (i2c_driver_reinit/i2c_create: GPIOB_ModeCfg(sda|scl, GPIO_ModeIN_PU)) and
// I2C_Init() argument values are copied verbatim below. Its `while(!
// I2C_CheckEvent(...))` waits are UNBOUNDED (explicitly flagged read-only,
// not to be copied) -- every wait in this file is bounded by
// I2C_EVENT_TIMEOUT_MS via i2c_wait_event()/inline RXNE polling.

#include "py/runtime.h"
#include "py/mphal.h"
#include "py/mperrno.h"
#include "extmod/modmachine.h"
#include "CH59x_common.h"
#include "pins.h"

#if MICROPY_PY_MACHINE_I2C

#define I2C_DEFAULT_FREQ     (100000)
#define I2C_MAX_FREQ         (400000)
// Bounded-wait ceiling for every event/flag poll in this file (brief's
// ~50 ms budget for stuck-bus -> ETIMEDOUT).
#define I2C_EVENT_TIMEOUT_MS (50)
// Arbitrary 7-bit "own address" for I2C_Init()'s I2C_OwnAddress1 param --
// this port is master-only (no slave/general-call use), so the value only
// has to be a legal 7-bit address; copied from ch_i2c_bus.c's MASTER_ADDR
// for consistency with the read-only recipe.
#define I2C_OWN_ADDR         (0x52)

// SDA=B14 (machine_pin_obj[30]), SCL=B15 (machine_pin_obj[31]) -- fixed,
// per the brief's global constraint. Indices per pins.h's MACHINE_PIN_OBJ_LEN
// layout (PA0-15 -> 0-15, PB0-23 -> 16-39): B14 -> 16+14=30, B15 -> 16+15=31.
// Confirmed against pins.c's own MP_QSTR_SDA/MP_QSTR_SCL board aliases,
// which point at these same two indices.
#define I2C_SDA_PIN_IDX (30)
#define I2C_SCL_PIN_IDX (31)

typedef struct _machine_i2c_obj_t {
    mp_obj_base_t base;
    uint32_t freq;
} machine_i2c_obj_t;

// I2C(0) is the only bus this SoC/port exposes, and all of its state lives
// in hardware registers (I2C_Init() unconditionally soft-resets and
// reconfigures the peripheral -- see CH59x_i2c.c:38-39) -- there is no
// per-construction-call state to isolate the way UART's rxbuf/ring is.
// A single static instance (not heap-allocated) is therefore a genuine
// singleton, not just "one id slot" the way samd's per-id table is: every
// machine.I2C(0) call returns the SAME object, matching the one physical
// peripheral 1:1. Static cost: sizeof(mp_obj_base_t) + uint32_t = 8 B --
// well under the brief's <=32 B budget. This is mutable state (freq changes
// across re-construction/init()), so it must live in .data regardless of
// size; the ">8 B .srodata footgun" pins.h documents is about *const*
// tables being miscategorized, which doesn't apply here.
static machine_i2c_obj_t machine_i2c_obj_bus0 = {
    .base = {&machine_i2c_type},
    .freq = I2C_DEFAULT_FREQ,
};

// --- Hardware configuration ---------------------------------------------
//
// Copied verbatim from ch_i2c_bus.c's i2c_driver_reinit()/i2c_create():
// GPIOB_ModeCfg(sda|scl, GPIO_ModeIN_PU) -- NOT an open-drain output mode
// (CH59x_gpio.h's GPIOModeTypeDef has no open-drain option at all: only
// IN_Floating/IN_PU/IN_PD/Out_PP_5mA/Out_PP_20mA). The I2C peripheral's
// alternate-function path evidently drives SDA/SCL directly (open-drain
// electrically) once I2C_Cmd/I2C_Init enables it, independent of the GPIO
// output-enable bit; leaving the pins in pulled-up input mode is exactly
// what the read-only recipe does for both its bus-level i2c_driver_reinit()
// and its raw i2c_create() helper, so it's followed verbatim rather than
// guessed at.
static void i2c_hw_configure(machine_i2c_obj_t *self) {
    const machine_pin_obj_t *sda = &machine_pin_obj[I2C_SDA_PIN_IDX];
    const machine_pin_obj_t *scl = &machine_pin_obj[I2C_SCL_PIN_IDX];
    GPIOB_ModeCfg(sda->mask | scl->mask, GPIO_ModeIN_PU);
    // I2C_DutyCycle_16_9 unconditionally, matching the recipe: I2C_Init()
    // only consults the duty-cycle argument when I2C_ClockSpeed > 100000
    // (CH59x_i2c.c:57-67), so this is a no-op at the 100 kHz default and
    // only takes effect for freq= > 100000.
    I2C_Init(I2C_Mode_I2C, self->freq, I2C_DutyCycle_16_9,
        I2C_Ack_Enable, I2C_AckAddr_7bit, I2C_OWN_ADDR);
}

// --- Bounded event wait ---------------------------------------------------
//
// Per task-3-brief's suggested helper, extended with an inline AF
// (Acknowledge Failure) flag check for fast, correct NACK detection rather
// than inferring NACK purely from "the event never arrived within 50 ms".
//
// NACK-manifestation finding: I2C_FLAG_AF (CH59x_i2c.h:103, value
// 0x10000400) is documented only as "Acknowledge failure flag", with no
// slave-only qualifier (contrast I2C_FLAG_DUALF, explicitly "Slave mode").
// Its bit position (0x400) exactly matches I2C_EVENT_SLAVE_ACK_FAILURE's
// definition (0x00000400) modulo the SR1-vs-packed-event tag bit
// (0x10000000) I2C_CheckEvent()/I2C_GetFlagStatus() both add/strip
// (CH59x_i2c.c:476-498, :551-580) -- i.e. it is the *raw* SR1.AF bit, set by
// hardware whenever a transmitted byte (address or data) is not
// acknowledged, in ANY mode. This whole peripheral's event/flag encoding
// (register layout, event-value scheme, function names) is a direct clone
// of ST's I2C IP block (values match ST's I2C_EVENT_*/I2C_FLAG_AF
// bit-for-bit), on which SR1.AF is well-established to fire on a master TX
// NACK -- not just slave-side. Checking it directly inside the wait loop
// means a real NACK is detected almost immediately (no need to burn the
// full 50 ms), and, per the address/data distinction below, is mapped to
// the same errno upstream ports use (ENODEV vs EIO) instead of collapsing
// every NACK into a timeout. The address-phase wait ALSO still falls back
// to "timeout -> ENODEV" (transfer_single, below) as a safety net in case
// AF is ever not observed for some reason.
//
// Returns: 0 = event occurred (success), 1 = NACK observed via AF flag,
// -MP_ETIMEDOUT = neither happened within I2C_EVENT_TIMEOUT_MS.
static int i2c_wait_event(uint32_t evt) {
    uint32_t t0 = mp_hal_ticks_ms();
    while (!I2C_CheckEvent(evt)) {
        if (I2C_GetFlagStatus(I2C_FLAG_AF) != RESET) {
            I2C_ClearFlag(I2C_FLAG_AF);
            return 1;
        }
        if (mp_hal_ticks_ms() - t0 > I2C_EVENT_TIMEOUT_MS) {
            return -MP_ETIMEDOUT;
        }
    }
    return 0;
}

// --- transfer_single -------------------------------------------------------
//
// mp_machine_i2c_p_t.transfer is set to upstream's mp_machine_i2c_transfer_adaptor
// (extmod/machine_i2c.c), which reduces any multi-buffer transfer() call
// down to one addr + one flat buffer + flags and calls this. Each call does
// its own START; STOP is only generated when MP_MACHINE_I2C_FLAG_STOP is
// set. This is what gives repeated-start semantics "for free": readfrom_mem
// (no MICROPY_PY_MACHINE_I2C_TRANSFER_WRITE1 support here, so extmod's
// read_mem() falls back to two separate calls -- extmod/machine_i2c.c:537-543)
// does writeto(...,stop=false) then readfrom(...,stop=true); the first call
// leaves the bus BUSY/MSL with no STOP, and the second call's
// I2C_GenerateSTART(ENABLE) issues a genuine repeated START while still
// master-active -- exactly standard I2C repeated-start behavior. This is
// also why transfer_single deliberately does NOT wait for I2C_FLAG_BUSY to
// clear before its own START (the read-only recipe's standalone
// i2c_bus_read_reg8() etc. do this, but each of THOSE functions is a
// complete, self-contained transaction that always STOPs before returning
// -- copying that busy-wait here would deadlock the second half of a
// readfrom_mem() call, since BUSY never clears until the STOP this same
// call is about to issue). I2C_EVENT_MASTER_MODE_SELECT itself already
// requires BUSY=1 as part of its bitmask (CH59x_i2c.h:116), so
// i2c_wait_event() on it is already a bounded "did START happen" gate
// regardless of whether the bus was idle or mid-repeated-start beforehand.
//
// Read tail (ACK/NACK-of-last-byte) handling: ch_i2c_bus.c is internally
// inconsistent between its two read helpers --
// i2c_bus_read_reg8()/read_reg16() disable ACK *after* reading the byte at
// index len-1, while the single-byte i2c_bus_read_one_byte() disables ACK
// *before* the byte arrives (polls I2C_GetFlagStatus(RXNE)==RESET while
// repeatedly calling I2C_AcknowledgeConfig(DISABLE) every iteration, i.e.
// ACK is already off by the time RXNE sets). For a 1-byte read the two
// helpers therefore disagree on tail handling, and only the
// disable-before-arrival order can be correct for a 1-byte read (there is
// no "byte before the last" to disable ACK after in that case). This file
// follows i2c_bus_read_one_byte()'s order (disable ACK before the last
// byte's wait starts) since it is self-consistent for both 1-byte and
// N-byte reads; the read_reg8/16 order additionally only ever appears in
// this codebase for N>=2-byte fixed-size register reads, so it was never
// actually exercised for the ambiguous 1-byte case.
static int machine_i2c_transfer_single(mp_obj_base_t *self_in, uint16_t addr, size_t len, uint8_t *buf, unsigned int flags) {
    (void)self_in; // singleton: no per-instance hardware state to look up

    bool read = (flags & MP_MACHINE_I2C_FLAG_READ) != 0;

    // Defensive: clear any AF flag left over from a prior transfer's error
    // path so it can't be misread as an immediate NACK on the fresh START
    // below (i2c_wait_event() clears AF itself the instant it observes one,
    // but this guards any path that returned without reaching that check).
    I2C_ClearFlag(I2C_FLAG_AF);

    I2C_GenerateSTART(ENABLE);
    int ret = i2c_wait_event(I2C_EVENT_MASTER_MODE_SELECT);
    if (ret != 0) {
        I2C_GenerateSTOP(ENABLE);
        // AF firing here (ret==1) would be a stale/spurious flag, not a
        // real address-phase NACK (no address byte has been sent yet) --
        // treat identically to a timeout: the bus never got to start.
        return -MP_ETIMEDOUT;
    }

    I2C_Send7bitAddress((uint8_t)(addr << 1), read ? I2C_Direction_Receiver : I2C_Direction_Transmitter);
    ret = i2c_wait_event(read ? I2C_EVENT_MASTER_RECEIVER_MODE_SELECTED : I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED);
    if (ret != 0) {
        I2C_GenerateSTOP(ENABLE);
        // Address-byte NACK (AF observed, ret==1) means no device answered.
        // A bare timeout here (ret==-MP_ETIMEDOUT, AF never seen either) is
        // ALSO mapped to ENODEV per task-3-brief: the ADDR bit this event
        // waits on only ever sets after an ACK, so "never arrived" and "we
        // saw the NACK" are behaviorally the same outcome for the caller --
        // no device is listening at this address. See i2c_wait_event()'s
        // doc comment for the AF-flag evidence backing this.
        return -MP_ENODEV;
    }

    if (read) {
        for (size_t i = 0; i < len; i++) {
            if (i == len - 1) {
                // NACK the last (or, for a 1-byte read, only) byte. Must be
                // set before this byte is clocked in -- see the read-tail
                // doc comment above.
                I2C_AcknowledgeConfig(DISABLE);
            }
            uint32_t t0 = mp_hal_ticks_ms();
            while (I2C_GetFlagStatus(I2C_FLAG_RXNE) == RESET) {
                if (mp_hal_ticks_ms() - t0 > I2C_EVENT_TIMEOUT_MS) {
                    I2C_GenerateSTOP(ENABLE);
                    I2C_AcknowledgeConfig(ENABLE); // restore default before returning
                    return -MP_ETIMEDOUT;
                }
            }
            buf[i] = I2C_ReceiveData();
        }
        I2C_AcknowledgeConfig(ENABLE); // restore ACK-enable default for the next transaction's address phase
    } else {
        for (size_t i = 0; i < len; i++) {
            I2C_SendData(buf[i]);
            ret = i2c_wait_event(I2C_EVENT_MASTER_BYTE_TRANSMITTED);
            if (ret != 0) {
                I2C_GenerateSTOP(ENABLE);
                // A NACK partway through a write (ret==1) means a device
                // acked its address but stopped acking data -- report EIO
                // (device present, transfer failed), not ENODEV, mirroring
                // ports/samd/machine_i2c.c's state_nack handling
                // (self->len == len ? ENODEV : EIO).
                return (ret == 1) ? -MP_EIO : ret;
            }
        }
    }

    if (flags & MP_MACHINE_I2C_FLAG_STOP) {
        I2C_GenerateSTOP(ENABLE);
    }

    return (int)len;
}

// --- Construction -----------------------------------------------------

static void mp_machine_i2c_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    machine_i2c_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "I2C(0, freq=%u, sda=B14, scl=B15)", (unsigned)self->freq);
}

static mp_obj_t mp_machine_i2c_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args) {
    enum { ARG_id, ARG_freq, ARG_sda, ARG_scl };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_id, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_freq, MP_ARG_INT, {.u_int = I2C_DEFAULT_FREQ} },
        { MP_QSTR_sda, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_scl, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    if (args[ARG_id].u_int != 0) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("I2C(%d) doesn't exist"), (int)args[ARG_id].u_int);
    }

    // sda=/scl= are accepted only as confirmation of the fixed pins (global
    // constraint: SDA=B14/SCL=B15, not configurable) -- any other pin raises.
    if (args[ARG_sda].u_obj != mp_const_none && pin_find(args[ARG_sda].u_obj) != &machine_pin_obj[I2C_SDA_PIN_IDX]) {
        mp_raise_ValueError(MP_ERROR_TEXT("I2C(0) sda must be B14"));
    }
    if (args[ARG_scl].u_obj != mp_const_none && pin_find(args[ARG_scl].u_obj) != &machine_pin_obj[I2C_SCL_PIN_IDX]) {
        mp_raise_ValueError(MP_ERROR_TEXT("I2C(0) scl must be B15"));
    }

    mp_int_t freq = args[ARG_freq].u_int;
    if (freq < 10000 || freq > I2C_MAX_FREQ) {
        mp_raise_ValueError(MP_ERROR_TEXT("I2C freq out of range (10000-400000)"));
    }

    machine_i2c_obj_bus0.freq = (uint32_t)freq;
    i2c_hw_configure(&machine_i2c_obj_bus0);

    return MP_OBJ_FROM_PTR(&machine_i2c_obj_bus0);
}

static const mp_machine_i2c_p_t machine_i2c_p = {
    .transfer = mp_machine_i2c_transfer_adaptor,
    .transfer_single = machine_i2c_transfer_single,
};

MP_DEFINE_CONST_OBJ_TYPE(
    machine_i2c_type,
    MP_QSTR_I2C,
    MP_TYPE_FLAG_NONE,
    make_new, mp_machine_i2c_make_new,
    print, mp_machine_i2c_print,
    protocol, &machine_i2c_p,
    locals_dict, &mp_machine_i2c_locals_dict
    );

#endif // MICROPY_PY_MACHINE_I2C
