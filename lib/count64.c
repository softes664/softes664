/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * 64-bit count of the shared library lib/ (count64.h, host-tested: tests/lib/test_count64.c): two
 * 32-bit halves, increment at the writer level, consistent read at a lower level by loading hi, lo
 * and hi again (no loop, no masking; why the result is right: count64_combine() in count64.h).
 */
#include <stdint.h>
#include "count64.h"

#define COUNT64_LO_MAX 0xFFFFFFFFu      /* low half before a carry */

/* Implements: LLR-LIB-006 */
void count64_clear(volatile count64_t *c)
{
    c->hi = 0u;
    c->lo = 0u;
}

/* Implements: LLR-LIB-006 */
void count64_inc(volatile count64_t *c)
{
    const uint32_t lo = c->lo;

    c->lo = lo + 1u;
    if (lo == COUNT64_LO_MAX) {
        c->hi = c->hi + 1u;
    }
}

/* Implements: LLR-LIB-007 */
uint64_t count64_read(const volatile count64_t *c)
{
    /* One volatile load per statement: the three loads happen in this order. */
    const uint32_t h1 = c->hi;
    const uint32_t l = c->lo;
    const uint32_t h2 = c->hi;

    return count64_combine(h1, l, h2);
}
