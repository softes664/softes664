/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * GPT free-running counter and schedule compare of the SABRE Lite (timer.h): set-up, counter read,
 * compare arm and acknowledge, bounded waits. Module timer. Details: timer.h.
 */
#include <stdbool.h>
#include <stdint.h>
#include "timer.h"
#include "regs.h"

/*
 * GPT (General Purpose Timer), i.MX 6Dual/6Quad Reference Manual, GPT chapter.
 * Clock: 24 MHz crystal (CLKSRC=101, EN_24M) with PRESCALER24M /8 = 3 MHz,
 * the configuration Linux uses for i.MX6Q TO1.1+ (this board: TO1.2).
 * No PLL dependency, so the time base is valid before clock_init().
 */

#define CCM_CCGR1           (CCM_BASE + 0x6Cu)
#define CCM_CCGR1_GPT       ((uint32_t)0xFu << 20)          /* CG10 gpt, CG11 gpt_serial */

#define GPT_CR              (GPT_BASE + 0x00u)
#define GPT_PR              (GPT_BASE + 0x04u)
#define GPT_SR              (GPT_BASE + 0x08u)
#define GPT_IR              (GPT_BASE + 0x0Cu)
#define GPT_OCR1            (GPT_BASE + 0x10u)
#define GPT_CNT             (GPT_BASE + 0x24u)

#define GPT_CR_EN           ((uint32_t)1u << 0)
#define GPT_CR_ENMOD        ((uint32_t)1u << 1)             /* reset counter on enable */
#define GPT_CR_WAITEN       ((uint32_t)1u << 3)
#define GPT_CR_CLKSRC_24M   ((uint32_t)5u << 6)
#define GPT_CR_FRR          ((uint32_t)1u << 9)             /* free-run */
#define GPT_CR_EN_24M       ((uint32_t)1u << 10)
#define GPT_CR_SWR          ((uint32_t)1u << 15)
#define GPT_PR_PRE24M_DIV8  ((uint32_t)7u << 12)
#define GPT_SR_ALL          0x3Fu
#define GPT_SR_OF1          ((uint32_t)1u << 0)
#define GPT_IR_OF1IE        ((uint32_t)1u << 0)

#define GPT_RESET_WAIT_MAX  100000u
#define TICKS_PER_US        (TIMER_HZ / 1000000u)
/* Second bound of the waits (timer.h): loop iterations per microsecond of the wait, independent of
 * the counter. One iteration takes at least one GPT_CNT read, 136.4 ns measured on the board, so
 * 16 iterations last at least 2.18 us per microsecond (margin 2.18; timer_wait_reg() has a
 * register read more per iteration: margin 4.36). Measured on the board with the GPT stopped (by
 * the global timer): 272.7 ns per timer_delay_us() iteration (margin 4.36) and 348.5 to 363.6 ns
 * per timer_wait_reg() iteration (margin at least 5.58), so the margin is at least 2 also on the
 * measured loops. us <= 10000000 keeps 16 * us + 1 below 2^32. */
#define LOOPS_PER_US        16u

/* Acknowledge count: incremented only by timer_cmp_ack() (FIQ level), read at any level
 * (one writer; a 32-bit aligned volatile read is one access). Wraps modulo 2^32. */
static volatile uint32_t cmp_ack_count;

/* Implements: LLR-BSP-001 */
int32_t timer_init(void)
{
    uint32_t n = 0u;
    bool reset_done;

    reg_write(CCM_CCGR1, reg_read(CCM_CCGR1) | CCM_CCGR1_GPT);

    reg_write(GPT_CR, 0u);
    reg_write(GPT_CR, GPT_CR_SWR);
    do {
        reset_done = (reg_read(GPT_CR) & GPT_CR_SWR) == 0u;
        n++;
    } while (!reset_done && (n < GPT_RESET_WAIT_MAX));

    reg_write(GPT_IR, 0u);
    reg_write(GPT_SR, GPT_SR_ALL);
    reg_write(GPT_CR, GPT_CR_EN_24M);                /* enable 24M input first */
    reg_write(GPT_CR, GPT_CR_EN_24M | GPT_CR_CLKSRC_24M | GPT_CR_FRR |
                      GPT_CR_WAITEN | GPT_CR_ENMOD);
    reg_write(GPT_PR, GPT_PR_PRE24M_DIV8);
    reg_write(GPT_CR, reg_read(GPT_CR) | GPT_CR_EN);
    return reset_done ? TIMER_RC_OK : TIMER_RC_RESET_TIMEOUT;   /* last read of the wait */
}

/* Implements: LLR-BSP-002 */
uint32_t timer_ticks(void)
{
    return reg_read(GPT_CNT);
}

/* Implements: LLR-BSP-003 */
void timer_delay_us(uint32_t us)
{
    const uint32_t start = timer_ticks();
    const uint32_t wait = us * TICKS_PER_US;                /* us <= 1e7: below 2^31 */
    const uint32_t reads_max = (us * LOOPS_PER_US) + 1u;    /* second bound, see above */
    uint32_t reads = 1u;                                    /* the start read */
    bool passed = false;

    while (!passed && (reads < reads_max)) {
        passed = (timer_ticks() - start) > wait;
        reads++;
    }
}

/* Bounded register wait (see timer.h). */
/* Implements: LLR-BSP-004, LLR-BSP-005 */
int32_t timer_wait_reg(uint32_t addr, uint32_t mask, uint32_t want, uint32_t timeout_us)
{
    const uint32_t t0 = timer_ticks();
    const uint32_t limit = timeout_us * TICKS_PER_US;           /* timeout_us <= 1e7 */
    const uint32_t loops_max = (timeout_us * LOOPS_PER_US) + 1u; /* second bound, see above */
    uint32_t loops = 0u;
    bool reached;
    bool expired;

    /* The time is read before the register: the last read comes after a bound was seen. */
    do {
        expired = (timer_ticks() - t0) >= limit;
        reached = (reg_read(addr) & mask) == want;
        loops++;
    } while (!reached && !expired && (loops < loops_max));
    return reached ? TIMER_RC_OK : TIMER_RC_TIMEOUT;
}

/* Implements: LLR-BSP-130 */
uint32_t timer_cmp_arm(uint32_t t)
{
    uint32_t acks;

    reg_write(GPT_IR, 0u);
    (void)reg_read(GPT_IR);                     /* the disable has reached the GPT */
    reg_write(GPT_OCR1, t);                     /* free-run: the counter is not reset */
    reg_write(GPT_SR, GPT_SR_OF1);              /* after the write: no match of the old value */
    acks = cmp_ack_count;                       /* before the enable: every ack of t comes later */
    reg_write(GPT_IR, GPT_IR_OF1IE);
    return acks;
}

/* Implements: LLR-BSP-131 */
bool timer_cmp_reached(uint32_t acks)
{
    const bool flag = (reg_read(GPT_SR) & GPT_SR_OF1) != 0u;   /* flag first, then the count */
    const bool acked = cmp_ack_count != acks;

    return flag || acked;
}

/* Data Synchronization Barrier: the core waits until the GPT_SR read-back has completed, so the
 * caller's later EOI store (GIC, another peripheral: Device order does not cover it) is issued
 * after both acknowledge writes have reached the GPT. */
/* Implements: LLR-BSP-132 */
static void cmp_ack_dsb(void)
{
    __asm__ volatile("dsb" ::: "memory");
}

/* Implements: LLR-BSP-132 */
void timer_cmp_ack(void)
{
    reg_write(GPT_IR, 0u);
    reg_write(GPT_SR, GPT_SR_OF1);
    cmp_ack_count++;
    (void)reg_read(GPT_SR);                     /* same peripheral: after both writes */
    cmp_ack_dsb();                              /* read complete before the caller's EOI */
}
