/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Unsigned 32-bit division of the shared library lib/ (udiv, host-tested: tests/lib/test_udiv.c):
 * restoring shift-and-subtract division in a fixed 32 steps, so that no compiler runtime routine
 * is called.
 */
#include <stddef.h>
#include <stdint.h>
#include "udiv.h"

#define UDIV_STEPS    32u           /* one step per bit of the dividend */
#define UDIV_TOP_BIT  31u           /* shift of the most significant bit */

/* Implements: LLR-LIB-002, LLR-LIB-003, LLR-LIB-004 */
int32_t udiv_u32(uint32_t n, uint32_t d, uint32_t *q, uint32_t *r)
{
    int32_t rc;
    uint32_t quot = 0u;
    uint32_t rem = 0u;
    uint32_t step;

    if ((q == NULL) || (r == NULL)) {
        rc = UDIV_RC_BAD_ARG;
    } else if (d == 0u) {
        rc = UDIV_RC_DIV_ZERO;
    } else {
        /* rem < d after each step, and before the shift of step s rem is the remainder of the
         * top s bits of n: rem <= (n >> (32 - s)) < 2^s <= 2^31, so the shift loses no bit and
         * rem >= d alone decides the subtraction. */
        for (step = 0u; step < UDIV_STEPS; step++) {
            uint32_t bit = UDIV_TOP_BIT - step;

            rem = (rem << 1) | ((n >> bit) & 1u);
            if (rem >= d) {
                rem -= d;
                quot |= (uint32_t)1u << bit;
            }
        }
        *q = quot;
        *r = rem;
        rc = UDIV_RC_OK;
    }
    return rc;
}
