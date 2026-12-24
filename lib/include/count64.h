/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * 64-bit count of the shared library lib/: a monitoring count written at one level (the writer
 * level) and read at a lower level without masking interrupts. Two 32-bit halves, each read and
 * written by one 32-bit access: no byte order assumption, no 64-bit atomic store. Pure functions on
 * the caller's count: no state of their own, no hardware, no I/O; portable C99, host-tested
 * (tests/lib/test_count64.c).
 *
 * Levels: count64_clear() and count64_inc() only at the writer level of the count (or before that
 * level can run); count64_read() at any level that never interrupts the writer level (one core).
 * count64_combine() at any level (reentrant).
 */
#ifndef LIB_COUNT64_H
#define LIB_COUNT64_H

#include <stdint.h>

#define COUNT64_HALF_BITS 32u            /* bits of one half */

/* Count hi x 2^32 + lo. */
/* Implements: LLR-LIB-006 */
typedef struct {
    uint32_t hi;                         /* high half */
    uint32_t lo;                         /* low half */
} count64_t;

/* Set both halves of *c to 0. Constant time. */
void count64_clear(volatile count64_t *c);

/*
 * Count plus one (writer level only): lo + 1 and, when lo becomes 0, hi + 1 (after 2^64 - 1 the
 * count wraps to 0; never reached in service). Constant time, no loop, no call.
 */
void count64_inc(volatile count64_t *c);

/*
 * Value of the count: loads hi, lo and hi again, each once and in that order, and returns
 * count64_combine() of the three loads. With the writer never interrupted by the reader, the
 * result is a value the count had during the read, and a later read returns no smaller value
 * (below 2^64: after the wrap of count64_inc() the count starts again at 0).
 * Constant time, no loop. Side effects: none.
 */
uint64_t count64_read(const volatile count64_t *c);

/*
 * Combine step of count64_read() on the loads h1 (hi), l (lo), h2 (hi again): h1 x 2^32 + l when
 * h1 equals h2, else h2 x 2^32 (the last carry between the two loads of hi set the count to exactly
 * that value). Constant time. Side effects: none. A static inline helper so that the host test
 * drives every interleaving of an increment between the loads.
 */
/* Implements: LLR-LIB-007 */
static inline uint64_t count64_combine(uint32_t h1, uint32_t l, uint32_t h2)
{
    uint64_t v;

    if (h1 == h2) {
        v = ((uint64_t)h1 << COUNT64_HALF_BITS) | (uint64_t)l;
    } else {
        v = (uint64_t)h2 << COUNT64_HALF_BITS;
    }
    return v;
}

#endif /* LIB_COUNT64_H */
