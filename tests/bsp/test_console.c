/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: console module of every board (bsp/common/console/console.c, LLR-CON-002 to 009,
 * 102; with the SABRE Lite values of LLR-CON-101). The source is included here, unchanged: only so
 * can a test set the free-running counts next to 2^32. The UART functions and the barrier are
 * faked: uart_write() takes at most fifo_room bytes and stores them in the line, uart_putc() stores
 * its byte; barrier_dmb() can run a drain, as the RX interrupt would just before a put is
 * published, and keeps the head it finds. A drain after each machine instruction of a put by
 * single_step (tests/core/fake/single_step.c, Linux x86-64).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "unity.h"
#include "barrier.h"
#include "uart.h"
#include "single_step.h"
#include "console.c"

#define T_SIZE          4096u       /* buffer, bytes (LLR-CON-101) */
#define T_CAP           32u         /* drain cap, bytes (LLR-CON-101) */
#define T_PUT_MAX       1024u       /* characters read of one text (LLR-CON-002) */
#define LINE_MAX        (3u * T_SIZE)
#define HEADS_MAX       8u          /* barriers whose head is kept */
#define STEP_POINTS_MAX 100000u     /* bound of the stepped points of one put */

static uint8_t line[LINE_MAX];      /* bytes that reached the UART */
static uint32_t line_n;
static uint32_t fifo_room;          /* bytes uart_write() takes until the test raises it */
static uint32_t write_calls;
static uint32_t putc_calls;
static uint32_t barriers;
static uint32_t pending_at_barrier;
static uint8_t staged[4];              /* the 4 bytes after the head at the last barrier */
static uint32_t head_at[HEADS_MAX];    /* con_head at barrier 1, 2, ... (before the publication) */
static bool drain_at_barrier;
static char text[T_PUT_MAX + 2u];

static void line_add(uint8_t byte)
{
    TEST_ASSERT_TRUE(line_n < LINE_MAX);
    line[line_n] = byte;
    line_n++;
}

uint32_t uart_write(const uint8_t *p, uint32_t n)
{
    uint32_t i = 0u;

    write_calls++;
    TEST_ASSERT_TRUE(n > 0u);
    TEST_ASSERT_TRUE(p >= con_buf);
    TEST_ASSERT_TRUE((uint32_t)(p - con_buf) + n <= T_SIZE);
    while ((i < n) && (fifo_room > 0u)) {
        line_add(p[i]);
        fifo_room--;
        i++;
    }
    return i;
}

void uart_putc(char c)
{
    putc_calls++;
    line_add((uint8_t)c);
}

void barrier_dmb(void)
{
    barriers++;
    pending_at_barrier = console_pending();
    for (uint32_t i = 0u; i < (uint32_t)sizeof(staged); i++) {
        staged[i] = con_buf[(con_head + i) % T_SIZE];
    }
    if (barriers <= HEADS_MAX) {
        head_at[barriers - 1u] = con_head;
    }
    if (drain_at_barrier) {
        console_drain();
    }
}

/* Empty buffer with both counts at start. */
static void reset_at(uint32_t start)
{
    con_head = start;
    con_tail = start;
    con_dropped = 0u;
    memset(con_buf, 0xA5, sizeof(con_buf));
    line_n = 0u;
    fifo_room = 0u;
    write_calls = 0u;
    putc_calls = 0u;
    barriers = 0u;
    pending_at_barrier = 0u;
    memset(head_at, 0, sizeof(head_at));
    drain_at_barrier = false;
}

void setUp(void)
{
    reset_at(0u);
}

void tearDown(void)
{
}

/* A text of n characters 'a', 'b', ... (n <= T_PUT_MAX + 1). */
static const char *letters(uint32_t n)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        text[i] = (char)('a' + (char)(i % 26u));
    }
    text[n] = '\0';
    return text;
}

static void assert_line(const char *want)
{
    TEST_ASSERT_EQUAL_UINT32((uint32_t)strlen(want), line_n);
    TEST_ASSERT_EQUAL_MEMORY(want, line, line_n);
}

/* Drains with a free FIFO until the buffer is empty; returns the number of drains. */
static uint32_t drain_all(void)
{
    uint32_t n = 0u;

    while ((console_pending() != 0u) && (n < T_SIZE)) {
        fifo_room = T_CAP;
        console_drain();
        n++;
    }
    return n;
}

/* Fills the buffer up to room free bytes. */
static void fill_but(uint32_t room)
{
    uint32_t left = T_SIZE - room;

    while (left > 0u) {
        const uint32_t n = (left < T_PUT_MAX) ? left : T_PUT_MAX;

        console_put(letters(n));
        left -= n;
    }
    TEST_ASSERT_EQUAL_UINT32(T_SIZE - room, console_pending());
    TEST_ASSERT_EQUAL_UINT32(0u, console_dropped());
}

/* LLR-CON-002, LLR-CON-102: order kept, CR before each LF, no UART call by a put, one barrier per
 * put, after its bytes are stored and before they become visible. */
static void test_put(void)
{
    console_put("a\nb");
    TEST_ASSERT_EQUAL_UINT32(0u, pending_at_barrier);
    TEST_ASSERT_EQUAL_UINT32(1u, barriers);
    TEST_ASSERT_EQUAL_MEMORY("a\r\nb", staged, sizeof(staged));
    TEST_ASSERT_EQUAL_UINT32(4u, console_pending());
    console_put("\n\n");
    TEST_ASSERT_EQUAL_UINT32(4u, pending_at_barrier);
    TEST_ASSERT_EQUAL_UINT32(2u, barriers);
    TEST_ASSERT_EQUAL_MEMORY("\r\n\r\n", staged, sizeof(staged));
    console_put("");
    TEST_ASSERT_EQUAL_UINT32(8u, console_pending());
    TEST_ASSERT_EQUAL_UINT32(0u, write_calls + putc_calls);
    (void)drain_all();
    assert_line("a\r\nb\r\n\r\n");
    TEST_ASSERT_EQUAL_UINT32(0u, console_dropped());
}

/* LLR-CON-002: 1024 characters of a text are read; a longer text is cut and counts one byte. */
static void test_put_length(void)
{
    console_put(letters(T_PUT_MAX));
    TEST_ASSERT_EQUAL_UINT32(T_PUT_MAX, console_pending());
    TEST_ASSERT_EQUAL_UINT32(0u, console_dropped());
    console_put(letters(T_PUT_MAX + 1u));
    TEST_ASSERT_EQUAL_UINT32(2u * T_PUT_MAX, console_pending());
    TEST_ASSERT_EQUAL_UINT32(1u, console_dropped());
}

/* LLR-CON-002, LLR-CON-006: the put that fills the buffer loses only its end, counted exactly (CR
 * and LF are two bytes, also when only the CR fits); a full buffer loses every byte of a put; after
 * a drain a put fits again. */
static void test_put_full(void)
{
    fill_but(3u);
    console_put("xy\nz");
    TEST_ASSERT_EQUAL_UINT32(T_SIZE, console_pending());
    TEST_ASSERT_EQUAL_UINT32(2u, console_dropped());
    console_put("1\n");
    TEST_ASSERT_EQUAL_UINT32(T_SIZE, console_pending());
    TEST_ASSERT_EQUAL_UINT32(5u, console_dropped());
    fifo_room = T_CAP;
    console_drain();
    console_put("ok");
    TEST_ASSERT_EQUAL_UINT32(T_SIZE - T_CAP + 2u, console_pending());
    TEST_ASSERT_EQUAL_UINT32(5u, console_dropped());
    (void)drain_all();
    TEST_ASSERT_EQUAL_UINT32(T_SIZE + 2u, line_n);
    TEST_ASSERT_EQUAL_MEMORY("xy\rok", &line[line_n - 5u], 5u);
}

/* LLR-CON-002: room that a drain frees during a put (at its barrier) is not used by that put: its
 * end is lost, never a middle part. */
static void test_put_drained_meanwhile(void)
{
    fill_but(1u);
    drain_at_barrier = true;
    fifo_room = T_CAP;
    console_put("xyz");
    drain_at_barrier = false;
    TEST_ASSERT_EQUAL_UINT32(T_SIZE - T_CAP, console_pending());
    TEST_ASSERT_EQUAL_UINT32(2u, console_dropped());
    (void)drain_all();
    TEST_ASSERT_EQUAL_UINT32(T_SIZE, line_n);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)'x', line[T_SIZE - 1u]);
}

/* What a drain of T_CAP bytes does to the state a put reads: the tail moves on (the hook of a step,
 * in the signal handler: no assertion). The mark tells the test that it ran, also when the step
 * came inside single_step_end(), after the put. */
static volatile bool step_drained;

static void step_drain(void)
{
    con_tail = con_tail + T_CAP;
    step_drained = true;
}

/* LLR-CON-002: a drain after any machine instruction of a put into a full buffer: the put stores
 * all of its text (the drain came before the put read the room) or none of it, every byte counted
 * as dropped; never a later byte after a dropped one. */
static void test_put_drained_steps(void)
{
    bool fired = true;
    bool saw_all = false;
    bool saw_none = false;
    uint32_t point;

    for (point = 1u; fired && (point < STEP_POINTS_MAX); point++) {
        reset_at(0u);
        fill_but(0u);
        step_drained = false;
        single_step_begin(point, step_drain);
        console_put("xyz");
        (void)single_step_end();
        fired = step_drained;
        if (console_dropped() == 0u) {
            TEST_ASSERT_TRUE(fired);
            TEST_ASSERT_EQUAL_UINT32(T_SIZE - T_CAP + 3u, console_pending());
            TEST_ASSERT_EQUAL_MEMORY("xyz", &con_buf[0], 3u);
            saw_all = true;
        } else {
            TEST_ASSERT_EQUAL_UINT32(3u, console_dropped());
            TEST_ASSERT_EQUAL_UINT32(fired ? (T_SIZE - T_CAP) : T_SIZE, console_pending());
            saw_none = true;
        }
    }
    TEST_ASSERT_FALSE(fired);               /* the whole put was covered */
    TEST_ASSERT_TRUE(saw_all);              /* points on both sides of the read of the room */
    TEST_ASSERT_TRUE(saw_none);
}

/* LLR-CON-003: "0x" and 8 lower-case digits, as one put. */
static void test_puthex(void)
{
    console_puthex(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, barriers);
    console_puthex(0x0123ABCDu);
    console_puthex(0xFFFFFFFFu);
    console_puthex(0x456789EFu);
    (void)drain_all();
    assert_line("0x000000000x0123abcd0xffffffff0x456789ef");
}

/* LLR-CON-004: at most the cap per call; only the bytes the FIFO took leave the buffer (none, some,
 * all); an empty buffer makes no UART call. */
static void test_drain(void)
{
    console_drain();
    TEST_ASSERT_EQUAL_UINT32(0u, write_calls);
    console_put(letters(40u));
    console_drain();
    TEST_ASSERT_EQUAL_UINT32(40u, console_pending());
    fifo_room = 5u;
    console_drain();
    TEST_ASSERT_EQUAL_UINT32(35u, console_pending());
    fifo_room = 1000u;
    console_drain();
    TEST_ASSERT_EQUAL_UINT32(35u - T_CAP, console_pending());
    console_drain();
    TEST_ASSERT_EQUAL_UINT32(0u, console_pending());
    assert_line(letters(40u));
    TEST_ASSERT_EQUAL_UINT32(0u, putc_calls);
}

/* LLR-CON-004, LLR-CON-101: a drain across the end of the buffer, for every split of the cap and
 * every number of bytes the FIFO takes; the same where the counts pass 2^32. */
static void test_drain_wrap(void)
{
    static const uint32_t ends[] = { T_SIZE, 0u };   /* 0: the counts pass 2^32 */
    uint32_t e;
    uint32_t before;
    uint32_t room;

    for (e = 0u; e < 2u; e++) {
        for (before = 0u; before <= T_CAP; before++) {
            for (room = 0u; room <= T_CAP; room++) {
                reset_at(ends[e] - before);
                console_put(letters(T_CAP + 1u));
                fifo_room = room;
                console_drain();
                TEST_ASSERT_EQUAL_UINT32(room, line_n);
                TEST_ASSERT_EQUAL_UINT32(T_CAP + 1u - room, console_pending());
                (void)drain_all();
                assert_line(letters(T_CAP + 1u));
                TEST_ASSERT_EQUAL_UINT32(0u, console_dropped());
            }
        }
    }
}

/* LLR-CON-002, LLR-CON-006: a full buffer where the counts pass 2^32. */
static void test_full_at_wrap(void)
{
    reset_at(0xFFFFFFF0u);
    fill_but(0u);
    console_put("x");
    TEST_ASSERT_EQUAL_UINT32(T_SIZE, console_pending());
    TEST_ASSERT_EQUAL_UINT32(1u, console_dropped());
    TEST_ASSERT_EQUAL_UINT32(T_SIZE / T_CAP, drain_all());
    TEST_ASSERT_EQUAL_UINT32(T_SIZE, line_n);
}

/* LLR-CON-005, LLR-CON-102: the flush sends every byte in order by uart_putc() only, also across
 * the end of the buffer, and leaves it empty; an empty buffer: no call. */
static void test_flush(void)
{
    console_flush();
    TEST_ASSERT_EQUAL_UINT32(0u, putc_calls);
    reset_at(T_SIZE - 3u);
    console_put("abc\ndef");
    console_flush();
    assert_line("abc\r\ndef");
    TEST_ASSERT_EQUAL_UINT32(8u, putc_calls);
    TEST_ASSERT_EQUAL_UINT32(0u, write_calls);
    TEST_ASSERT_EQUAL_UINT32(0u, console_pending());
    console_put("g");
    console_flush();
    assert_line("abc\r\ndefg");
}

/* LLR-CON-006: the count of dropped bytes stays at 2^32 - 1. */
static void test_dropped_saturates(void)
{
    fill_but(0u);
    con_dropped = 0xFFFFFFFDu;
    console_put("x");
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFEu, console_dropped());
    console_put("xyz");
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, console_dropped());
    console_put("x");
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, console_dropped());
}

/* State of the buffer and its counts, to show that the direct output leaves them alone. */
typedef struct {
    uint8_t buf[CONSOLE_BUF_BYTES];
    uint32_t head;
    uint32_t tail;
    uint32_t dropped;
    uint32_t barriers;
    uint32_t writes;
} snap_t;

static snap_t snap_buffer;

static void snap_take(snap_t *t)
{
    memcpy(t->buf, con_buf, sizeof(t->buf));
    t->head = con_head;
    t->tail = con_tail;
    t->dropped = con_dropped;
    t->barriers = barriers;
    t->writes = write_calls;
}

static void assert_buffer_untouched(const snap_t *t)
{
    TEST_ASSERT_EQUAL_MEMORY(t->buf, con_buf, sizeof(t->buf));
    TEST_ASSERT_EQUAL_HEX32(t->head, con_head);
    TEST_ASSERT_EQUAL_HEX32(t->tail, con_tail);
    TEST_ASSERT_EQUAL_HEX32(t->dropped, con_dropped);
    TEST_ASSERT_EQUAL_UINT32(t->barriers, barriers);
    TEST_ASSERT_EQUAL_UINT32(t->writes, write_calls);
}

/* Text waiting in a buffer that already dropped bytes, then the state taken. */
static void waiting_text(void)
{
    console_put("wait\n");
    con_dropped = 7u;
    snap_take(&snap_buffer);
}

/* LLR-CON-007: the direct output sends at once, in order, a CR before each LF, one uart_putc() per
 * byte, no drain write and no barrier, and leaves the buffer, its text waiting and its counts
 * alone. */
static void test_direct_put(void)
{
    waiting_text();
    console_direct_put("a\nb\n");
    assert_line("a\r\nb\r\n");
    TEST_ASSERT_EQUAL_UINT32(6u, putc_calls);
    console_direct_put("");
    TEST_ASSERT_EQUAL_UINT32(6u, putc_calls);
    assert_buffer_untouched(&snap_buffer);
    TEST_ASSERT_EQUAL_UINT32(6u, console_pending());
    TEST_ASSERT_EQUAL_UINT32(7u, console_dropped());
}

/* LLR-CON-007: 1024 characters of a text are sent, an LF among them as CR LF; a longer text is cut
 * there: 1024 bytes; nothing counted, the buffer untouched. */
static void test_direct_put_length(void)
{
    waiting_text();
    console_direct_put(letters(T_PUT_MAX));
    TEST_ASSERT_EQUAL_UINT32(T_PUT_MAX, putc_calls);
    assert_line(letters(T_PUT_MAX));
    line_n = 0u;
    console_direct_put(letters(T_PUT_MAX + 1u));
    TEST_ASSERT_EQUAL_UINT32(2u * T_PUT_MAX, putc_calls);
    assert_line(letters(T_PUT_MAX));
    line_n = 0u;
    (void)letters(T_PUT_MAX);
    text[T_PUT_MAX - 1u] = '\n';
    console_direct_put(text);
    TEST_ASSERT_EQUAL_UINT32(T_PUT_MAX + 1u, line_n);
    TEST_ASSERT_EQUAL_MEMORY("\r\n", &line[T_PUT_MAX - 1u], 2u);
    assert_buffer_untouched(&snap_buffer);
}

/* LLR-CON-007: "0x" and 8 lower-case digits, sent at once, 10 bytes each; buffer untouched. */
static void test_direct_puthex(void)
{
    waiting_text();
    console_direct_puthex(0u);
    console_direct_puthex(0x0123ABCDu);
    console_direct_puthex(0xFFFFFFFFu);
    console_direct_puthex(0x456789EFu);
    assert_line("0x000000000x0123abcd0xffffffff0x456789ef");
    TEST_ASSERT_EQUAL_UINT32(40u, putc_calls);
    assert_buffer_untouched(&snap_buffer);
}

/* LLR-CON-008: the report line on the buffer: five puts (five barriers), behind the text waiting;
 * each barrier finds the head at the end of the pieces before it (prefix 28 bytes with its CR, code
 * 10, " detail=" 8, detail 10, CR LF 2), so each piece is published alone; a drain at each barrier
 * sends the pieces published before it, so the last piece is still in the buffer at the end; the
 * whole line is the same. A negative code as its 32-bit pattern. */
static void test_report_buffer(void)
{
    static const uint32_t heads[6] = { 0u, 6u, 34u, 44u, 52u, 62u };

    console_put("wait\n");
    drain_at_barrier = true;
    fifo_room = 1000u;
    console_report(CONSOLE_DEST_BUFFER, "\n### softes664 report code=", (int32_t)0x1E1,
                   0x01000002u);
    drain_at_barrier = false;
    TEST_ASSERT_EQUAL_UINT32(6u, barriers);
    TEST_ASSERT_EQUAL_UINT32_ARRAY(heads, head_at, 6u);
    TEST_ASSERT_EQUAL_UINT32(0u, putc_calls);
    assert_line("wait\r\n\r\n### softes664 report code=0x000001e1 detail=0x01000002");
    TEST_ASSERT_EQUAL_UINT32(2u, console_pending());
    (void)drain_all();
    assert_line("wait\r\n\r\n### softes664 report code=0x000001e1 detail=0x01000002\r\n");
    line_n = 0u;
    console_report(CONSOLE_DEST_BUFFER, "c=", (int32_t)-2, 0u);
    TEST_ASSERT_EQUAL_UINT32(11u, barriers);
    (void)drain_all();
    assert_line("c=0xfffffffe detail=0x00000000\r\n");
    TEST_ASSERT_EQUAL_UINT32(0u, console_dropped());
}

/* LLR-CON-008: the report line sent at once: the same characters, no barrier, buffer untouched. */
static void test_report_direct(void)
{
    waiting_text();
    console_report(CONSOLE_DEST_DIRECT, "\n### fatal code=", INT32_MIN, 0xFFFFFFFFu);
    assert_line("\r\n### fatal code=0x80000000 detail=0xffffffff\r\n");
    TEST_ASSERT_EQUAL_UINT32(line_n, putc_calls);
    assert_buffer_untouched(&snap_buffer);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_put);
    RUN_TEST(test_put_length);
    RUN_TEST(test_put_full);
    RUN_TEST(test_put_drained_meanwhile);
    RUN_TEST(test_put_drained_steps);
    RUN_TEST(test_puthex);
    RUN_TEST(test_drain);
    RUN_TEST(test_drain_wrap);
    RUN_TEST(test_full_at_wrap);
    RUN_TEST(test_flush);
    RUN_TEST(test_dropped_saturates);
    RUN_TEST(test_direct_put);
    RUN_TEST(test_direct_put_length);
    RUN_TEST(test_direct_puthex);
    RUN_TEST(test_report_buffer);
    RUN_TEST(test_report_direct);
    return UNITY_END();
}
