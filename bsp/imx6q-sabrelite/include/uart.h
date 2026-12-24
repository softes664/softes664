/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Console UART2 (SABRE Lite DEBUG port), 115200 8N1, polled: set-up, one byte with a bounded wait,
 * the write without waiting and the wait for the end of transmission; the text forms are those of
 * the console (console.h).
 * Requirements: LLR-BSP-070..075, 078, 079, 240. */
#ifndef BSP_UART_H
#define BSP_UART_H

#include <stdint.h>

/* Status codes of uart_init(). */
#define UART_RC_OK              ((int32_t)0)
#define UART_RC_BAD_CLOCK       ((int32_t)-1)   /* module_hz below UART_CALC_MODULE_HZ_MIN */
#define UART_RC_RESET_TIMEOUT   ((int32_t)-2)   /* UART soft reset not ended within 1000 us */

/*
 * Console state: the console is on while UART2 UCR1 UARTEN and UCR2 TXEN are both set (by
 * uart_init(), or by the loader before it). While it is off, uart_putc(), uart_write() and
 * uart_flush() return without writing a UART register (a UTXD write to a disabled UART is a bus
 * transfer error, RM 64.11), so every BSP path can call them, also an exception report before
 * uart_init() or after a failed uart_init(). There is no console-failed
 * state: each character wait is bounded (uart_putc()), so a UART that does not drain costs at most
 * one bound per character and the caller goes on.
 * Every wait of this module is bounded by time on the timer (timer_wait_reg(), with its second
 * bound by iteration count when the counter does not run).
 */

/*
 * Set up UART2 as the console, 115200 8N1, polled, in this order: a UART left on by the loader is
 * first drained as uart_flush() does; clock gates, pins EIM_D26/EIM_D27; UART disabled and soft
 * reset (UCR1, UCR2 written 0); when module_hz is below UART_CALC_MODULE_HZ_MIN (uart_calc.h)
 * nothing more is done (console off); else a wait for the end of the soft reset (UTS SOFTRST, at
 * most 1000 us); when it ends, divisors from module_hz (uart_calc_ubmr()), frame format, UARTEN.
 * Preconditions: timer_init() done; module_hz is the UART module clock from the CCM
 * (clock_get()->uart, or the caller's fallback).
 * Returns UART_RC_OK with the console on; UART_RC_BAD_CLOCK (no UBMR computed or written) or
 * UART_RC_RESET_TIMEOUT (no divisor or format written), both with the console off (UCR1 and UCR2
 * left 0).
 * Side effects: CCM_CCGR5, IOMUXC and UART2 registers; on UART_RC_OK returns no earlier than 1 ms
 * after the UART is enabled (TXD idle, busy wait).
 */
int32_t uart_init(uint32_t module_hz);

/*
 * Send one character. Console off (see above): nothing is written. Console on: wait while the TX
 * FIFO is full (UTS TXFULL), at most 200 us (one character time at 115200 baud is 86.8 us: margin
 * 2.3), then write c to UTXD; when the FIFO is still full at the time-out, c is dropped (not
 * written, not reported).
 * Preconditions: timer_init() done, or, before it, the GPT clock gate left on by the loader
 * (CCM_CCGR1 CG10/CG11; with them off a GPT read may not end): the wait reads GPT_CNT
 * (timer_wait_reg()), and before timer_init() its iteration bound ends the wait.
 * Side effects: register reads; at most one UTXD write; busy wait up to 200 us.
 */
void uart_putc(char c);

/*
 * Write the bytes p[0] to p[n - 1] to the TX FIFO, in order, until it is full (UTS TXFULL) or all
 * are written; never waits. Console off: nothing is written.
 * Returns the number of bytes written (0 to n).
 * Preconditions: p points to n bytes; no other writer of the UART can run meanwhile.
 * Side effects: at most n UTXD writes and n + 2 register reads.
 */
uint32_t uart_write(const uint8_t *p, uint32_t n);

/*
 * Console on: wait until transmission is complete (USR2 TXDC), at most 6000 us (the 32-character
 * TX FIFO and the shift register at 115200 baud: 33 x 86.8 us = 2.86 ms; margin 2.1); the time-out
 * is not reported (the callers go on in both cases). Console off: returns at once.
 * Preconditions: as uart_putc(). Side effects: register reads; busy wait up to 6000 us.
 */
void uart_flush(void);

#endif /* BSP_UART_H */
