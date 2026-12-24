/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Unsigned 32-bit division of the shared library lib/: the one source of a quotient by a
 * non-constant divisor for core/ and bsp/, so that no compiler runtime routine (__aeabi_uidiv,
 * __aeabi_uidivmod) is linked into an image and all object code comes from project source. Pure
 * function: no state, no hardware, no I/O; portable C99, host-tested (tests/lib/test_udiv.c).
 */
#ifndef LIB_UDIV_H
#define LIB_UDIV_H

#include <stdint.h>

/* Status codes of udiv_u32(). */
/* Implements: LLR-LIB-001 */
#define UDIV_RC_OK        ((int32_t)0)
#define UDIV_RC_DIV_ZERO  ((int32_t)-1)   /* divisor 0 */
#define UDIV_RC_BAD_ARG   ((int32_t)-2)   /* q or r is NULL */

/*
 * Divide n by d: writes the quotient floor(n / d) to *q and the remainder n - floor(n / d) * d
 * (0 to d - 1) to *r, and returns UDIV_RC_OK. Any n and d from 0 to 0xFFFFFFFF.
 * Refused, with nothing written: q or r NULL (UDIV_RC_BAD_ARG, checked first), d 0
 * (UDIV_RC_DIV_ZERO).
 * Constant time: a fixed 32 steps of shift and subtract whatever n and d, no call, no division
 * or modulo operator by a variable.
 * Callable at any level (reentrant). Side effects: none besides *q and *r.
 */
int32_t udiv_u32(uint32_t n, uint32_t d, uint32_t *q, uint32_t *r);

#endif /* LIB_UDIV_H */
