// MICROPY_PY_MACHINE_UART_INCLUDEFILE for ports/ch592.
//
// Task 4 of the CH592 MicroPython Phase 1 plan. This file is #include'd
// directly into extmod/machine_uart.c (never compiled standalone -- same
// mechanism as ports/ch592/modtime.c / modmachine.c), after forward
// declarations of the mp_machine_uart_* protocol functions
// (extmod/machine_uart.c:37-59). MICROPY_PY_MACHINE_UART_SENDBREAK,
// _READCHAR_WRITECHAR and _IRQ are all left at their upstream default of 0
// (py/mpconfig.h), so only the always-required subset of protocol functions
// needs to be defined here: _print, _init_helper, _make_new, _deinit, _any,
// _txdone, _read, _write, _ioctl.
//
// Supports UART0, UART2, UART3. UART1 is wired as the debug console/REPL
// UART (see main.c, mphalport.c) -- UART(1) raises
// ValueError("UART(1) is the console").
//
// Evidence trail (pin mapping, register names, soft-reset handling) is in
// task-4-report.md.

#include <string.h>
#include "py/mphal.h"
#include "py/stream.h"
#include "CH59x_common.h"
#include "usb_cdc.h"
#include "pins.h"

// --- Defaults ---------------------------------------------------------
//
// timeout=0, timeout_char=0 (non-blocking read by default) matches the
// upstream convention used by ports/esp32/machine_uart.c:265-266, not
// ports/samd's timeout=1 -- the task-4 brief calls out esp32's
// zero-default as "upstream semantics" to match.
#define UART_DEFAULT_BAUDRATE (115200)
#define UART_DEFAULT_RXBUF_LEN (64)
#define UART_MIN_RXBUF_LEN (16)
// Heap is a 14 KB static array (main.c); guard against a single UART
// instance's rxbuf= kwarg starving the whole GC arena.
#define UART_MAX_RXBUF_LEN (2000)

// --- Pin mapping --------------------------------------------------------
//
// wch/StdPeriphDriver/inc/CH592SFR.h:329-332 (R16_PIN_ALTERNATE /
// RB_PIN_UART0/2/3, function-pin-alternate-configuration register):
//   RB_PIN_UART0 0x10 - RXD0/TXD0: 0=PB[4]/PB[7],   1=PA[15]/PA[14]
//   RB_PIN_UART2 0x40 - RXD2/TXD2: 0=PA[6]/PA[7],   1=PB[22]/PB[23]
//   RB_PIN_UART3 0x80 - RXD3/TXD3: 0=PA[4]/PA[5],   1=PB[20]/PB[21]
// Corroborated by resources/Poki/sdk/StdPeriphDriver/inc/CH59x_gpio.h:237-240
// (GPIOPinRemap() doc comment, read-only reference) which lists the same
// three pairs. GPIOPinRemap(FunctionalState s, uint16_t perph)
// (wch/StdPeriphDriver/CH59x_gpio.c:216) ORs/clears the RB_PIN_UARTx bit
// into R16_PIN_ALTERNATE; ENABLE selects the second (alternate) pair.
//
// UARTx_DefInit() (CH59x_uart0/2/3.c) does NOT touch GPIO mode registers at
// all -- only main.c's console UART1 setup does (GPIOA_SetBits +
// GPIOA_ModeCfg(GPIO_ModeOut_PP_5mA) for TX, GPIO_ModeIN_PU for RX). No
// UART0/2/3 GPIO-mode reference exists anywhere in this repo (grepped
// resources/Poki/sdk too -- it only re-exports the same SDK driver, no
// wrapper). This file applies UART1's convention (the only concrete
// evidence available) to UART0/2/3 as well: TX = push-pull output 5 mA
// (driven high first, matching main.c), RX = pull-up input.
//
// pins.c layout: machine_pin_obj[] is PA0-PA15 (index 0-15) then
// PB0-PB23 (index 16-39) -- see pins.h MACHINE_PIN_OBJ_LEN. Index directly
// rather than via pin_find()+qstr construction since these are fixed,
// compile-time-known table entries.
#define PIN_A(n) (n)
#define PIN_B(n) (16 + (n))

// Deliberately ONE combined table rather than several small parallel
// arrays: each of {default pins, alt pins, remap bit} on its own is <=6
// bytes, which -msmall-data-limit=8 (Makefile ARCHFLAGS) promotes into
// .srodata -- and this port's linker script (wch/Ld/Link.ld) places
// .srodata in the .data *output section* (RAM VMA, loaded from flash),
// exactly the footgun documented in pins.h. Confirmed by inspecting the
// first version of this file's build/firmware.map: uart_default_pins (6
// B), uart_alt_pins (6 B) and a separate uart_remap_bit (3 B) each landed
// at a 0x20000xxx RAM address instead of flash, costing ~18 B of the RAM
// budget for data that never changes at runtime. Merged into one 15-byte
// struct array (5 fields/slot * 3 slots), safely over the 8-byte
// threshold as a single object, and it now links into .rodata (flash) --
// reconfirmed against the map after this change.
typedef struct _uart_hw_info_t {
    uint8_t default_tx_idx;
    uint8_t default_rx_idx;
    uint8_t alt_tx_idx;
    uint8_t alt_rx_idx;
    uint8_t remap_bit;
} uart_hw_info_t;

// Indexed by "slot": 0=UART0, 1=UART2, 2=UART3 (see uart_slot()).
static const uart_hw_info_t uart_hw_info[3] = {
    { PIN_B(7), PIN_B(4), PIN_A(14), PIN_A(15), RB_PIN_UART0 },   // UART0: default TX=PB7/RX=PB4, alt TX=PA14/RX=PA15
    { PIN_A(7), PIN_A(6), PIN_B(23), PIN_B(22), RB_PIN_UART2 },   // UART2: default TX=PA7/RX=PA6, alt TX=PB23/RX=PB22
    { PIN_A(5), PIN_A(4), PIN_B(21), PIN_B(20), RB_PIN_UART3 },   // UART3: default TX=PA5/RX=PA4, alt TX=PB21/RX=PB20
};
static const IRQn_Type uart_irqn[3] = { UART0_IRQn, UART2_IRQn, UART3_IRQn }; // 12 B as one object: already safely over the threshold

// --- Instance table (soft-reset / IRQ-vs-freed-ring safety) -----------
//
// The ISR needs to find the live machine_uart_obj_t for its UART without
// scanning Python-visible state. A plain "static machine_uart_obj_t
// *table[3]" would go stale in two ways: (1) the GC wouldn't know the
// table keeps the object (and its m_new'd rxbuf) alive, so a collection
// could free memory the ISR still writes into; (2) main.c's soft-reset
// loop calls gc_init() over the *same* static heap array on every restart
// (see main.c's `for (;;) { gc_init(heap, ...); ... }`), so any C-level
// pointer surviving a soft reset is instantly dangling once the arena is
// reused -- independent of GC reachability.
//
// Fix for (1): register the table via MP_REGISTER_ROOT_POINTER (same
// mechanism ports/samd/samd_soc.c uses for sercom_table) so it's a real GC
// root; MP_STATE_PORT expands to MP_STATE_VM per mpconfigport.h, and
// root-pointer collection runs over the qstr-preprocessed source, which
// includes this included file (extmod/machine_uart.c is in
// extmod.mk's SRC_QSTR already).
//
// Fix for (2): machine_uart_deinit_all(), called from main.c's soft-reset
// loop right after mp_deinit() and before the next gc_init(), disables
// every live UART's IRQ and NULLs its table slot. This mirrors
// ports/samd/main.c's sercom_deinit_all() call (same ordering intent:
// silence hardware and drop C-level references before the heap they point
// into gets reused) and ports/rp2/main.c's machine_uart_deinit_all().
//
// void* rather than machine_uart_obj_t* (cast at every use below): this
// declaration is also emitted into py/genhdr/root_pointers.h, which is
// #include'd from py/mpstate.h -- a header included from every core py/*.c
// file, none of which can see the machine_uart_obj_t typedef (it's local
// to this included file). ports/samd/samd_soc.c's sercom_table has the
// exact same constraint and uses the same void* workaround.
MP_REGISTER_ROOT_POINTER(void *ch592_uart_table[3]);

static inline int uart_slot(int id) {
    switch (id) {
        case 0: return 0;
        case 2: return 1;
        case 3: return 2;
        default: return -1;
    }
}

typedef struct _machine_uart_obj_t {
    mp_obj_base_t base;
    uint8_t id;             // 0, 2, or 3
    uint32_t baudrate;
    uint8_t bits;            // 5-8
    uint8_t parity;           // 0=None, 1=odd, 2=even
    uint8_t stop;              // 0=1 stop bit, 1=2 stop bits
    // ms; uint32_t (not uint16_t -- final-review finding #6) so a large
    // caller-supplied timeout=/timeout_char= kwarg (mp_arg's u_int is a
    // signed mp_int_t, effectively 31 usable bits after the >=0 check
    // below) can't silently truncate at 65535 ms (~65.5 s). Heap-allocated
    // per instance (mp_obj_malloc, at most 3 live UARTs), so the 4 extra
    // bytes here don't touch the port's static RAM budget.
    uint32_t timeout;         // read() total timeout
    uint32_t timeout_char;    // read() inter-character timeout
    const machine_pin_obj_t *tx_pin;
    const machine_pin_obj_t *rx_pin;
    uint8_t *rxbuf;            // m_new'd ring storage (GC heap, never static)
    uint16_t rxbuf_len;
    // Single-producer (IRQ handler writes rx_head), single-consumer (_read
    // et al. write rx_tail) ring. volatile per task-4-brief's
    // interrupt-safety rule; _read masks this UART's IRQ only around the
    // rx_tail read-modify-write, never around the byte copy itself.
    volatile uint16_t rx_head;
    volatile uint16_t rx_tail;
} machine_uart_obj_t;

static const char *const uart_parity_name[] = { "None", "odd", "even" };

// --- Idle hook (Ctrl-C + USB CDC servicing during blocking waits) ------
// MICROPY_EVENT_POLL_HOOK doesn't exist in this MicroPython version/tree
// (grepped py/mpconfig.h); mirrors the poll body mp_hal_delay_ms()
// (mphalport.c) already uses for the same purpose.
static void uart_poll_hook(void) {
    usb_cdc_task();
    mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS);
}

// --- RX ring ------------------------------------------------------------

static uint16_t uart_rx_avail(machine_uart_obj_t *self) {
    if (self->rxbuf_len == 0) {
        // Deinitialized (mp_machine_uart_deinit() NULLs rxbuf and zeroes
        // rxbuf_len): report "empty" rather than divide by zero below if a
        // stream method is called on a UART after deinit().
        return 0;
    }
    // Single volatile read of rx_head: safe without masking because
    // rx_head has exactly one writer (the ISR) and aligned 16-bit
    // loads/stores are atomic on rv32imac.
    uint16_t head = self->rx_head;
    uint16_t tail = self->rx_tail;
    return (uint16_t)((self->rxbuf_len + head - tail) % self->rxbuf_len);
}

// Called only from the (fast) IRQ handlers. Producer side: only writes
// rx_head, only reads rx_tail. rx_tail is only ever mutated by the
// consumer with this UART's IRQ masked (see uart_rx_get_one()), so this
// read can never observe a torn value.
static void uart_rx_put(machine_uart_obj_t *self, uint8_t b) {
    uint16_t head = self->rx_head;
    uint16_t next = (uint16_t)((head + 1) % self->rxbuf_len);
    if (next == self->rx_tail) {
        // Ring full: drop the byte (it's already popped out of the
        // hardware FIFO by the caller reading RBR -- no way to push it
        // back). No counter, per task-4-brief ("drop, don't block, count
        // nothing").
        return;
    }
    self->rxbuf[head] = b;
    self->rx_head = next;
}

// Consumer side. IRQs briefly masked around the index read-modify-write
// only -- never around the byte copy (there isn't one here beyond a local
// register grab; the caller does the copy into the user's buffer outside
// this function).
static int uart_rx_get_one(machine_uart_obj_t *self) {
    if (uart_rx_avail(self) == 0) {
        return -1;
    }
    PFIC_DisableIRQ(uart_irqn[uart_slot(self->id)]);
    uint16_t tail = self->rx_tail;
    uint8_t b = self->rxbuf[tail];
    self->rx_tail = (uint16_t)((tail + 1) % self->rxbuf_len);
    PFIC_EnableIRQ(uart_irqn[uart_slot(self->id)]);
    return b;
}

// --- IRQ handlers ---------------------------------------------------
//
// Thin per task-4-brief: drain RX FIFO into the ring, nothing else. Line
// status errors (framing/parity/overrun/break) are not surfaced as
// exceptions -- Phase 1 doesn't plumb UART error reporting -- but the
// RB_LSR_OVER_ERR/PAR_ERR/FRAME_ERR/BREAK_ERR bits in R8_UARTx_LSR are RZ
// (read-to-clear, CH592SFR.h:824-828/943-946) and RB_IER_LINE_STAT is
// enabled in uart_hw_configure() below. If nothing ever reads LSR, the
// line-status interrupt condition never clears, and the ISR re-enters
// forever on the very next instruction after returning -- starving the
// main loop and both REPL channels (final-review finding #1). The
// `(void)R8_UARTx_LSR` read below is that clear; kept unconditionally (not
// just gated behind an error branch) so it fires on every entry regardless
// of which condition (RECV_RDY or LINE_STAT) woke the ISR.
//
// The NULL branch (self not yet stored in ch592_uart_table -- see the
// ordering note above MP_STATE_PORT(ch592_uart_table[slot]) = self in
// mp_machine_uart_init_helper) used to bare-return without touching the
// hardware at all. A byte (or line-status condition) arriving in the
// narrow window between PFIC_EnableIRQ() and that store would then leave
// RECV_RDY/LINE_STAT permanently asserted with nothing draining it --
// same forever-re-entering-ISR failure as above, just triggered by a
// spurious/stale IRQ instead of a runtime line error (finding #2). Drain
// RFC/RBR and read LSR here too so a spurious IRQ before `self` is live
// can never wedge the vector.
#define UART_IRQ_HANDLER(N) \
    __attribute__((interrupt("WCH-Interrupt-fast"))) \
    void UART##N##_IRQHandler(void) { \
        machine_uart_obj_t *self = MP_STATE_PORT(ch592_uart_table[uart_slot(N)]); \
        if (self == NULL) { \
            (void)R8_UART##N##_LSR; \
            while (R8_UART##N##_RFC) { \
                (void)R8_UART##N##_RBR; \
            } \
            return; \
        } \
        (void)R8_UART##N##_LSR; \
        while (R8_UART##N##_RFC) { \
            uart_rx_put(self, R8_UART##N##_RBR); \
        } \
    }

UART_IRQ_HANDLER(0)
UART_IRQ_HANDLER(2)
UART_IRQ_HANDLER(3)

#undef UART_IRQ_HANDLER

// --- Hardware configuration (per-instance dispatch switch) -------------
//
// The SDK duplicates UARTx_BaudRateCfg/_ByteTrigCfg/_INTCfg per instance
// rather than parameterizing over a base address (CH59x_uart0/2/3.c); a
// small dispatch switch per instance is what the task-4 brief calls for.

static void uart_hw_configure(machine_uart_obj_t *self) {
    // LCR: word size (bits-5 in [0,3], 00=5bit..11=8bit per
    // CH592SFR.h:930), stop bits (bit2, 0=1bit/1=2bit), parity enable
    // (bit3) + mode (bits4:5, CH592SFR.h:933 "00-odd, 01-even, 10-mark,
    // 11-space").
    uint8_t lcr = (self->bits - 5) & 0x03;
    if (self->stop) {
        lcr |= RB_LCR_STOP_BIT;
    }
    if (self->parity != 0) {
        lcr |= RB_LCR_PAR_EN;
        if (self->parity == 2) { // even
            lcr |= (1 << 4);
        }
        // odd (self->parity == 1) is mode 00, no extra bits.
    }

    #define UART_CASE(N) \
        case N: \
            UART##N##_BaudRateCfg(self->baudrate); \
            R8_UART##N##_LCR = lcr; \
            R8_UART##N##_FCR = (UART_1BYTE_TRIG << 6) | RB_FCR_TX_FIFO_CLR | RB_FCR_RX_FIFO_CLR | RB_FCR_FIFO_EN; \
            R8_UART##N##_IER = RB_IER_TXD_EN; \
            R8_UART##N##_DIV = 1; \
            UART##N##_INTCfg(ENABLE, RB_IER_RECV_RDY | RB_IER_LINE_STAT); \
            break;

    switch (self->id) {
        UART_CASE(0)
        UART_CASE(2)
        UART_CASE(3)
        default:
            break;
    }
    #undef UART_CASE

    PFIC_EnableIRQ(uart_irqn[uart_slot(self->id)]);
}

static void uart_configure_pins(machine_uart_obj_t *self, const machine_pin_obj_t *tx, const machine_pin_obj_t *rx) {
    int slot = uart_slot(self->id);
    const uart_hw_info_t *info = &uart_hw_info[slot];
    bool is_default = (tx == &machine_pin_obj[info->default_tx_idx] && rx == &machine_pin_obj[info->default_rx_idx]);
    bool is_alt = (tx == &machine_pin_obj[info->alt_tx_idx] && rx == &machine_pin_obj[info->alt_rx_idx]);
    if (!is_default && !is_alt) {
        mp_raise_ValueError(MP_ERROR_TEXT("invalid UART pins"));
    }
    GPIOPinRemap(is_alt ? ENABLE : DISABLE, info->remap_bit);

    // TX: push-pull output, driven high before switching mode (matches
    // main.c's UART1 console setup -- the only concrete evidence in this
    // tree for this SoC's UART pin mode convention). RX: pull-up input.
    if (tx->port == PIN_PORT_A) {
        GPIOA_SetBits(tx->mask);
        GPIOA_ModeCfg(tx->mask, GPIO_ModeOut_PP_5mA);
    } else {
        GPIOB_SetBits(tx->mask);
        GPIOB_ModeCfg(tx->mask, GPIO_ModeOut_PP_5mA);
    }
    if (rx->port == PIN_PORT_A) {
        GPIOA_ModeCfg(rx->mask, GPIO_ModeIN_PU);
    } else {
        GPIOB_ModeCfg(rx->mask, GPIO_ModeIN_PU);
    }

    self->tx_pin = tx;
    self->rx_pin = rx;
}

// --- Protocol functions --------------------------------------------

static void mp_machine_uart_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    machine_uart_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "UART(%u, baudrate=%u, bits=%u, parity=%s, stop=%u, tx=%q, rx=%q, "
        "timeout=%u, timeout_char=%u, rxbuf=%u)",
        self->id, (unsigned)self->baudrate, self->bits, uart_parity_name[self->parity],
        self->stop + 1, self->tx_pin->name, self->rx_pin->name,
        self->timeout, self->timeout_char, self->rxbuf_len);
}

static void mp_machine_uart_init_helper(machine_uart_obj_t *self, size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_baudrate, ARG_bits, ARG_parity, ARG_stop, ARG_tx, ARG_rx, ARG_timeout, ARG_timeout_char, ARG_rxbuf };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_baudrate, MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_bits, MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_parity, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_INT(-1)} },
        { MP_QSTR_stop, MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_tx, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_rx, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE} },
        { MP_QSTR_timeout, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_timeout_char, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_rxbuf, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    if (args[ARG_baudrate].u_int > 0) {
        self->baudrate = args[ARG_baudrate].u_int;
    }
    if (args[ARG_bits].u_int > 0) {
        if (args[ARG_bits].u_int < 5 || args[ARG_bits].u_int > 8) {
            mp_raise_ValueError(MP_ERROR_TEXT("invalid bits"));
        }
        self->bits = args[ARG_bits].u_int;
    }
    if (args[ARG_parity].u_obj != MP_OBJ_NEW_SMALL_INT(-1)) {
        if (args[ARG_parity].u_obj == mp_const_none) {
            self->parity = 0;
        } else if (mp_obj_get_int(args[ARG_parity].u_obj) & 1) {
            self->parity = 1; // odd
        } else {
            self->parity = 2; // even
        }
    }
    if (args[ARG_stop].u_int > 0) {
        self->stop = (args[ARG_stop].u_int - 1) & 1;
    }
    if (args[ARG_timeout].u_int >= 0) {
        self->timeout = args[ARG_timeout].u_int;
    }
    if (args[ARG_timeout_char].u_int >= 0) {
        self->timeout_char = args[ARG_timeout_char].u_int;
    }

    size_t rxbuf_len = self->rxbuf_len;
    if (args[ARG_rxbuf].u_int > 0) {
        rxbuf_len = (size_t)args[ARG_rxbuf].u_int;
        if (rxbuf_len < UART_MIN_RXBUF_LEN) {
            rxbuf_len = UART_MIN_RXBUF_LEN;
        } else if (rxbuf_len > UART_MAX_RXBUF_LEN) {
            mp_raise_ValueError(MP_ERROR_TEXT("rxbuf too large"));
        }
    } else if (rxbuf_len == 0) {
        // mp_machine_uart_deinit() zeroes rxbuf_len (and NULLs rxbuf) so a
        // deinitialized instance reports "empty" rather than dividing by
        // zero (see uart_rx_avail()). If UART.init() is then called again
        // without an explicit rxbuf= kwarg, self->rxbuf_len is still 0 here
        // -- restore the constructor's default instead of allocating a
        // zero-length ring: m_new(uint8_t, 0) returns NULL, so the ISR
        // would write through a NULL rxbuf pointer and every ring index
        // computed with `% self->rxbuf_len` below would divide by zero
        // (final-review finding #3).
        rxbuf_len = UART_DEFAULT_RXBUF_LEN;
    }

    // Resolve tx/rx pins: explicit kwargs must be supplied as a matching
    // pair (default or alternate); if neither is given, keep whatever
    // pins are already set (construction-time default pair).
    const machine_pin_obj_t *tx = self->tx_pin;
    const machine_pin_obj_t *rx = self->rx_pin;
    if (args[ARG_tx].u_obj != mp_const_none || args[ARG_rx].u_obj != mp_const_none) {
        if (args[ARG_tx].u_obj == mp_const_none || args[ARG_rx].u_obj == mp_const_none) {
            mp_raise_ValueError(MP_ERROR_TEXT("tx and rx must be given together"));
        }
        tx = pin_find(args[ARG_tx].u_obj);
        rx = pin_find(args[ARG_rx].u_obj);
    }

    // Disable this UART's IRQ while we reconfigure it and (re)allocate the
    // ring: nothing must land in a ring mid-resize, and nothing must fire
    // into hardware mid-reconfiguration.
    int slot = uart_slot(self->id);
    PFIC_DisableIRQ(uart_irqn[slot]);

    if (rxbuf_len != self->rxbuf_len || self->rxbuf == NULL) {
        // rxbuf lives on the GC heap (m_new), never static -- see
        // task-4-brief's RAM constraint.
        self->rxbuf = m_new(uint8_t, rxbuf_len);
        self->rxbuf_len = rxbuf_len;
    }
    self->rx_head = 0;
    self->rx_tail = 0;

    uart_configure_pins(self, tx, rx);

    // Store the table pointer BEFORE uart_hw_configure() (its last action
    // is PFIC_EnableIRQ()) -- the ring is already (re)allocated and its
    // indices reset above, so it's safe for the ISR to see a fully-formed
    // `self` the instant the IRQ can fire. Storing it after
    // uart_hw_configure() left a window where a byte (or spurious
    // line-status condition) arriving right after the IRQ was enabled
    // would make the ISR read NULL, take the "not yet live" branch, and --
    // before finding #1/#2's fix -- return without draining anything,
    // re-entering forever (final-review finding #2). The ISR's NULL branch
    // now also drains RFC/RBR/LSR itself as a second, independent layer of
    // protection, so this reordering and that drain are complementary, not
    // alternatives.
    MP_STATE_PORT(ch592_uart_table[slot]) = self;

    uart_hw_configure(self); // re-enables the IRQ
}

static mp_obj_t mp_machine_uart_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args) {
    mp_arg_check_num(n_args, n_kw, 1, MP_OBJ_FUN_ARGS_MAX, true);

    mp_int_t id = mp_obj_get_int(args[0]);
    if (id == 1) {
        mp_raise_ValueError(MP_ERROR_TEXT("UART(1) is the console"));
    }
    int slot = uart_slot(id);
    if (slot < 0) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("UART(%d) doesn't exist"), (int)id);
    }

    machine_uart_obj_t *self = mp_obj_malloc(machine_uart_obj_t, &machine_uart_type);
    self->id = (uint8_t)id;
    self->baudrate = UART_DEFAULT_BAUDRATE;
    self->bits = 8;
    self->parity = 0;
    self->stop = 0;
    self->timeout = 0;      // non-blocking by default (matches esp32; see UART_DEFAULT_* comment above)
    self->timeout_char = 0;
    self->rxbuf = NULL;
    self->rxbuf_len = UART_DEFAULT_RXBUF_LEN;
    self->rx_head = 0;
    self->rx_tail = 0;
    self->tx_pin = &machine_pin_obj[uart_hw_info[slot].default_tx_idx];
    self->rx_pin = &machine_pin_obj[uart_hw_info[slot].default_rx_idx];

    mp_map_t kw_args;
    mp_map_init_fixed_table(&kw_args, n_kw, args + n_args);
    mp_machine_uart_init_helper(self, n_args - 1, args + 1, &kw_args);

    return MP_OBJ_FROM_PTR(self);
}

static void mp_machine_uart_deinit(machine_uart_obj_t *self) {
    int slot = uart_slot(self->id);
    if (MP_STATE_PORT(ch592_uart_table[slot]) != self) {
        return; // already deinitialized, or superseded by a newer instance
    }
    PFIC_DisableIRQ(uart_irqn[slot]);
    MP_STATE_PORT(ch592_uart_table[slot]) = NULL;
    // rxbuf is GC-owned (m_new'd): don't free it, just drop the reference
    // so the collector can reclaim it once nothing else points to self.
    self->rxbuf = NULL;
    self->rxbuf_len = 0;
}

// Called from main.c's soft-reset loop, after mp_deinit() and before the
// next gc_init() reuses the static heap array -- see the big comment above
// MP_REGISTER_ROOT_POINTER for why this has to happen at exactly that
// point rather than relying on GC reachability.
void machine_uart_deinit_all(void) {
    for (int slot = 0; slot < 3; slot++) {
        machine_uart_obj_t *self = MP_STATE_PORT(ch592_uart_table[slot]);
        if (self != NULL) {
            PFIC_DisableIRQ(uart_irqn[slot]);
            MP_STATE_PORT(ch592_uart_table[slot]) = NULL;
        }
    }
}

static mp_int_t mp_machine_uart_any(machine_uart_obj_t *self) {
    return uart_rx_avail(self);
}

static bool mp_machine_uart_txdone(machine_uart_obj_t *self) {
    switch (self->id) {
        case 0: return (R8_UART0_LSR & RB_LSR_TX_ALL_EMP) != 0;
        case 2: return (R8_UART2_LSR & RB_LSR_TX_ALL_EMP) != 0;
        case 3: return (R8_UART3_LSR & RB_LSR_TX_ALL_EMP) != 0;
        default: return true;
    }
}

// Time (ms) to shift out one frame at the configured line settings/baudrate:
// 1 start bit + data bits + (1 if parity enabled) + (1 or 2 stop bits).
// Used by both write() (per-byte deadline floor, finding #4) and
// MP_STREAM_FLUSH (baudrate-derived cap, finding #7) so a slow baudrate
// can't make either time out mid-transfer while the FIFO is still
// genuinely draining. Ceiling division plus a +2 ms tick-quantization
// margin: a 1 ms-granularity tick can elapse in arbitrarily little real
// time, so a bare floor(frame_ms) (or even a 1 ms floor) can trip the
// deadline while the FIFO is still draining on schedule. With the +2, a
// deadline trip requires more than frame_ceil+1 ms of genuine stall,
// which a draining FIFO can never produce (re-review of finding #4).
static uint32_t uart_frame_time_ms(machine_uart_obj_t *self) {
    uint32_t bits_per_frame = 1 + self->bits + (self->parity != 0 ? 1 : 0) + (self->stop ? 2 : 1);
    return (bits_per_frame * 1000 + self->baudrate - 1) / self->baudrate + 2;
}

static mp_uint_t mp_machine_uart_read(mp_obj_t self_in, void *buf_in, mp_uint_t size, int *errcode) {
    machine_uart_obj_t *self = MP_OBJ_TO_PTR(self_in);
    uint8_t *dest = buf_in;
    mp_uint_t start = mp_hal_ticks_ms();
    mp_uint_t deadline = start + self->timeout;

    size_t i = 0;
    while (i < size) {
        int b = uart_rx_get_one(self);
        if (b < 0) {
            // Wraparound-safe "now >= deadline" (mp_hal_ticks_ms() is a
            // 32-bit free-running ms counter).
            if ((int32_t)(mp_hal_ticks_ms() - deadline) >= 0) {
                break;
            }
            uart_poll_hook();
            continue;
        }
        dest[i++] = (uint8_t)b;
        deadline = mp_hal_ticks_ms() + self->timeout_char;
    }

    if (i == 0 && size > 0) {
        *errcode = MP_EAGAIN;
        return MP_STREAM_ERROR;
    }
    return i;
}

static mp_uint_t mp_machine_uart_write(mp_obj_t self_in, const void *buf_in, mp_uint_t size, int *errcode) {
    machine_uart_obj_t *self = MP_OBJ_TO_PTR(self_in);
    const uint8_t *src = buf_in;
    // Wait floor per FIFO-full check: at least one frame's transmit time,
    // so a still-draining 8-byte TX FIFO can never trip the deadline
    // between two bytes even at self->timeout == 0 (the constructor
    // default). Without this, the old single-shot `deadline` computed
    // once up front trips on the very first FIFO-full check once the
    // 8-byte hardware FIFO fills, truncating any write longer than 8
    // bytes (final-review finding #4).
    mp_uint_t wait_ms = uart_frame_time_ms(self);
    if (self->timeout > wait_ms) {
        wait_ms = self->timeout;
    }
    mp_uint_t deadline = mp_hal_ticks_ms() + wait_ms;

    size_t i = 0;
    while (i < size) {
        bool fifo_full;
        switch (self->id) {
            case 0: fifo_full = (R8_UART0_TFC == UART_FIFO_SIZE); break;
            case 2: fifo_full = (R8_UART2_TFC == UART_FIFO_SIZE); break;
            case 3: fifo_full = (R8_UART3_TFC == UART_FIFO_SIZE); break;
            default: fifo_full = true; break;
        }
        if (fifo_full) {
            if ((int32_t)(mp_hal_ticks_ms() - deadline) >= 0) {
                break;
            }
            uart_poll_hook();
            continue;
        }
        switch (self->id) {
            case 0: R8_UART0_THR = src[i]; break;
            case 2: R8_UART2_THR = src[i]; break;
            case 3: R8_UART3_THR = src[i]; break;
            default: break;
        }
        i++;
        // Progress-based deadline refresh -- every byte accepted into the
        // FIFO pushes the deadline back out by wait_ms, mirroring how
        // read()'s timeout_char refresh (above) re-arms on every byte
        // received. Only a genuine stall (FIFO stops draining, e.g. no RX
        // side ever reads it) can now hit the deadline; cumulative
        // multi-byte transmit time never can.
        deadline = mp_hal_ticks_ms() + wait_ms;
    }

    if (i == 0 && size > 0) {
        *errcode = MP_EAGAIN;
        return MP_STREAM_ERROR;
    }
    return i;
}

static mp_uint_t mp_machine_uart_ioctl(mp_obj_t self_in, mp_uint_t request, uintptr_t arg, int *errcode) {
    machine_uart_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_uint_t ret;
    if (request == MP_STREAM_POLL) {
        uintptr_t flags = arg;
        ret = 0;
        if ((flags & MP_STREAM_POLL_RD) && uart_rx_avail(self) > 0) {
            ret |= MP_STREAM_POLL_RD;
        }
        if (flags & MP_STREAM_POLL_WR) {
            bool fifo_full;
            switch (self->id) {
                case 0: fifo_full = (R8_UART0_TFC == UART_FIFO_SIZE); break;
                case 2: fifo_full = (R8_UART2_TFC == UART_FIFO_SIZE); break;
                case 3: fifo_full = (R8_UART3_TFC == UART_FIFO_SIZE); break;
                default: fifo_full = true; break;
            }
            if (!fifo_full) {
                ret |= MP_STREAM_POLL_WR;
            }
        }
    } else if (request == MP_STREAM_FLUSH) {
        // Cap derived from baudrate: 8 frames' worth (UART_FIFO_SIZE, the
        // deepest the TX FIFO can be) plus a fixed margin, floored at
        // 100 ms. A fixed 100 ms cap (the old behavior) is generous at
        // 115200 baud but is *not enough* time to drain a full 8-byte FIFO
        // at low bauds (e.g. 300 baud: one frame alone is ~33 ms, 8 frames
        // ~267 ms) -- flush() would then raise ETIMEDOUT on a link that's
        // simply slow, not stalled (final-review finding #7).
        mp_uint_t cap = (mp_uint_t)uart_frame_time_ms(self) * UART_FIFO_SIZE + 20;
        if (cap < 100) {
            cap = 100;
        }
        mp_uint_t deadline = mp_hal_ticks_ms() + cap;
        while (!mp_machine_uart_txdone(self)) {
            if ((int32_t)(mp_hal_ticks_ms() - deadline) >= 0) {
                *errcode = MP_ETIMEDOUT;
                return MP_STREAM_ERROR;
            }
            uart_poll_hook();
        }
        ret = 0;
    } else {
        *errcode = MP_EINVAL;
        ret = MP_STREAM_ERROR;
    }
    return ret;
}

#define MICROPY_PY_MACHINE_UART_CLASS_CONSTANTS
