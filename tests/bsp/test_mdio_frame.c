/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: MDIO management frame encode/decode and MSCR value. */
#include <stdint.h>
#include <stddef.h>
#include "unity.h"
#include "mdio_frame.h"

#define UNCHANGED   0xDEADBEEFu

void setUp(void)
{
}

void tearDown(void)
{
}

/* LLR-ENET-009: read frame ST = 01, OP = 10, PA, RA, TA = 10, DATA = 0. */
static void test_read_frame(void)
{
    uint32_t mmfr = UNCHANGED;

    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_OK, mdio_frame_read(0u, 0u, &mmfr));
    TEST_ASSERT_EQUAL_HEX32(0x60020000u, mmfr);
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_OK, mdio_frame_read(6u, 1u, &mmfr));
    TEST_ASSERT_EQUAL_HEX32(0x60020000u | (6u << 23) | (1u << 18), mmfr);
    TEST_ASSERT_EQUAL_HEX32(0x63060000u, mmfr);
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_OK, mdio_frame_read(31u, 31u, &mmfr));
    TEST_ASSERT_EQUAL_HEX32(0x6FFE0000u, mmfr);
}

/* LLR-ENET-009: write frame ST = 01, OP = 01, PA, RA, TA = 10, DATA = value. */
static void test_write_frame(void)
{
    uint32_t mmfr = UNCHANGED;

    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_OK, mdio_frame_write(0u, 0u, 0x0000u, &mmfr));
    TEST_ASSERT_EQUAL_HEX32(0x50020000u, mmfr);
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_OK, mdio_frame_write(6u, 11u, 0x8104u, &mmfr));
    TEST_ASSERT_EQUAL_HEX32(0x50000000u | (6u << 23) | (11u << 18) | 0x20000u | 0x8104u, mmfr);
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_OK, mdio_frame_write(31u, 31u, 0xFFFFu, &mmfr));
    TEST_ASSERT_EQUAL_HEX32(0x5FFEFFFFu, mmfr);
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_OK, mdio_frame_write(1u, 2u, 0xA5A5u, &mmfr));
    TEST_ASSERT_EQUAL_HEX32(0x508AA5A5u, mmfr);
}

/* LLR-ENET-028: PHY address or register above 31, NULL: rejected, output unchanged. */
static void test_frame_bad_arguments(void)
{
    uint32_t mmfr = UNCHANGED;

    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_read(32u, 0u, &mmfr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_read(0u, 32u, &mmfr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_read(0xFFFFFFFFu, 0u, &mmfr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_read(0u, 0u, NULL));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_write(32u, 0u, 1u, &mmfr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_write(0u, 32u, 1u, &mmfr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_write(0u, 0xFFFFFFFFu, 1u, &mmfr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_write(0u, 0u, 1u, NULL));
    TEST_ASSERT_EQUAL_HEX32(UNCHANGED, mmfr);
}

/* LLR-ENET-009: read result is the low 16 bits of MMFR. */
static void test_data_decode(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x0022u, mdio_frame_data(0x63060022u));
    TEST_ASSERT_EQUAL_HEX16(0x0000u, mdio_frame_data(0xFFFF0000u));
    TEST_ASSERT_EQUAL_HEX16(0xFFFFu, mdio_frame_data(0x0000FFFFu));
    TEST_ASSERT_EQUAL_HEX16(0x1611u, mdio_frame_data(0x630E1611u));
}

static uint32_t mscr_of(uint32_t ipg_hz)
{
    uint32_t mscr = UNCHANGED;
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_OK, mdio_frame_mscr(ipg_hz, &mscr));
    return mscr;
}

/* MSCR value from HOLDTIME (bits 10..8) and MII_SPEED (bits 6..1), DIS_PRE = 0. */
static uint32_t mscr_value(uint32_t holdtime, uint32_t mii_speed)
{
    return (holdtime << 8) | (mii_speed << 1);
}

/* LLR-ENET-008: board IPG 66 MHz gives MII_SPEED 13 (2.36 MHz), HOLDTIME 0 (MSCR 0x1A). */
static void test_mscr_board_ipg(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x1Au, mscr_of(66000000u));
}

/* LLR-ENET-008: RM table 23-4 examples (25, 33, 40, 50, 66 MHz). */
static void test_mscr_rm_table(void)
{
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 4u), mscr_of(25000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 6u), mscr_of(33000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 7u), mscr_of(40000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 9u), mscr_of(50000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 13u), mscr_of(66000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 13u), mscr_of(66666666u));
}

/* LLR-ENET-008: MDC limit boundaries; MII_SPEED never 0 (MDC off). */
static void test_mscr_mii_speed_boundaries(void)
{
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 1u), mscr_of(1u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 1u), mscr_of(5000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 1u), mscr_of(10000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 2u), mscr_of(10000001u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 12u), mscr_of(65000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 13u), mscr_of(65000001u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(3u, 63u), mscr_of(320000000u));
}

/* LLR-ENET-008: HOLDTIME at IPG clocks on both sides of each step (100, 200, 300 MHz and one Hz
 * above). */
static void test_mscr_holdtime_boundaries(void)
{
    TEST_ASSERT_EQUAL_HEX32(mscr_value(0u, 19u), mscr_of(100000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(1u, 20u), mscr_of(100000001u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(1u, 26u), mscr_of(132000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(1u, 39u), mscr_of(200000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(2u, 40u), mscr_of(200000001u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(2u, 59u), mscr_of(300000000u));
    TEST_ASSERT_EQUAL_HEX32(mscr_value(3u, 60u), mscr_of(300000001u));
}

/* Smallest n with (n + 1) * step >= ipg_hz, by multiplication (the definition of LLR-ENET-008,
 * independent of the division of the code under test). */
static uint32_t smallest_steps(uint32_t ipg_hz, uint32_t step)
{
    uint32_t n = 0u;

    while (((uint64_t)n + 1u) * step < (uint64_t)ipg_hz) {
        n++;
    }
    return n;
}

/* LLR-ENET-008: at both sides of every MII_SPEED step (k * 5 MHz, k = 1 to 64) and every HOLDTIME
 * step (k * 100 MHz, k = 1 to 3), the MSCR value is the smallest MII_SPEED (at least 1) and
 * HOLDTIME of the definition. */
static void test_mscr_every_step_boundary(void)
{
    static const uint32_t hold_steps[] = { 100000000u, 200000000u, 300000000u };
    uint32_t k;
    uint32_t d;
    uint32_t ipg;
    uint32_t mii;

    for (k = 1u; k <= 64u; k++) {
        for (d = 0u; d <= 1u; d++) {
            ipg = (k * 5000000u) + d;
            if (ipg <= 320000000u) {
                mii = smallest_steps(ipg, 5000000u);
                mii = (mii < 1u) ? 1u : mii;
                TEST_ASSERT_EQUAL_HEX32(mscr_value(smallest_steps(ipg, 100000000u), mii),
                                        mscr_of(ipg));
            }
        }
    }
    for (k = 0u; k < 3u; k++) {
        for (d = 0u; d <= 1u; d++) {
            ipg = hold_steps[k] + d;
            TEST_ASSERT_EQUAL_HEX32(mscr_value(smallest_steps(ipg, 100000000u),
                                               smallest_steps(ipg, 5000000u)),
                                    mscr_of(ipg));
        }
    }
}

/* LLR-ENET-008, LLR-ENET-028: no MII_SPEED fits (0 Hz, above 320 MHz) or NULL: rejected, output
 * unchanged. */
static void test_mscr_bad_arguments(void)
{
    uint32_t mscr = UNCHANGED;

    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_mscr(0u, &mscr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_mscr(320000001u, &mscr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_mscr(0xFFFFFFFFu, &mscr));
    TEST_ASSERT_EQUAL_INT32(MDIO_FRAME_RC_BAD_ARG, mdio_frame_mscr(66000000u, NULL));
    TEST_ASSERT_EQUAL_HEX32(UNCHANGED, mscr);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_read_frame);
    RUN_TEST(test_write_frame);
    RUN_TEST(test_frame_bad_arguments);
    RUN_TEST(test_data_decode);
    RUN_TEST(test_mscr_board_ipg);
    RUN_TEST(test_mscr_rm_table);
    RUN_TEST(test_mscr_mii_speed_boundaries);
    RUN_TEST(test_mscr_holdtime_boundaries);
    RUN_TEST(test_mscr_every_step_boundary);
    RUN_TEST(test_mscr_bad_arguments);
    return UNITY_END();
}
