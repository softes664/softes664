/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: watchdog values (wdog_calc). */
#include <stdint.h>
#include "unity.h"
#include "wdog_calc.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* LLR-BSP-170: 0.5 s is WT 0x00, 128 s is WT 0xFF. */
static void test_wt_limits(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00u, wdog_calc_wt(WDOG_TIMEOUT_MIN_MS));
    TEST_ASSERT_EQUAL_HEX32(0xFFu, wdog_calc_wt(WDOG_TIMEOUT_MAX_MS));
}

/* LLR-BSP-170: every 0.5 s step gives WT = ms / 500 - 1. */
static void test_wt_steps(void)
{
    uint32_t ms;

    TEST_ASSERT_EQUAL_HEX32(0x01u, wdog_calc_wt(1000u));
    TEST_ASSERT_EQUAL_HEX32(0x03u, wdog_calc_wt(2000u));
    TEST_ASSERT_EQUAL_HEX32(0x7Fu, wdog_calc_wt(64000u));
    for (ms = WDOG_TIMEOUT_MIN_MS; ms <= WDOG_TIMEOUT_MAX_MS; ms += WDOG_TIMEOUT_STEP_MS) {
        TEST_ASSERT_EQUAL_UINT32((ms / 500u) - 1u, wdog_calc_wt(ms));
    }
}

/* LLR-BSP-170: below 0.5 s and above 128 s are invalid. */
static void test_wt_out_of_range(void)
{
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(0u));
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(128500u));
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(0xFFFFFE0Cu)); /* multiple of 500 */
}

/* LLR-BSP-170: a time-out between two steps is invalid. */
static void test_wt_not_multiple(void)
{
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(1u));
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(499u));
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(501u));
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(1250u));
    TEST_ASSERT_EQUAL_HEX32(WDOG_WT_INVALID, wdog_calc_wt(127999u));
}

/* LLR-BSP-172: WDE (bit 2) set gives enabled, alone or with other bits. */
static void test_enabled(void)
{
    TEST_ASSERT_TRUE(wdog_calc_enabled(0x0004u));
    TEST_ASSERT_TRUE(wdog_calc_enabled(0x0334u));  /* read on the board after wdog_start(2000) */
    TEST_ASSERT_TRUE(wdog_calc_enabled(0xFFFFu));
}

/* LLR-BSP-172: any value without bit 2 gives not enabled. */
static void test_not_enabled(void)
{
    TEST_ASSERT_FALSE(wdog_calc_enabled(0x0000u));
    TEST_ASSERT_FALSE(wdog_calc_enabled(0x0030u));  /* left by U-Boot, read on the board */
    TEST_ASSERT_FALSE(wdog_calc_enabled(0xFFFBu));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_wt_limits);
    RUN_TEST(test_wt_steps);
    RUN_TEST(test_wt_out_of_range);
    RUN_TEST(test_wt_not_multiple);
    RUN_TEST(test_enabled);
    RUN_TEST(test_not_enabled);
    return UNITY_END();
}
