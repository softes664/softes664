/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Cache geometry and set/way operands (pure C, host-tested: tests/bsp/test_cache_calc.c).
 * ARM Architecture Reference Manual ARMv7-A/R: CCSIDR and the set/way operand of DCISW.
 */
#include <stdint.h>
#include "cache_calc.h"

#define CCSIDR_NUMSETS_SHIFT    13u
#define CCSIDR_NUMSETS_MASK     0x7FFFu     /* bits 27:13: sets - 1 */
#define CCSIDR_ASSOC_SHIFT      3u
#define CCSIDR_ASSOC_MASK       0x3FFu      /* bits 12:3: ways - 1 */
#define CCSIDR_LINESIZE_MASK    0x7u        /* bits 2:0: log2(words per line) - 2 */
#define LINE_SHIFT_BASE         4u          /* log2(line bytes) = LineSize + 4 */
#define WAY_BITS_MAX            10u         /* 1024 ways at most: way field width 0..10 */
#define OPERAND_BITS            32u         /* the way field sits at the top of the word */

/* Implements: LLR-BSP-190 */
uint32_t cache_calc_sets(uint32_t ccsidr)
{
    return ((ccsidr >> CCSIDR_NUMSETS_SHIFT) & CCSIDR_NUMSETS_MASK) + 1u;
}

/* Implements: LLR-BSP-190 */
uint32_t cache_calc_ways(uint32_t ccsidr)
{
    return ((ccsidr >> CCSIDR_ASSOC_SHIFT) & CCSIDR_ASSOC_MASK) + 1u;
}

/* Width A of the way field: the smallest A with 2^A >= ways (ways 1..1024, so A 0..10; the loop
 * ends after at most WAY_BITS_MAX steps). */
/* Implements: LLR-BSP-191 */
static uint32_t way_bits(uint32_t ways)
{
    uint32_t bits = 0u;

    while ((bits < WAY_BITS_MAX) && (((uint32_t)1u << bits) < ways)) {
        bits++;
    }
    return bits;
}

/* Implements: LLR-BSP-191 */
uint32_t cache_calc_setway(uint32_t ccsidr, uint32_t set, uint32_t way)
{
    const uint32_t line_shift = (ccsidr & CCSIDR_LINESIZE_MASK) + LINE_SHIFT_BASE;
    const uint32_t bits = way_bits(cache_calc_ways(ccsidr));
    uint32_t way_term = 0u;

    if (bits != 0u) {
        way_term = way << (OPERAND_BITS - bits);
    }
    return way_term | (set << line_shift);
}
