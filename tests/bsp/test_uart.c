/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: console driver (bsp/imx6q-sabrelite/console/uart.c): uart_write(), uart_putc()
 * (LLR-BSP-240, LLR-BSP-075), uart_flush() (LLR-BSP-078), uart_init() (LLR-BSP-070 to 074, 079).
 * uart.c is compiled with the fake register file (tests/bsp/fake/regs.h, pre-included by the test
 * build: register model and access log, see fake_regs.c) and linked with the real uart_calc.c. The
 * bounded wait timer_wait_reg() is faked: only where a test allows it, it records its arguments,
 * adds a FAKE_EV_CALL entry (register, time-out) to the log and reads the register up to WAIT_READS
 * times, as the real wait does until its bound; elsewhere it fails the test. So does
 * timer_delay_us(), which adds a FAKE_EV_CALL entry (T_CALL_DELAY_US, time) where a test allows it.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "unity.h"
#include "timer.h"
#include "uart.h"
#include "uart_calc.h"

/* UART2 registers (i.MX6DQ RM UART chapter, base 0x021E8000), written out here independently of
 * uart.c. */
#define T_UTXD          0x021E8040u
#define T_UCR1          0x021E8080u
#define T_UCR2          0x021E8084u
#define T_UTS           0x021E80B4u
#define T_UARTEN        0x00000001u
#define T_TXEN          0x00000004u
#define T_TXFULL        0x00000010u
#define T_UCR3          0x021E8088u
#define T_UCR4          0x021E808Cu
#define T_UFCR          0x021E8090u
#define T_USR2          0x021E8098u
#define T_UBIR          0x021E80A4u
#define T_UBMR          0x021E80A8u
#define T_ONEMS         0x021E80B0u
#define T_UART2_FIRST   0x021E8000u
#define T_UART2_LAST    0x021E80FFu
#define T_TXDC          0x00000008u     /* USR2: transmission complete */
#define T_SOFTRST       0x00000001u     /* UTS: soft reset active */
/* UCR2 STPB (6), PREN (8), WS (5), IRTS (14), RXEN (1), TXEN (2); 8N1, RTS ignored, both on. */
#define T_UCR2_FORMAT   0x00004166u
#define T_UCR2_8N1_ON   0x00004026u

/* Clock gates and pins of UART2 (i.MX6DQ RM CCM and IOMUXC chapters). */
#define T_CCGR5         0x020C407Cu
#define T_CCGR5_UART    0x0F000000u     /* CG12, CG13 */
#define T_MUX_D26       0x020E00BCu
#define T_MUX_D27       0x020E00C0u
#define T_PAD_D26       0x020E03D0u
#define T_PAD_D27       0x020E03D4u
#define T_RX_SEL        0x020E0928u

#define T_MODULE_HZ     80000000u       /* UART module clock of the board */
#define FLUSH_WAIT_US   6000u           /* bound of the wait of uart_flush() */
#define RESET_WAIT_US   1000u           /* bound of the soft-reset wait of uart_init() */
#define IDLE_US         1000u           /* idle time after the enable */

#define ON_READS        2u      /* UCR1 and UCR2, read before the first UTS read */
#define PUTC_WAIT_US    200u    /* bound of the wait for room of uart_putc() (LLR-BSP-075) */
#define WAITS_MAX       5u      /* waits recorded since setUp(): one per byte of bytes[] */
#define WAIT_READS      3u      /* register reads of the fake wait before its time-out */
#define T_CALL_DELAY_US 1u      /* addr of the log entry of timer_delay_us(); no register address */

static const uint8_t bytes[] = { 0x00u, 0x41u, 0x0Du, 0x0Au, 0xFFu };
#define BYTES_N         ((uint32_t)sizeof(bytes))

static bool wait_allowed;
static bool delay_allowed;
static uint32_t wait_calls;
static struct { uint32_t addr; uint32_t mask; uint32_t value; uint32_t us; } waits[WAITS_MAX];

int32_t timer_wait_reg(uint32_t addr, uint32_t mask, uint32_t value, uint32_t timeout_us)
{
    int32_t rc = TIMER_RC_TIMEOUT;
    uint32_t i;

    if (!wait_allowed) {
        TEST_FAIL_MESSAGE("a UART call waits");
    }
    TEST_ASSERT_TRUE(wait_calls < WAITS_MAX);
    waits[wait_calls].addr = addr;
    waits[wait_calls].mask = mask;
    waits[wait_calls].value = value;
    waits[wait_calls].us = timeout_us;
    wait_calls++;
    fake_log_add(FAKE_EV_CALL, addr, timeout_us);
    for (i = 0u; (i < WAIT_READS) && (rc != TIMER_RC_OK); i++) {
        if ((reg_read(addr) & mask) == value) {
            rc = TIMER_RC_OK;
        }
    }
    return rc;
}

void timer_delay_us(uint32_t us)
{
    if (!delay_allowed) {
        TEST_FAIL_MESSAGE("a UART call waits");
    }
    fake_log_add(FAKE_EV_CALL, T_CALL_DELAY_US, us);
}

static void console_set(uint32_t ucr1, uint32_t ucr2)
{
    fake_regs_reset();
    fake_reg_set(T_UCR1, ucr1);
    fake_reg_set(T_UCR2, ucr2);
}

void setUp(void)
{
    console_set(T_UARTEN, T_TXEN);
    wait_allowed = false;
    delay_allowed = false;
    wait_calls = 0u;
}

void tearDown(void)
{
}

/* Checks that exactly the first n bytes were written to UTXD, in order, and no other register. */
static void assert_written(uint32_t n)
{
    uint32_t i;
    uint32_t k = 0u;

    for (i = 0u; i < fake_log_count(); i++) {
        const fake_ev_t *e = fake_log_at(i);

        if (e->kind == FAKE_EV_WRITE) {
            TEST_ASSERT_EQUAL_HEX32(T_UTXD, e->addr);
            TEST_ASSERT_TRUE(k < n);
            TEST_ASSERT_EQUAL_HEX32(bytes[k], e->value);
            k++;
        } else if (e->kind != FAKE_EV_CALL) {       /* the call entry of the fake wait */
            TEST_ASSERT_EQUAL_INT(FAKE_EV_READ, e->kind);
        } else {
            /* no register access */
        }
    }
    TEST_ASSERT_EQUAL_UINT32(n, k);
}

/* Room for every byte: all written, one UTS read before each, no read after the last. */
static void test_write_all(void)
{
    TEST_ASSERT_EQUAL_UINT32(BYTES_N, uart_write(bytes, BYTES_N));
    assert_written(BYTES_N);
    TEST_ASSERT_EQUAL_UINT32(BYTES_N, fake_log_count_of(FAKE_EV_READ, T_UTS));
    TEST_ASSERT_EQUAL_UINT32(ON_READS + (2u * BYTES_N), fake_log_count());
}

/* FIFO full after k bytes (0: at once): k written and returned, one UTS read more, no wait. */
static void test_write_full_after(void)
{
    uint32_t k;

    for (k = 0u; k < BYTES_N; k++) {
        setUp();
        if (k == 0u) {
            fake_reg_set(T_UTS, T_TXFULL);
        } else {
            fake_reg_set_later(ON_READS + (2u * k), T_UTS, T_TXFULL);
        }
        TEST_ASSERT_EQUAL_UINT32(k, uart_write(bytes, BYTES_N));
        assert_written(k);
        TEST_ASSERT_EQUAL_UINT32(k + 1u, fake_log_count_of(FAKE_EV_READ, T_UTS));
    }
}

/* Console off (UARTEN, TXEN or both clear, every other bit set): nothing written, 0. */
static void test_write_console_off(void)
{
    static const uint32_t ucr[][2] = {
        { ~T_UARTEN, 0xFFFFFFFFu }, { 0xFFFFFFFFu, ~T_TXEN }, { ~T_UARTEN, ~T_TXEN }, { 0u, 0u }
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(ucr) / sizeof(ucr[0])); i++) {
        console_set(ucr[i][0], ucr[i][1]);
        TEST_ASSERT_EQUAL_UINT32(0u, uart_write(bytes, BYTES_N));
        assert_written(0u);
    }
}

/* n 0: nothing written, 0. */
static void test_write_none(void)
{
    TEST_ASSERT_EQUAL_UINT32(0u, uart_write(bytes, 0u));
    assert_written(0u);
}

/* Wait number i since setUp(): at most us microseconds until the mask bits of addr read value. */
static void check_wait(uint32_t i, uint32_t addr, uint32_t mask, uint32_t value, uint32_t us)
{
    TEST_ASSERT_TRUE(i < wait_calls);
    TEST_ASSERT_EQUAL_HEX32(addr, waits[i].addr);
    TEST_ASSERT_EQUAL_HEX32(mask, waits[i].mask);
    TEST_ASSERT_EQUAL_HEX32(value, waits[i].value);
    TEST_ASSERT_EQUAL_UINT32(us, waits[i].us);
}

/* LLR-BSP-075: room in the FIFO: per byte one wait of at most 200 us on UTS TXFULL clear, then
 * the byte written to UTXD once, in order. */
static void test_putc_room(void)
{
    uint32_t i;

    wait_allowed = true;
    for (i = 0u; i < BYTES_N; i++) {
        uart_putc((char)bytes[i]);
        TEST_ASSERT_EQUAL_UINT32(i + 1u, wait_calls);
        check_wait(i, T_UTS, T_TXFULL, 0u, PUTC_WAIT_US);
    }
    assert_written(BYTES_N);
}

/* LLR-BSP-075: TXFULL held at 1 by the fake register: the wait ends on its bound (200 us) and the
 * byte is dropped: no UTXD write, no other register written. */
static void test_putc_full(void)
{
    wait_allowed = true;
    fake_reg_set(T_UTS, T_TXFULL);
    uart_putc((char)0x41);
    TEST_ASSERT_EQUAL_UINT32(1u, wait_calls);
    TEST_ASSERT_EQUAL_UINT32(PUTC_WAIT_US, waits[0].us);
    TEST_ASSERT_EQUAL_UINT32(WAIT_READS, fake_log_count_of(FAKE_EV_READ, T_UTS));
    assert_written(0u);
}

/* LLR-BSP-075: console off (UARTEN, TXEN or both clear): no wait, nothing written. */
static void test_putc_console_off(void)
{
    static const uint32_t ucr[][2] = {
        { ~T_UARTEN, 0xFFFFFFFFu }, { 0xFFFFFFFFu, ~T_TXEN }, { 0u, 0u }
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(ucr) / sizeof(ucr[0])); i++) {
        console_set(ucr[i][0], ucr[i][1]);
        uart_putc((char)0x41);
        assert_written(0u);
    }
}

/* Index of the first log entry of kind at addr from entry `from` on; fails the test without one. */
static uint32_t find_ev(fake_ev_kind_t kind, uint32_t addr, uint32_t from)
{
    uint32_t i = from;

    while ((i < fake_log_count()) &&
           ((fake_log_at(i)->kind != kind) || (fake_log_at(i)->addr != addr))) {
        i++;
    }
    TEST_ASSERT_TRUE_MESSAGE(i < fake_log_count(), "log entry missing");
    return i;
}

/* Number of writes to UART2 registers from log entry `from` up to the one before `to`. */
static uint32_t uart2_writes(uint32_t from, uint32_t to)
{
    uint32_t n = 0u;
    uint32_t k;

    for (k = from; k < to; k++) {
        const fake_ev_t *e = fake_log_at(k);

        if ((e->kind == FAKE_EV_WRITE) && (e->addr >= T_UART2_FIRST) && (e->addr <= T_UART2_LAST)) {
            n++;
        }
    }
    return n;
}

/* LLR-BSP-078: console on: one wait of at most 6000 us for TXDC set, with TXDC set and with TXDC
 * held clear (the call returns after the bound); no register written. */
static void test_flush_on(void)
{
    static const uint32_t usr2[] = { T_TXDC, 0u };
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        setUp();
        wait_allowed = true;
        fake_reg_set(T_USR2, usr2[i]);
        uart_flush();
        TEST_ASSERT_EQUAL_UINT32(1u, wait_calls);
        check_wait(0u, T_USR2, T_TXDC, T_TXDC, FLUSH_WAIT_US);
        assert_written(0u);
    }
}

/* LLR-BSP-078: UARTEN or TXEN clear: no wait (the fake wait would fail the test). */
static void test_flush_off(void)
{
    console_set(0xFFFFFFFFu & ~T_UARTEN, 0xFFFFFFFFu);
    uart_flush();
    console_set(0xFFFFFFFFu, 0xFFFFFFFFu & ~T_TXEN);
    uart_flush();
    TEST_ASSERT_EQUAL_UINT32(0u, wait_calls);
}

/* The UART2 writes before log entry `to`: UCR1 and UCR2 with 0, no other. */
static void check_uart_off(uint32_t to)
{
    const uint32_t ucr1 = find_ev(FAKE_EV_WRITE, T_UCR1, 0u);
    const uint32_t ucr2 = find_ev(FAKE_EV_WRITE, T_UCR2, 0u);

    TEST_ASSERT_TRUE((ucr1 < to) && (ucr2 < to));
    TEST_ASSERT_EQUAL_HEX32(0u, fake_log_at(ucr1)->value);
    TEST_ASSERT_EQUAL_HEX32(0u, fake_log_at(ucr2)->value);
    TEST_ASSERT_EQUAL_UINT32(2u, uart2_writes(0u, to));
}

/* LLR-BSP-071, LLR-BSP-072, LLR-BSP-073, LLR-BSP-074, LLR-BSP-079: UART off at entry, 80 MHz: gates
 * and pins, UCR1 and UCR2 written 0 and no other UART2 register, one wait of at most 1000 us for
 * SOFTRST clear, only then the format and the baud rate values, UARTEN as the last UART2 write and
 * 1000 us of idle time after it; UART_RC_OK. */
static void test_init_ok(void)
{
    uint32_t reset;
    uint32_t on;

    console_set(0u, 0u);
    wait_allowed = true;
    delay_allowed = true;
    TEST_ASSERT_EQUAL_INT32(UART_RC_OK, uart_init(T_MODULE_HZ));

    TEST_ASSERT_BITS(T_CCGR5_UART, T_CCGR5_UART, fake_reg_get(T_CCGR5));
    TEST_ASSERT_EQUAL_HEX32(4u, fake_reg_get(T_MUX_D26));
    TEST_ASSERT_EQUAL_HEX32(4u, fake_reg_get(T_MUX_D27));
    TEST_ASSERT_EQUAL_HEX32(0x0001B0B1u, fake_reg_get(T_PAD_D26));
    TEST_ASSERT_EQUAL_HEX32(0x0001B0B1u, fake_reg_get(T_PAD_D27));
    TEST_ASSERT_EQUAL_HEX32(1u, fake_reg_get(T_RX_SEL));

    reset = find_ev(FAKE_EV_CALL, T_UTS, 0u);
    check_uart_off(reset);
    TEST_ASSERT_EQUAL_UINT32(1u, wait_calls);
    check_wait(0u, T_UTS, T_SOFTRST, 0u, RESET_WAIT_US);

    TEST_ASSERT_BITS(T_UCR2_FORMAT, T_UCR2_8N1_ON, fake_reg_get(T_UCR2));
    TEST_ASSERT_EQUAL_HEX32(0x0704u, fake_reg_get(T_UCR3));
    TEST_ASSERT_EQUAL_HEX32(0x8000u, fake_reg_get(T_UCR4));
    TEST_ASSERT_EQUAL_HEX32(0x0A01u, fake_reg_get(T_UFCR));     /* TXTL 2, RFDIV /2, RXTL 1 */
    TEST_ASSERT_EQUAL_UINT32(15u, fake_reg_get(T_UBIR));
    TEST_ASSERT_EQUAL_UINT32(346u, fake_reg_get(T_UBMR));       /* 115200 baud from 40 MHz */
    TEST_ASSERT_EQUAL_UINT32(40000u, fake_reg_get(T_ONEMS));    /* 40 MHz / 1000 */

    on = find_ev(FAKE_EV_WRITE, T_UCR1, reset);
    TEST_ASSERT_BITS(T_UARTEN, T_UARTEN, fake_log_at(on)->value);
    TEST_ASSERT_EQUAL_UINT32(0u, uart2_writes(on + 1u, fake_log_count()));
    TEST_ASSERT_TRUE(fake_log_at(find_ev(FAKE_EV_CALL, T_CALL_DELAY_US, on))->value >= IDLE_US);
}

/* LLR-BSP-070: UART on at entry: the wait of uart_flush() (6000 us for TXDC set) comes first, only
 * reads of UCR1 and UCR2 (is the UART on) before it, so ahead of the clock gate, the pins and the
 * UART; also when TXDC stays clear; the set-up with its reset wait then goes on. */
static void test_init_drains_loader(void)
{
    uint32_t drain;
    uint32_t i;

    wait_allowed = true;
    delay_allowed = true;
    TEST_ASSERT_EQUAL_INT32(UART_RC_OK, uart_init(T_MODULE_HZ));
    drain = find_ev(FAKE_EV_CALL, T_USR2, 0u);
    for (i = 0u; i < drain; i++) {
        const fake_ev_t *e = fake_log_at(i);

        TEST_ASSERT_EQUAL_INT(FAKE_EV_READ, e->kind);
        TEST_ASSERT_TRUE((e->addr == T_UCR1) || (e->addr == T_UCR2));
    }
    TEST_ASSERT_EQUAL_UINT32(2u, wait_calls);
    check_wait(0u, T_USR2, T_TXDC, T_TXDC, FLUSH_WAIT_US);
    check_wait(1u, T_UTS, T_SOFTRST, 0u, RESET_WAIT_US);
}

/* LLR-BSP-079, LLR-BSP-072: module clock 1 Hz below the lower bound, and SOFTRST held at 1 through
 * the one wait of at most 1000 us: the status code, and no UART2 write after UCR1 and UCR2 were
 * written 0. */
static void test_init_refused(void)
{
    console_set(0u, 0u);
    TEST_ASSERT_EQUAL_INT32(UART_RC_BAD_CLOCK, uart_init(UART_CALC_MODULE_HZ_MIN - 1u));
    check_uart_off(fake_log_count());

    console_set(0u, 0u);
    wait_allowed = true;
    fake_reg_set(T_UTS, T_SOFTRST);
    TEST_ASSERT_EQUAL_INT32(UART_RC_RESET_TIMEOUT, uart_init(T_MODULE_HZ));
    TEST_ASSERT_EQUAL_UINT32(1u, wait_calls);
    check_wait(0u, T_UTS, T_SOFTRST, 0u, RESET_WAIT_US);
    check_uart_off(fake_log_count());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_write_all);
    RUN_TEST(test_write_full_after);
    RUN_TEST(test_write_console_off);
    RUN_TEST(test_write_none);
    RUN_TEST(test_putc_room);
    RUN_TEST(test_putc_full);
    RUN_TEST(test_putc_console_off);
    RUN_TEST(test_flush_on);
    RUN_TEST(test_flush_off);
    RUN_TEST(test_init_ok);
    RUN_TEST(test_init_drains_loader);
    RUN_TEST(test_init_refused);
    return UNITY_END();
}
