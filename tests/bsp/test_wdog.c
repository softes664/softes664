/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: the watchdog module (bsp/imx6q-sabrelite/clock/wdog.c): wdog_init() with its two
 * records (LLR-BSP-160, LLR-BSP-164, LLR-BSP-165), start and service (LLR-BSP-162, LLR-BSP-163,
 * LLR-BSP-166), wdog_kept_write() and wdog_kept_read() on SRC_GPR4, SRC_GPR6 and SRC_GPR8
 * (LLR-BSP-226, LLR-BSP-227).
 *
 * wdog.c is compiled with the fake register file (tests/bsp/fake/regs.h, pre-included by the test
 * build: register model and access log, see fake_regs.c) and linked with the real wdog_calc.c.
 * Every test starts from a cleared register file and an empty log.
 */
/* The fake register file (regs.h of tests/bsp/fake/) comes by the -include of the test build, like
 * for wdog.c. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "unity.h"
#include "wdog.h"

/* SRC general purpose registers (i.MX6DQ RM 60.7.10, 60.7.12, 60.7.14: SRC base 0x020D8000,
 * SRC_GPR1 at offset 0x20, one word each), written out here independently of wdog.c. */
#define T_SRC_GPR4      0x020D802Cu
#define T_SRC_GPR6      0x020D8034u
#define T_SRC_GPR8      0x020D803Cu

/* WDOG registers (i.MX6DQ RM chapter 70: WDOG1 base 0x020BC000, WDOG2 base 0x020C0000) and the
 * address range of the SRC, likewise. */
#define T_WDOG1_WCR     0x020BC000u
#define T_WDOG1_WSR     0x020BC002u
#define T_WDOG1_WMCR    0x020BC008u
#define T_WDOG2_WCR     0x020C0000u
#define T_WDOG2_WSR     0x020C0002u
#define T_SRC_FIRST     0x020D8000u
#define T_SRC_LAST      0x020D8044u

void setUp(void)
{
    fake_regs_reset();
}

void tearDown(void)
{
}

/* Checks that log entry i is an access of kind at addr with value. */
static void assert_entry(uint32_t i, fake_ev_kind_t kind, uint32_t addr, uint32_t value)
{
    const fake_ev_t *e = fake_log_at(i);

    TEST_ASSERT_NOT_NULL(e);
    TEST_ASSERT_EQUAL_INT((int)kind, (int)e->kind);
    TEST_ASSERT_EQUAL_HEX32(addr, e->addr);
    TEST_ASSERT_EQUAL_HEX32(value, e->value);
}

/* LLR-BSP-160: both WCR read, then 0 to WDOG1_WMCR, nothing else: no access to the SRC. */
static void test_init_accesses(void)
{
    uint32_t i;

    wdog_init();

    for (i = 0u; i < fake_log_count(); i++) {
        const uint32_t addr = fake_log_at(i)->addr;

        TEST_ASSERT_FALSE_MESSAGE((addr >= T_SRC_FIRST) && (addr <= T_SRC_LAST), "SRC access");
    }
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    assert_entry(0u, FAKE_EV_READ16, T_WDOG1_WCR, 0u);
    assert_entry(1u, FAKE_EV_READ16, T_WDOG2_WCR, 0u);
    assert_entry(2u, FAKE_EV_WRITE16, T_WDOG1_WMCR, 0u);
}

/* LLR-BSP-160, LLR-BSP-164, LLR-BSP-165: WDE (bit 2) of each WCR recorded for its own watchdog. */
static void test_init_records(void)
{
    uint32_t i;

    for (i = 0u; i < 4u; i++) {
        const bool on1 = ((i & 1u) != 0u);
        const bool on2 = ((i & 2u) != 0u);

        fake_reg_set(T_WDOG1_WCR, on1 ? 0x0034u : 0x0030u);
        fake_reg_set(T_WDOG2_WCR, on2 ? 0x0034u : 0x0030u);
        wdog_init();
        TEST_ASSERT_EQUAL(on1, wdog_running_at_init());
        TEST_ASSERT_EQUAL(on2, wdog_tz_running_at_init());
    }
}

/* LLR-BSP-162: valid time-outs (both ends of the range and 2 s): one 16-bit write of 0x0034 with WT
 * in bits 15:8 to WDOG1_WCR, then 0x5555 and 0xAAAA to WDOG1_WSR, nothing else; WDOG_RC_OK. */
static void test_start_valid(void)
{
    static const uint32_t ms[] = { 500u, 2000u, 128000u };
    static const uint32_t wcr[] = { 0x0034u, 0x0334u, 0xFF34u };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(ms) / sizeof(ms[0])); i++) {
        fake_log_clear();
        TEST_ASSERT_EQUAL_INT32(WDOG_RC_OK, wdog_start(ms[i]));
        TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
        assert_entry(0u, FAKE_EV_WRITE16, T_WDOG1_WCR, wcr[i]);
        assert_entry(1u, FAKE_EV_WRITE16, T_WDOG1_WSR, 0x5555u);
        assert_entry(2u, FAKE_EV_WRITE16, T_WDOG1_WSR, 0xAAAAu);
    }
}

/* LLR-BSP-162: time-outs without a WT value (below, above, between two steps): WDOG_RC_BAD_TIMEOUT
 * and no register access. */
static void test_start_refused(void)
{
    static const uint32_t ms[] = { 0u, 499u, 501u, 128500u, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(ms) / sizeof(ms[0])); i++) {
        TEST_ASSERT_EQUAL_INT32(WDOG_RC_BAD_TIMEOUT, wdog_start(ms[i]));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
}

/* LLR-BSP-163, LLR-BSP-166: each service writes 0x5555 and then 0xAAAA to the WSR of its own
 * watchdog, nothing else. */
static void test_kick_sequences(void)
{
    wdog_kick();
    TEST_ASSERT_EQUAL_UINT32(2u, fake_log_count());
    assert_entry(0u, FAKE_EV_WRITE16, T_WDOG1_WSR, 0x5555u);
    assert_entry(1u, FAKE_EV_WRITE16, T_WDOG1_WSR, 0xAAAAu);

    fake_log_clear();
    wdog_tz_kick();
    TEST_ASSERT_EQUAL_UINT32(2u, fake_log_count());
    assert_entry(0u, FAKE_EV_WRITE16, T_WDOG2_WSR, 0x5555u);
    assert_entry(1u, FAKE_EV_WRITE16, T_WDOG2_WSR, 0xAAAAu);
}

/* LLR-BSP-226: the access log of one wdog_kept_write(): exactly three 32-bit writes, SRC_GPR4,
 * SRC_GPR6 and SRC_GPR8 with the three words, in that sequence (no read, no 16-bit access). */
static void test_kept_write_order(void)
{
    wdog_kept_write(0x11111111u, 0x22222222u, 0x33333333u);

    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    assert_entry(0u, FAKE_EV_WRITE, T_SRC_GPR4, 0x11111111u);
    assert_entry(1u, FAKE_EV_WRITE, T_SRC_GPR6, 0x22222222u);
    assert_entry(2u, FAKE_EV_WRITE, T_SRC_GPR8, 0x33333333u);
    TEST_ASSERT_EQUAL_HEX32(0x11111111u, fake_reg_get(T_SRC_GPR4));
    TEST_ASSERT_EQUAL_HEX32(0x22222222u, fake_reg_get(T_SRC_GPR6));
    TEST_ASSERT_EQUAL_HEX32(0x33333333u, fake_reg_get(T_SRC_GPR8));
}

/* LLR-BSP-226: values written unchanged, also 0 and 0xFFFFFFFF; a second call replaces all three
 * words (three more writes). */
static void test_kept_write_values(void)
{
    wdog_kept_write(0u, 0xFFFFFFFFu, 0xA5C35A3Cu);
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    assert_entry(0u, FAKE_EV_WRITE, T_SRC_GPR4, 0u);
    assert_entry(1u, FAKE_EV_WRITE, T_SRC_GPR6, 0xFFFFFFFFu);
    assert_entry(2u, FAKE_EV_WRITE, T_SRC_GPR8, 0xA5C35A3Cu);

    fake_log_clear();
    wdog_kept_write(0x80000001u, 7u, 0x00000000u);
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    assert_entry(0u, FAKE_EV_WRITE, T_SRC_GPR4, 0x80000001u);
    assert_entry(1u, FAKE_EV_WRITE, T_SRC_GPR6, 7u);
    assert_entry(2u, FAKE_EV_WRITE, T_SRC_GPR8, 0u);
}

/* LLR-BSP-227: index 0, 1, 2 read SRC_GPR4, SRC_GPR6, SRC_GPR8, one 32-bit read each, and return
 * the register value. */
static void test_kept_read_each_index(void)
{
    static const uint32_t addr[3] = { T_SRC_GPR4, T_SRC_GPR6, T_SRC_GPR8 };
    static const uint32_t value[3] = { 0xDEADBEEFu, 0x00000005u, 0x5A5A0001u };
    uint32_t i;

    for (i = 0u; i < 3u; i++) {
        fake_reg_set(addr[i], value[i]);
    }
    for (i = 0u; i < 3u; i++) {
        fake_log_clear();
        TEST_ASSERT_EQUAL_HEX32(value[i], wdog_kept_read(i));
        TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count());
        assert_entry(0u, FAKE_EV_READ, addr[i], value[i]);
    }
}

/* LLR-BSP-227: every other index (3, the next ones, 0xFFFFFFFF) returns 0 without register
 * access, also when the kept registers hold values. */
static void test_kept_read_other_index(void)
{
    static const uint32_t idx[] = { 3u, 4u, 8u, 0x80000000u, 0xFFFFFFFFu };
    uint32_t i;

    fake_reg_set(T_SRC_GPR4, 1u);
    fake_reg_set(T_SRC_GPR6, 2u);
    fake_reg_set(T_SRC_GPR8, 3u);
    for (i = 0u; i < (uint32_t)(sizeof(idx) / sizeof(idx[0])); i++) {
        TEST_ASSERT_EQUAL_HEX32(0u, wdog_kept_read(idx[i]));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
}

/* LLR-BSP-226, LLR-BSP-227: the words written are read back at their indexes. */
static void test_kept_round_trip(void)
{
    wdog_kept_write(0x12345678u, 0x9ABCDEF0u, 0x0F0F0F0Fu);
    TEST_ASSERT_EQUAL_HEX32(0x12345678u, wdog_kept_read(0u));
    TEST_ASSERT_EQUAL_HEX32(0x9ABCDEF0u, wdog_kept_read(1u));
    TEST_ASSERT_EQUAL_HEX32(0x0F0F0F0Fu, wdog_kept_read(2u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_accesses);
    RUN_TEST(test_init_records);
    RUN_TEST(test_start_valid);
    RUN_TEST(test_start_refused);
    RUN_TEST(test_kick_sequences);
    RUN_TEST(test_kept_write_order);
    RUN_TEST(test_kept_write_values);
    RUN_TEST(test_kept_read_each_index);
    RUN_TEST(test_kept_read_other_index);
    RUN_TEST(test_kept_round_trip);
    return UNITY_END();
}
