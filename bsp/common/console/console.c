/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Console of every board (console.h), module console: a ring of CONSOLE_BUF_BYTES bytes in .bss,
 * put at the thread level, drained into the UART transmit FIFO by the RX level of the board
 * binding; the direct output sends the same text forms at once. One formatter for both
 * destinations: the destination is a parameter, no function pointer.
 * Services of the board, by header names every board provides: board_config.h (the two sizes),
 * uart.h (uart_write(), uart_putc()), barrier.h (barrier_dmb()).
 * Shared data: con_head and con_dropped are written by the put only, con_tail by the drain (by the
 * flush when no drain can run); the put writes only bytes of the ring outside con_tail .. con_head,
 * the drain reads only bytes inside. The counts run freely modulo 2^32. The direct output uses none
 * of them.
 */
#include <stdint.h>
#include "barrier.h"
#include "board_config.h"
#include "console.h"
#include "uart.h"

/* Implements: LLR-CON-009 */
#if (CONSOLE_BUF_BYTES < 1024u) || (CONSOLE_BUF_BYTES > 65536u) || \
    ((CONSOLE_BUF_BYTES & (CONSOLE_BUF_BYTES - 1u)) != 0u)
#error "CONSOLE_BUF_BYTES not a power of two from 1024 to 65536"
#endif
#if (CONSOLE_DRAIN_MAX_BYTES < 1u) || (CONSOLE_DRAIN_MAX_BYTES > 32u)
#error "CONSOLE_DRAIN_MAX_BYTES out of range 1..32"
#endif

#define BUF_MASK        (CONSOLE_BUF_BYTES - 1u)
#define PUT_CHARS_MAX   1024u       /* characters read of one text (loop bound) */
#define HEX_DIGITS      8u
#define HEX_CHARS       (HEX_DIGITS + 3u)   /* "0x", digits, NUL */

/* One output of a text: the destination and, for the buffer, the next position, the end of the
 * room free at the start and the bytes dropped so far. */
typedef struct {
    console_dest_t dest;
    uint32_t pos;
    uint32_t end;
    uint32_t dropped;
} con_out_t;

static uint8_t con_buf[CONSOLE_BUF_BYTES];
static volatile uint32_t con_head;      /* bytes ever put */
static volatile uint32_t con_tail;      /* bytes ever taken out */
static volatile uint32_t con_dropped;   /* bytes dropped, saturating */

/* Start of an output: for the buffer the free room is read once, so after the first dropped byte
 * every later one of the text is dropped too. The direct output reads no count. */
/* Implements: LLR-CON-002, LLR-CON-007, LLR-CON-008 */
static con_out_t con_open(console_dest_t dest)
{
    con_out_t out = { dest, 0u, 0u, 0u };

    if (dest == CONSOLE_DEST_BUFFER) {
        out.end = con_tail + CONSOLE_BUF_BYTES;
        out.pos = con_head;
    }
    return out;
}

/* One byte: sent at once by uart_putc(), or stored into the ring when it fits, else counted. */
/* Implements: LLR-CON-002, LLR-CON-007, LLR-CON-008 */
static void con_byte(con_out_t *out, char byte)
{
    if (out->dest == CONSOLE_DEST_DIRECT) {
        uart_putc(byte);
    } else if (out->pos != out->end) {
        con_buf[out->pos & BUF_MASK] = (uint8_t)byte;
        out->pos += 1u;
    } else {
        out->dropped += 1u;
    }
}

/* The text form of every output: a CR before every LF, at most PUT_CHARS_MAX characters of s; a
 * longer text is cut there and counts one dropped byte (one character more is read to see it). */
/* Implements: LLR-CON-002, LLR-CON-007, LLR-CON-008 */
static void con_text(con_out_t *out, const char *s)
{
    uint32_t i = 0u;

    while ((i < PUT_CHARS_MAX) && (s[i] != '\0')) {
        if (s[i] == '\n') {
            con_byte(out, '\r');
        }
        con_byte(out, s[i]);
        i++;
    }
    if (s[i] != '\0') {
        out->dropped += 1u;             /* longer text: cut */
    }
}

/* End of an output into the buffer: the barrier keeps the stores of the bytes before the store of
 * the head, which publishes them; then the count of the dropped bytes. */
/* Implements: LLR-CON-002, LLR-CON-006, LLR-CON-008, LLR-CON-102 */
static void con_close(const con_out_t *out)
{
    if (out->dest == CONSOLE_DEST_BUFFER) {
        const uint32_t before = con_dropped;

        barrier_dmb();
        con_head = out->pos;
        con_dropped = (out->dropped > (UINT32_MAX - before)) ? UINT32_MAX
                                                             : (before + out->dropped);
    }
}

/* One text to dest: one read of the free room and one publication of the head for the buffer. */
/* Implements: LLR-CON-002, LLR-CON-007, LLR-CON-008 */
static void con_put_text(console_dest_t dest, const char *s)
{
    con_out_t out = con_open(dest);

    con_text(&out, s);
    con_close(&out);
}

/* "0x" and the 8 lower-case hexadecimal digits of value, most significant first, as one text. */
/* Implements: LLR-CON-003, LLR-CON-007, LLR-CON-008 */
static void con_put_hex(console_dest_t dest, uint32_t value)
{
    static const char digits[] = "0123456789abcdef";
    char text[HEX_CHARS];
    uint32_t shift = 4u * HEX_DIGITS;
    uint32_t i = 2u;

    text[0] = '0';
    text[1] = 'x';
    while (shift > 0u) {
        shift -= 4u;
        text[i] = digits[(value >> shift) & 0xFu];
        i++;
    }
    text[i] = '\0';
    con_put_text(dest, text);
}

/* Implements: LLR-CON-002 */
void console_put(const char *s)
{
    con_put_text(CONSOLE_DEST_BUFFER, s);
}

/* Implements: LLR-CON-003 */
void console_puthex(uint32_t value)
{
    con_put_hex(CONSOLE_DEST_BUFFER, value);
}

/* Implements: LLR-CON-007 */
void console_direct_put(const char *s)
{
    con_put_text(CONSOLE_DEST_DIRECT, s);
}

/* Implements: LLR-CON-007 */
void console_direct_puthex(uint32_t value)
{
    con_put_hex(CONSOLE_DEST_DIRECT, value);
}

/* Five texts, so five publications into the buffer: a drain may send a piece before the next. */
/* Implements: LLR-CON-008 */
void console_report(console_dest_t dest, const char *prefix, int32_t code, uint32_t detail)
{
    con_put_text(dest, prefix);
    con_put_hex(dest, (uint32_t)code);
    con_put_text(dest, " detail=");
    con_put_hex(dest, detail);
    con_put_text(dest, "\n");
}

/* Two writes at most: up to the end of the ring, then from its start. con_tail moves only after the
 * bytes are in the FIFO, so a put never writes over a byte not yet sent. */
/* Implements: LLR-CON-004, LLR-CON-102 */
void console_drain(void)
{
    const uint32_t tail = con_tail;
    const uint32_t first = tail & BUF_MASK;
    const uint32_t to_end = CONSOLE_BUF_BYTES - first;
    uint32_t n = con_head - tail;

    if (n > CONSOLE_DRAIN_MAX_BYTES) {
        n = CONSOLE_DRAIN_MAX_BYTES;
    }
    if (n > 0u) {
        uint32_t sent = uart_write(&con_buf[first], (n < to_end) ? n : to_end);

        if ((sent == to_end) && (n > to_end)) {
            sent += uart_write(&con_buf[0], n - to_end);
        }
        con_tail = tail + sent;
    }
}

/* At most CONSOLE_BUF_BYTES bytes: no put runs meanwhile (same level). */
/* Implements: LLR-CON-005, LLR-CON-102 */
void console_flush(void)
{
    const uint32_t head = con_head;
    uint32_t pos = con_tail;

    while (pos != head) {
        uart_putc((char)con_buf[pos & BUF_MASK]);
        pos++;
        con_tail = pos;
    }
}

/* Implements: LLR-CON-006 */
uint32_t console_pending(void)
{
    const uint32_t tail = con_tail;     /* read first: a drain in between cannot give a negative */

    return con_head - tail;
}

/* Implements: LLR-CON-006 */
uint32_t console_dropped(void)
{
    return con_dropped;
}
