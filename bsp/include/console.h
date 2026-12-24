/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Console of the board support packages: one contract and one module for every board
 * (bsp/common/console/console.c). The text of a normal start-up and of operation goes into a
 * buffer (put) and from there to the UART in small pieces (drain), so nothing waits for the
 * console. Text that must go out at once, when nothing waits for the End System any more (stop
 * paths), takes the direct output: the same text forms, sent polled. The board gives the buffer
 * size and the drain cap (board_config.h) and the UART services (uart.h).
 * Requirements: LLR-CON-001..009.
 *
 * Levels: one thread-level writer puts, one level drains. No lock and no masking: the schedule and
 * the RX level may interrupt a put, the schedule level may interrupt a drain. The buffer is empty
 * after the start-up clear of .bss: no initialisation call.
 */
#ifndef BSP_CONSOLE_H
#define BSP_CONSOLE_H

#include <stdint.h>

/* Destination of console_report(). The report line alone takes it as a parameter: one form of the
 * line for the board's report lines of both destinations (fatal and idle direct, start report into
 * the buffer); the texts and hex values have one function per destination. */
/* Implements: LLR-CON-001, LLR-CON-008 */
typedef enum {
    CONSOLE_DEST_BUFFER,        /* the buffer, as console_put() */
    CONSOLE_DEST_DIRECT         /* sent at once, as console_direct_put() */
} console_dest_t;

/*
 * Put the NUL-terminated text s into the buffer, a CR before every LF. Never waits and does not
 * access the UART. What does not fit into the room free at the call is dropped and counted
 * (console_dropped()): always the end of the text, never a part of its middle. At most 1024
 * characters of s are taken; a longer text is cut there and counts one dropped byte (one character
 * more is read to see it).
 * Level: thread only. Time: one step per character.
 */
/* Implements: LLR-CON-001, LLR-CON-002 */
void console_put(const char *s);

/*
 * Put "0x" and the 8 lower-case hexadecimal digits of value, as one text of console_put().
 * Level: thread only.
 */
/* Implements: LLR-CON-001, LLR-CON-003 */
void console_puthex(uint32_t value);

/*
 * Send the NUL-terminated text s at once, in the form of console_put(): a CR before every LF, at
 * most 1024 characters (a longer text is cut there). Every byte by uart_putc(), so each waits a
 * bounded time for room in the UART transmit FIFO and is lost when it finds none (uart.h); while
 * the UART is off nothing is sent. Uses no object of the console: the buffer and its counts stay
 * as they are.
 * Preconditions: the caller has the UART alone (the other writers masked or not yet started), and
 * the clock condition of uart_putc() holds (timer_init() done, or the timer clock gate left on by
 * the loader).
 * Level: any, under these preconditions (stop and exit paths). Time: one bounded wait per byte.
 */
/* Implements: LLR-CON-001, LLR-CON-007 */
void console_direct_put(const char *s);

/*
 * Send "0x" and the 8 lower-case hexadecimal digits of value at once, as one text of
 * console_direct_put(). Preconditions and level: as console_direct_put().
 */
/* Implements: LLR-CON-001, LLR-CON-007 */
void console_direct_puthex(uint32_t value);

/*
 * The line "<prefix><code> detail=<detail>" and an LF, code as its 32-bit pattern and detail each
 * in the form of console_puthex(), to dest: CONSOLE_DEST_BUFFER as five texts of console_put()
 * (a drain may send a piece before the next is put), CONSOLE_DEST_DIRECT as five texts of
 * console_direct_put().
 * Preconditions and level: those of the destination's put.
 */
/* Implements: LLR-CON-001, LLR-CON-008 */
void console_report(console_dest_t dest, const char *prefix, int32_t code, uint32_t detail);

/*
 * Move the oldest bytes of the buffer into the UART transmit FIFO: as many as the FIFO takes, at
 * most the drain cap of the board. Never waits; bytes the FIFO does not take stay for the next
 * call. While the UART is off nothing is moved.
 * Level: the RX level, at every RX entry of the schedule; its longest time is part of R(0) of
 * board_rx_time_ns() (board.h).
 */
/* Implements: LLR-CON-001, LLR-CON-004 */
void console_drain(void);

/*
 * Send the whole buffer polled, oldest byte first; leaves it empty. Waits for room in the FIFO, a
 * bounded time per byte; a byte that finds no room within it is lost.
 * Level: thread, only where nothing waits for the End System and no drain can run (the safe idle
 * state, bench images): the RX level masked, or never raised.
 */
/* Implements: LLR-CON-001, LLR-CON-005 */
void console_flush(void);

/* Bytes in the buffer. Any level; while a drain is interrupted up to one drain cap too high. */
/* Implements: LLR-CON-001, LLR-CON-006 */
uint32_t console_pending(void);

/* Bytes dropped by console_put() since the reset; stays at 2^32 - 1. Any level. */
/* Implements: LLR-CON-001, LLR-CON-006 */
uint32_t console_dropped(void);

#endif /* BSP_CONSOLE_H */
