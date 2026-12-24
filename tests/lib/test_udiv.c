/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: unsigned 32-bit division of the shared library (udiv). Expected values from the
 * C operators / and % of the host compiler; in addition the edge-case vectors of LLVM compiler-rt
 * (udiv_vectors_compiler_rt.h, Apache-2.0 WITH LLVM-exception), checked against their expected
 * quotient and against the host operators. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "unity.h"
#include "udiv.h"
#include "udiv_vectors_compiler_rt.h"

#define PRESET 0xA5A5A5A5u   /* output value before a call that must not write it */

void setUp(void)
{
}

void tearDown(void)
{
}

/* Calls udiv_u32(n, d) with d != 0 and checks quotient, remainder and status against the host
 * operators. */
static void check_div(uint32_t n, uint32_t d)
{
    uint32_t q = PRESET;
    uint32_t r = PRESET;

    TEST_ASSERT_EQUAL_INT32(UDIV_RC_OK, udiv_u32(n, d, &q, &r));
    TEST_ASSERT_EQUAL_HEX32(n / d, q);
    TEST_ASSERT_EQUAL_HEX32(n % d, r);
}

/* LLR-LIB-001: OK is 0; the two refusal codes are negative and distinct. */
static void test_status_codes(void)
{
    TEST_ASSERT_EQUAL_INT32(0, UDIV_RC_OK);
    TEST_ASSERT_TRUE(UDIV_RC_DIV_ZERO < 0);
    TEST_ASSERT_TRUE(UDIV_RC_BAD_ARG < 0);
    TEST_ASSERT_TRUE(UDIV_RC_DIV_ZERO != UDIV_RC_BAD_ARG);
}

/* LLR-LIB-002: dividend 0, 1, below d, equal to d, 0xFFFFFFFF. */
static void test_dividend_edges(void)
{
    uint32_t q = PRESET;
    uint32_t r = PRESET;

    TEST_ASSERT_EQUAL_INT32(UDIV_RC_OK, udiv_u32(0u, 7u, &q, &r));
    TEST_ASSERT_EQUAL_HEX32(0u, q);
    TEST_ASSERT_EQUAL_HEX32(0u, r);
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_OK, udiv_u32(1u, 7u, &q, &r));
    TEST_ASSERT_EQUAL_HEX32(0u, q);
    TEST_ASSERT_EQUAL_HEX32(1u, r);
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_OK, udiv_u32(6u, 7u, &q, &r));
    TEST_ASSERT_EQUAL_HEX32(0u, q);
    TEST_ASSERT_EQUAL_HEX32(6u, r);
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_OK, udiv_u32(7u, 7u, &q, &r));
    TEST_ASSERT_EQUAL_HEX32(1u, q);
    TEST_ASSERT_EQUAL_HEX32(0u, r);
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_OK, udiv_u32(0xFFFFFFFFu, 7u, &q, &r));
    TEST_ASSERT_EQUAL_HEX32(0x24924924u, q);
    TEST_ASSERT_EQUAL_HEX32(3u, r);
    check_div(0u, 0xFFFFFFFFu);
    check_div(0xFFFFFFFEu, 0xFFFFFFFFu);
    check_div(0xFFFFFFFFu, 0xFFFFFFFEu);
}

/* LLR-LIB-002: divisor 1 and 0xFFFFFFFF. */
static void test_divisor_edges(void)
{
    uint32_t q = PRESET;
    uint32_t r = PRESET;

    TEST_ASSERT_EQUAL_INT32(UDIV_RC_OK, udiv_u32(0xFFFFFFFFu, 1u, &q, &r));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, q);
    TEST_ASSERT_EQUAL_HEX32(0u, r);
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_OK, udiv_u32(0xFFFFFFFFu, 0xFFFFFFFFu, &q, &r));
    TEST_ASSERT_EQUAL_HEX32(1u, q);
    TEST_ASSERT_EQUAL_HEX32(0u, r);
    check_div(0x12345678u, 1u);
    check_div(0x80000000u, 0xFFFFFFFFu);
}

/* LLR-LIB-002: every power of two as divisor, with dividends at and around the bit patterns. */
static void test_powers_of_two(void)
{
    uint32_t k;

    for (k = 0u; k < 32u; k++) {
        uint32_t d = (uint32_t)1u << k;

        check_div(0xFFFFFFFFu, d);
        check_div(0x80000000u, d);
        check_div(d, d);
        check_div(d - 1u, d);
        check_div(d + 1u, d);
        check_div(0xDEADBEEFu, d);
    }
}

/* LLR-LIB-002: divisors with the top bit set (partial remainder above 2^31 during the steps). */
static void test_large_divisors(void)
{
    check_div(0xFFFFFFFFu, 0x80000001u);
    check_div(0xFFFFFFFFu, 0xC0000000u);
    check_div(0xC0000000u, 0x80000001u);
    check_div(0xFFFFFFFEu, 0x7FFFFFFFu);
    check_div(0xFFFFFFFFu, 0x7FFFFFFFu);
    check_div(0x7FFFFFFFu, 0x80000000u);
}

/* LLR-LIB-002: exhaustive small range: n 0..1023, d 1..255. */
static void test_exhaustive_small(void)
{
    uint32_t n;
    uint32_t d;

    for (n = 0u; n < 1024u; n++) {
        for (d = 1u; d < 256u; d++) {
            check_div(n, d);
        }
    }
}

/* LLR-LIB-002: pseudo-random operands over the full range (linear congruential sequence),
 * divisors of every bit length. */
static void test_full_range_sample(void)
{
    uint32_t x = 1u;
    uint32_t i;

    for (i = 0u; i < 200000u; i++) {
        uint32_t n;
        uint32_t d;

        x = (x * 1664525u) + 1013904223u;
        n = x;
        x = (x * 1664525u) + 1013904223u;
        d = x >> (i % 32u);
        if (d == 0u) {
            d = 1u;
        }
        check_div(n, d);
    }
}

/* LLR-LIB-003: divisor 0 refused, outputs untouched, for several dividends. */
static void test_divide_by_zero(void)
{
    static const uint32_t dividends[3] = { 0u, 1u, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < 3u; i++) {
        uint32_t q = PRESET;
        uint32_t r = PRESET;

        TEST_ASSERT_EQUAL_INT32(UDIV_RC_DIV_ZERO, udiv_u32(dividends[i], 0u, &q, &r));
        TEST_ASSERT_EQUAL_HEX32(PRESET, q);
        TEST_ASSERT_EQUAL_HEX32(PRESET, r);
    }
}

/* LLR-LIB-003: a NULL output is refused with BAD_ARG before the divisor check (also for d 0), the
 * other output untouched. */
static void test_null_outputs(void)
{
    uint32_t q = PRESET;
    uint32_t r = PRESET;

    TEST_ASSERT_EQUAL_INT32(UDIV_RC_BAD_ARG, udiv_u32(10u, 3u, NULL, &r));
    TEST_ASSERT_EQUAL_HEX32(PRESET, r);
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_BAD_ARG, udiv_u32(10u, 3u, &q, NULL));
    TEST_ASSERT_EQUAL_HEX32(PRESET, q);
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_BAD_ARG, udiv_u32(10u, 3u, NULL, NULL));
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_BAD_ARG, udiv_u32(10u, 0u, NULL, &r));
    TEST_ASSERT_EQUAL_HEX32(PRESET, r);
    TEST_ASSERT_EQUAL_INT32(UDIV_RC_BAD_ARG, udiv_u32(10u, 0u, &q, NULL));
    TEST_ASSERT_EQUAL_HEX32(PRESET, q);
}

/* LLR-LIB-002: every row of the compiler-rt vector set (all 132 rows, none lost; no row with
 * b == 0 at the copied commit, a zero divisor row fails: division by zero is LLR-LIB-003,
 * test_divide_by_zero): status OK, quotient equal to the expected a / b of the row, quotient and
 * remainder equal to the host operators / and %. */
static void test_compiler_rt_vectors(void)
{
    uint32_t i;

    TEST_ASSERT_EQUAL_UINT32(UDIV_CRT_ROWS_COPIED, UDIV_CRT_ROWS);
    for (i = 0u; i < UDIV_CRT_ROWS; i++) {
        uint32_t a = udiv_crt_vectors[i][0];
        uint32_t b = udiv_crt_vectors[i][1];
        uint32_t q = PRESET;
        uint32_t r = PRESET;
        char msg[48];

        (void)snprintf(msg, sizeof(msg), "row %u: 0x%08X / 0x%08X", (unsigned)i, (unsigned)a,
                       (unsigned)b);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(0u, b, msg);
        TEST_ASSERT_EQUAL_INT32_MESSAGE(UDIV_RC_OK, udiv_u32(a, b, &q, &r), msg);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(udiv_crt_vectors[i][2], q, msg);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(a / b, q, msg);
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(a % b, r, msg);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_status_codes);
    RUN_TEST(test_dividend_edges);
    RUN_TEST(test_divisor_edges);
    RUN_TEST(test_powers_of_two);
    RUN_TEST(test_large_divisors);
    RUN_TEST(test_exhaustive_small);
    RUN_TEST(test_full_range_sample);
    RUN_TEST(test_divide_by_zero);
    RUN_TEST(test_null_outputs);
    RUN_TEST(test_compiler_rt_vectors);
    return UNITY_END();
}
