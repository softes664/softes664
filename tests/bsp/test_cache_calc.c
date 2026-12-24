/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: cache geometry and set/way operands (cache_calc). */
#include <stdint.h>
#include "unity.h"
#include "cache_calc.h"

/* CCSIDR values built from the fields (ARM ARM CCSIDR: NumSets 27:13, Associativity 12:3,
 * LineSize 2:0; bits 31:28 WT, WB, RA, WA). */
#define CCSIDR(sets, ways, linesize) \
    ((((uint32_t)(sets) - 1u) << 13) | (((uint32_t)(ways) - 1u) << 3) | (uint32_t)(linesize))
#define CCSIDR_WT_WB_RA_WA  0xF0000000u

/* Cortex-A9 L1 data cache of the i.MX6Q: 32 KB, 4 ways, 32-byte lines (LineSize 1), 256 sets
 * (Cortex-A9 TRM: CCSIDR 0xE01FE019, WB, RA, WA). */
#define CCSIDR_A9_L1D       0xE01FE019u
/* Second geometry: 16 ways, 64-byte lines (LineSize 2), 512 sets (512 KB). */
#define CCSIDR_16W_64B      CCSIDR(512u, 16u, 2u)
/* Way count no power of two: 3 ways (A = 2), 16-byte lines (LineSize 0), 64 sets. */
#define CCSIDR_3W_16B       CCSIDR(64u, 3u, 0u)
/* One way (direct mapped): no way field (A = 0), 128-byte lines (LineSize 3), 128 sets. */
#define CCSIDR_1W_128B      CCSIDR(128u, 1u, 3u)
/* Largest field values: 32768 sets, 1024 ways, LineSize 7. */
#define CCSIDR_MAX_FIELDS   0x0FFFFFFFu

void setUp(void)
{
}

void tearDown(void)
{
}

/* LLR-BSP-190: Cortex-A9 L1 D: 256 sets, 4 ways (the read-only bits 31:28 are ignored). */
static void test_geometry_a9_l1d(void)
{
    TEST_ASSERT_EQUAL_HEX32(CCSIDR(256u, 4u, 1u) | 0xE0000000u, CCSIDR_A9_L1D);
    TEST_ASSERT_EQUAL_UINT32(256u, cache_calc_sets(CCSIDR_A9_L1D));
    TEST_ASSERT_EQUAL_UINT32(4u, cache_calc_ways(CCSIDR_A9_L1D));
}

/* LLR-BSP-190: second geometry, 3 ways, 1 way and the field values 0 (1 set, 1 way). */
static void test_geometry_others(void)
{
    TEST_ASSERT_EQUAL_UINT32(512u, cache_calc_sets(CCSIDR_16W_64B));
    TEST_ASSERT_EQUAL_UINT32(16u, cache_calc_ways(CCSIDR_16W_64B));
    TEST_ASSERT_EQUAL_UINT32(64u, cache_calc_sets(CCSIDR_3W_16B));
    TEST_ASSERT_EQUAL_UINT32(3u, cache_calc_ways(CCSIDR_3W_16B));
    TEST_ASSERT_EQUAL_UINT32(128u, cache_calc_sets(CCSIDR_1W_128B));
    TEST_ASSERT_EQUAL_UINT32(1u, cache_calc_ways(CCSIDR_1W_128B));
    TEST_ASSERT_EQUAL_UINT32(1u, cache_calc_sets(0u));
    TEST_ASSERT_EQUAL_UINT32(1u, cache_calc_ways(0u));
    TEST_ASSERT_EQUAL_UINT32(1u, cache_calc_sets(CCSIDR_WT_WB_RA_WA));
    TEST_ASSERT_EQUAL_UINT32(1u, cache_calc_ways(CCSIDR_WT_WB_RA_WA));
}

/* LLR-BSP-190: largest field values: 32768 sets, 1024 ways; one field does not leak into the
 * other. */
static void test_geometry_max_fields(void)
{
    TEST_ASSERT_EQUAL_UINT32(32768u, cache_calc_sets(CCSIDR_MAX_FIELDS));
    TEST_ASSERT_EQUAL_UINT32(1024u, cache_calc_ways(CCSIDR_MAX_FIELDS));
    TEST_ASSERT_EQUAL_UINT32(32768u, cache_calc_sets(0x0FFFE000u));
    TEST_ASSERT_EQUAL_UINT32(1u, cache_calc_ways(0x0FFFE000u));
    TEST_ASSERT_EQUAL_UINT32(1u, cache_calc_sets(0x00001FF8u));
    TEST_ASSERT_EQUAL_UINT32(1024u, cache_calc_ways(0x00001FF8u));
}

/* LLR-BSP-191: Cortex-A9 L1 D: way at bit 30 (A = 2), set at bit 5 (L = 5), level 0; first and
 * last set and way. */
static void test_setway_a9_l1d(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, cache_calc_setway(CCSIDR_A9_L1D, 0u, 0u));
    TEST_ASSERT_EQUAL_HEX32(0x00000020u, cache_calc_setway(CCSIDR_A9_L1D, 1u, 0u));
    TEST_ASSERT_EQUAL_HEX32(0x40000000u, cache_calc_setway(CCSIDR_A9_L1D, 0u, 1u));
    TEST_ASSERT_EQUAL_HEX32(0x00001FE0u, cache_calc_setway(CCSIDR_A9_L1D, 255u, 0u));
    TEST_ASSERT_EQUAL_HEX32(0xC0000000u, cache_calc_setway(CCSIDR_A9_L1D, 0u, 3u));
    TEST_ASSERT_EQUAL_HEX32(0xC0001FE0u, cache_calc_setway(CCSIDR_A9_L1D, 255u, 3u));
    TEST_ASSERT_EQUAL_HEX32(0x80000AA0u, cache_calc_setway(CCSIDR_A9_L1D, 0x55u, 2u));
}

/* LLR-BSP-191: every set and way of the Cortex-A9 L1 D gives a distinct operand with the level
 * field 0 (the loop of mmu_init() reaches every line once). */
static void test_setway_a9_l1d_all(void)
{
    uint32_t set;
    uint32_t way;

    for (way = 0u; way < 4u; way++) {
        for (set = 0u; set < 256u; set++) {
            const uint32_t op = cache_calc_setway(CCSIDR_A9_L1D, set, way);
            TEST_ASSERT_EQUAL_HEX32((way << 30) | (set << 5), op);
            TEST_ASSERT_EQUAL_HEX32(0u, op & 0xEu);
        }
    }
}

/* LLR-BSP-191: second geometry: 16 ways (A = 4, way at bit 28), 64-byte lines (L = 6). */
static void test_setway_16w_64b(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, cache_calc_setway(CCSIDR_16W_64B, 0u, 0u));
    TEST_ASSERT_EQUAL_HEX32(0x00000040u, cache_calc_setway(CCSIDR_16W_64B, 1u, 0u));
    TEST_ASSERT_EQUAL_HEX32(0x10000000u, cache_calc_setway(CCSIDR_16W_64B, 0u, 1u));
    TEST_ASSERT_EQUAL_HEX32(0xF0007FC0u, cache_calc_setway(CCSIDR_16W_64B, 511u, 15u));
}

/* LLR-BSP-191: way count no power of two: 3 ways need A = 2 (way at bit 30), 16-byte lines
 * (L = 4). */
static void test_setway_3w(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x40000000u, cache_calc_setway(CCSIDR_3W_16B, 0u, 1u));
    TEST_ASSERT_EQUAL_HEX32(0x800003F0u, cache_calc_setway(CCSIDR_3W_16B, 63u, 2u));
}

/* LLR-BSP-191: one way: no way field, the way term is 0 (no shift by 32), set at bit 7
 * (L = 7). */
static void test_setway_1w(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, cache_calc_setway(CCSIDR_1W_128B, 0u, 0u));
    TEST_ASSERT_EQUAL_HEX32(0x00000080u, cache_calc_setway(CCSIDR_1W_128B, 1u, 0u));
    TEST_ASSERT_EQUAL_HEX32(0x00003F80u, cache_calc_setway(CCSIDR_1W_128B, 127u, 0u));
}

/* LLR-BSP-191: two ways: A = 1, way at bit 31. */
static void test_setway_2w(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x80000000u, cache_calc_setway(CCSIDR(256u, 2u, 1u), 0u, 1u));
    TEST_ASSERT_EQUAL_HEX32(0x80001FE0u, cache_calc_setway(CCSIDR(256u, 2u, 1u), 255u, 1u));
}

/* LLR-BSP-191: 1024 ways (A = 10, way at bit 22), LineSize 7 (L = 11): last way. */
static void test_setway_max_ways(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xFFC00000u, cache_calc_setway(CCSIDR(1u, 1024u, 7u), 0u, 1023u));
    TEST_ASSERT_EQUAL_HEX32(0x00400000u, cache_calc_setway(CCSIDR(1u, 1024u, 7u), 0u, 1u));
    TEST_ASSERT_EQUAL_HEX32(0x00000800u, cache_calc_setway(CCSIDR(2u, 1024u, 7u), 1u, 0u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_geometry_a9_l1d);
    RUN_TEST(test_geometry_others);
    RUN_TEST(test_geometry_max_fields);
    RUN_TEST(test_setway_a9_l1d);
    RUN_TEST(test_setway_a9_l1d_all);
    RUN_TEST(test_setway_16w_64b);
    RUN_TEST(test_setway_3w);
    RUN_TEST(test_setway_1w);
    RUN_TEST(test_setway_2w);
    RUN_TEST(test_setway_max_ways);
    return UNITY_END();
}
