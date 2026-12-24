/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* GPT free-running counter from the 24 MHz crystal (independent of PLLs).
 * Requirements: LLR-BSP-001..005, 130..132. */
#ifndef BSP_TIMER_H
#define BSP_TIMER_H

#include <stdbool.h>
#include <stdint.h>

#define TIMER_HZ  3000000u      /* 24 MHz / 8 */

/* Status codes of timer_init() and timer_wait_reg(). */
#define TIMER_RC_OK             ((int32_t)0)
#define TIMER_RC_TIMEOUT        ((int32_t)-1)   /* condition not met within the time-out */
#define TIMER_RC_RESET_TIMEOUT  ((int32_t)-2)   /* GPT soft reset not ended within its bound */

/*
 * Bounded waits (timer_delay_us(), timer_wait_reg()) end on the first of two bounds: the time on
 * the GPT counter, and a count of loop iterations independent of the counter, 16 per microsecond
 * of the wait, so that a counter that does not run (GPT stopped or not clocked) also ends the wait.
 * The count is not reached while the counter runs: one loop iteration takes at least one GPT_CNT
 * read, 136.4 ns measured on the board (so 16 iterations last at least 2.18 us per microsecond of
 * the wait: margin 2.18). With the counter stopped a wait lasts 16 * us iterations (worst case
 * stated in the LLR). The range of us and timeout_us (at most 10000000, 10 s) keeps us * 3 ticks
 * and 16 * us iterations below 2^32.
 */

/*
 * Start the GPT as a free-running up-counter at TIMER_HZ from the 24 MHz crystal (no PLL needed),
 * GPT interrupts off, status flags cleared.
 * Preconditions: none; called once before any other timer function.
 * Returns TIMER_RC_OK, or TIMER_RC_RESET_TIMEOUT when the GPT soft reset did not end within
 * 100000 register reads (no time base exists yet for a time bound); the set-up is done in both
 * cases, the caller stops the start-up on the error (bsp_init()).
 * Side effects: GPT clock gates on (CCM_CCGR1); GPT soft reset and set-up.
 */
int32_t timer_init(void);

/*
 * Returns the raw counter; it wraps every 2^32 / TIMER_HZ s (~1432 s). Use unsigned differences.
 * Preconditions: timer_init() done. Side effects: none (one register read).
 */
uint32_t timer_ticks(void);

/*
 * Busy-wait at least `us` microseconds: one counter tick more than us * 3 is seen, so a start
 * read just before a counter increment does not shorten the wait. Also ends after 16 * us + 1
 * counter reads (second bound, see above): a counter that does not run does not hold the CPU.
 * Preconditions: timer_init() done; us <= 10000000 (10 s). Side effects: the CPU is busy for the
 * wait.
 */
void timer_delay_us(uint32_t us);

/*
 * Wait until (register at addr & mask) == want, at most timeout_us microseconds on the
 * free-running counter and at most 16 * timeout_us + 1 loop iterations (second bound, see above).
 * The register is read once more after a bound has been seen, so a condition met just before the
 * deadline is not reported as a time-out.
 * Preconditions: timer_init() done; timeout_us <= 10000000 (10 s); addr is a mapped register that
 * may be read repeatedly.
 * Returns TIMER_RC_OK when the condition was met, else TIMER_RC_TIMEOUT (either bound).
 * Side effects: register reads; busy wait up to timeout_us (counter running).
 */
int32_t timer_wait_reg(uint32_t addr, uint32_t mask, uint32_t want, uint32_t timeout_us);

/*
 * Schedule compare (one channel: GPT output compare 1, OF1). The counter is free-running and not
 * reset by a compare, so an absolute value works across the wrap. The
 * interrupt (IRQ_ID_GPT) is routed by the caller (irq_fiq_attach() for the schedule FIQ).
 */

/*
 * Arm the compare at the absolute counter value t, replacing a value armed earlier: GPT
 * interrupts disabled (write completed by a read-back), OCR1 = t, OF1 cleared, OF1 interrupt
 * enabled. No wait. The arming takes effect at the OF1 clear: a value whose event the GPT latches
 * between the OCR1 write and the OF1 clear (t within a few counts of the counter at the call) is
 * cleared with it and gives no event (it reads not reached; such near values are excluded by the
 * caller's timing).
 * Returns the acknowledge count (timer_cmp_ack()) read after the OF1 clear and before the
 * interrupt enable: the value to pass to timer_cmp_reached() for t.
 * Preconditions: timer_init() done; never replace a value not yet reached: an earlier value is
 * replaced only after its event was acknowledged (timer_cmp_ack()) or when it is late (passed
 * without being reached, so not reached again before the wrap). Replacing a value the counter is
 * about to reach could let its OF1 latch after the clear and give an event for t that t did not
 * cause (a FIQ for a value not reached). The callers meet it: the schedule handler re-arms
 * after the acknowledge, the first arm has no earlier value. Side effects: GPT_IR, GPT_OCR1,
 * GPT_SR.
 */
uint32_t timer_cmp_arm(uint32_t t);

/*
 * Returns true when the compare event of the value armed by the timer_cmp_arm() call that
 * returned acks has occurred: OF1 set, or timer_cmp_ack() run since that arm (acknowledge count
 * different from acks; OF1 is read first). Else false. A timer_cmp_arm() nested in between (the
 * compare handler re-arming) does not hide the event: the count is only incremented.
 * The GPT sets OF1 one counter clock after the counter equals the compare value (RM 30.4.2.2,
 * Figure 30-5): a caller that has read the counter at t sees the event only on a later counter
 * clock, so it reads the event once the counter is past t (board_sched_arm(): 2 counts past).
 * Preconditions: timer_init() done; acks returned by the last timer_cmp_arm() of the caller's
 * level. Side effects: none (register and count reads).
 */
bool timer_cmp_reached(uint32_t acks);

/*
 * Acknowledge the compare event: OF1 interrupt disabled (no second event when the counter comes
 * round to the same value after the wrap), OF1 cleared, acknowledge count incremented, then GPT_SR
 * read back and a DSB: the read-back (same peripheral, after both writes) has completed before
 * the function returns, so both writes have reached the GPT before the caller's end of interrupt
 * (no second FIQ for the same value: a pending state the GIC sampled from the line before it went
 * low is withdrawn with the line, and the FIQ dispatch then reads the spurious ID 1023). Called
 * by the compare (FIQ) handler before its work.
 * Preconditions: timer_init() done; called only at the FIQ level (the count has one writer).
 * Side effects: GPT_IR, GPT_SR, the acknowledge count.
 */
void timer_cmp_ack(void);

#endif /* BSP_TIMER_H */
