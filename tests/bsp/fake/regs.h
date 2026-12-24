/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host substitute of bsp/imx6q-sabrelite/include/regs.h: the fake register file of the BSP host tests
 * that compile a file with register access (tests/bsp/test_enet.c, test_irq.c, test_wdog.c).
 * Pre-included by the test build (-include tests/bsp/fake/regs.h): it takes the include guard of
 * the real regs.h, so the file under test gets these functions instead of the volatile accesses at
 * fixed addresses.
 *
 * Register model (fake_regs.c): every register is a 32-bit value at its address, 0 until written;
 * a write stores the value, a read returns it, or the value set by fake_reg_force() (a register
 * whose read differs from the last write, e.g. a TDAR bit the MAC cleared).
 * Access log: every register read and write, and every event the test's own fakes add with
 * fake_log_add() (barriers, cache syncs, counter reads), in program order.
 */
#ifndef BSP_REGS_H
#define BSP_REGS_H

#include <stdint.h>

/* Base addresses as in the real regs.h (compared by make test-config). */
#define CCM_BASE        0x020C4000u
#define CCM_ANALOG_BASE 0x020C8000u
#define IOMUXC_BASE     0x020E0000u
#define UART2_BASE      0x021E8000u
#define WDOG1_BASE      0x020BC000u
#define WDOG2_BASE      0x020C0000u
#define GPT_BASE        0x02098000u
#define SRC_BASE        0x020D8000u
#define A9_PERIPH_BASE  0x00A00000u

/* Kinds of log entries: register accesses (by the model) and events of the test's fakes. */
typedef enum {
    FAKE_EV_READ = 1,       /* register read: addr, value read */
    FAKE_EV_WRITE,          /* register write: addr, value written */
    FAKE_EV_READ16,
    FAKE_EV_WRITE16,
    FAKE_EV_DSB,            /* events of the test's own fakes (value as the fake defines it) */
    FAKE_EV_DMB,
    FAKE_EV_SYNC,
    FAKE_EV_TICKS,
    FAKE_EV_CALL            /* a handler or collaborator call logged by a test fake */
} fake_ev_kind_t;

typedef struct {
    fake_ev_kind_t kind;
    uint32_t addr;
    uint32_t value;
    uint32_t watched;       /* the word of fake_log_watch() when the entry was added, else 0 */
} fake_ev_t;

#define FAKE_LOG_MAX    4096u

/* Clear every register, every forced read value and the log. */
void fake_regs_reset(void);
/* Clear the log only (registers kept). */
void fake_log_clear(void);
/* Word read into each later log entry (watched), e.g. a result the code under test stores between two
 * accesses; NULL (also after fake_regs_reset()): none. */
void fake_log_watch(const uint32_t *word);
/* Append an event (kind, addr, value) of a test fake. More than FAKE_LOG_MAX entries since the last
 * clear: the rest is dropped, and the next look at the log (the three functions below) aborts the
 * program. A test that does not look at the log may exceed it (a wait up to its bound). */
void fake_log_add(fake_ev_kind_t kind, uint32_t addr, uint32_t value);
/* Number of entries and entry i (i < fake_log_count()). */
uint32_t fake_log_count(void);
const fake_ev_t *fake_log_at(uint32_t i);
/* Number of entries of kind at addr (addr ignored for the event kinds of the test fakes). */
uint32_t fake_log_count_of(fake_ev_kind_t kind, uint32_t addr);

/* Stored value of the register at addr (no log entry); set it without a log entry. */
uint32_t fake_reg_get(uint32_t addr);
void fake_reg_set(uint32_t addr, uint32_t value);
/* Reads of addr return value until fake_regs_reset(). */
void fake_reg_force(uint32_t addr, uint32_t value);

/* Change of the hardware between two accesses: addr is set to value right after the n-th register
 * access from now (1: the next one); at most FAKE_LATER_MAX changes, until fake_regs_reset(). */
#define FAKE_LATER_MAX  4u
void fake_reg_set_later(uint32_t n, uint32_t addr, uint32_t value);

/* Model accesses (logged). */
uint32_t fake_reg_read(uint32_t addr);
void fake_reg_write(uint32_t addr, uint32_t value);
uint16_t fake_reg_read16(uint32_t addr);
void fake_reg_write16(uint32_t addr, uint16_t value);

static inline uint32_t reg_read(uint32_t addr)
{
    return fake_reg_read(addr);
}

static inline void reg_write(uint32_t addr, uint32_t value)
{
    fake_reg_write(addr, value);
}

static inline void reg_write16(uint32_t addr, uint16_t value)
{
    fake_reg_write16(addr, value);
}

static inline uint16_t reg_read16(uint32_t addr)
{
    return fake_reg_read16(addr);
}

#endif /* BSP_REGS_H */
