/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: console baud divisor from the UART module clock (uart_calc). */
#include <stdbool.h>
#include <stdint.h>
#include "unity.h"
#include "uart_calc.h"

#define UNTOUCHED 0xA5A5A5A5u   /* value of the result object that a refusal must keep */

void setUp(void)
{
}

void tearDown(void)
{
}

/* LLR-BSP-180: 80 MHz module clock of this board: 40 MHz reference, UBMR 346. */
static void test_ubmr_board_clock(void)
{
    uint32_t ubmr = UNTOUCHED;

    TEST_ASSERT_TRUE(uart_calc_ubmr(80000000u, &ubmr));
    TEST_ASSERT_EQUAL_UINT32(346u, ubmr);
}

/* LLR-BSP-180: at the lower bound 5644800 Hz the rounded divisor is 25, UBMR 24 (>= UBIR 15). */
static void test_ubmr_at_bound(void)
{
    uint32_t ubmr = UNTOUCHED;

    TEST_ASSERT_EQUAL_UINT32(5644800u, UART_CALC_MODULE_HZ_MIN);
    TEST_ASSERT_TRUE(uart_calc_ubmr(UART_CALC_MODULE_HZ_MIN, &ubmr));
    TEST_ASSERT_EQUAL_UINT32(24u, ubmr);
}

/* LLR-BSP-180: one below the bound and 0 are refused, the result object is not written. */
static void test_below_bound_refused(void)
{
    uint32_t ubmr = UNTOUCHED;

    TEST_ASSERT_FALSE(uart_calc_ubmr(UART_CALC_MODULE_HZ_MIN - 1u, &ubmr));
    TEST_ASSERT_EQUAL_UINT32(UNTOUCHED, ubmr);
    TEST_ASSERT_FALSE(uart_calc_ubmr(0u, &ubmr));
    TEST_ASSERT_EQUAL_UINT32(UNTOUCHED, ubmr);
}

/* LLR-BSP-180: below 115200 Hz the formula would wrap to UBMR 0xFFFFFFFF; such a clock is refused,
 * no 0xFFFFFFFF is written. */
static void test_wrap_region_refused(void)
{
    uint32_t ubmr = UNTOUCHED;

    TEST_ASSERT_FALSE(uart_calc_ubmr(115199u, &ubmr));
    TEST_ASSERT_EQUAL_UINT32(UNTOUCHED, ubmr);
}

/* LLR-BSP-180: the largest module clock gives ((0x7FFFFFFF + 57600) / 115200) - 1 = 18640, no
 * overflow of the sum. */
static void test_ubmr_top(void)
{
    uint32_t ubmr = UNTOUCHED;

    TEST_ASSERT_TRUE(uart_calc_ubmr(UINT32_MAX, &ubmr));
    TEST_ASSERT_EQUAL_UINT32(18640u, ubmr);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ubmr_board_clock);
    RUN_TEST(test_ubmr_at_bound);
    RUN_TEST(test_below_bound_refused);
    RUN_TEST(test_wrap_region_refused);
    RUN_TEST(test_ubmr_top);
    return UNITY_END();
}
