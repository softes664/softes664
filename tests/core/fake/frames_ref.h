/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Reference of frames(m, v) for the host tests: the frame count of an m-byte message on a VL of
 * Lmax lmax, and the message lengths at which two ways to count them can first differ. The check
 * of the table (es_config) and the port memory (es_txport) count the frames with code of their
 * own; each test file compares its module with this reference at the same lengths. No count falls
 * when m grows, so two counts equal on both sides of every step of the reference are equal for
 * every m.
 */
#ifndef TESTS_CORE_FRAMES_REF_H
#define TESTS_CORE_FRAMES_REF_H

#include <stdint.h>

#define FRAMES_REF_LMAX_MIN  64u
#define FRAMES_REF_LMAX_MAX  1518u
#define FRAMES_REF_MSG_MAX   8192u
#define FRAMES_REF_POINTS    700u       /* 2 for each of at most 342 frames, and 4 */

/* Fragment data bytes F: lmax - 39 rounded down to a multiple of 8. */
static inline uint32_t frames_ref_f(uint32_t lmax)
{
    return ((lmax - 39u) / 8u) * 8u;
}

/* 1 for m up to lmax - 47, else (m + 8) / F rounded up. */
static inline uint32_t frames_ref(uint32_t m, uint32_t lmax)
{
    const uint32_t f = frames_ref_f(lmax);

    return (m <= (lmax - 47u)) ? 1u : (((m + 8u) / f) + ((((m + 8u) % f) != 0u) ? 1u : 0u));
}

/* Writes the lengths to compare for lmax into m[] and returns their number: 1, the last length of
 * one frame and the one above it, the last length of every larger number of frames and the one
 * above it, and 8192. */
static inline uint32_t frames_ref_points(uint32_t lmax, uint32_t m[FRAMES_REF_POINTS])
{
    const uint32_t f = frames_ref_f(lmax);
    uint32_t count = 0u;
    uint32_t end;

    m[count++] = 1u;
    m[count++] = lmax - 47u;
    m[count++] = lmax - 46u;
    for (end = f - 8u; end < FRAMES_REF_MSG_MAX; end += f) {
        if (end >= (lmax - 46u)) {
            m[count++] = end;
            m[count++] = end + 1u;
        }
    }
    m[count++] = FRAMES_REF_MSG_MAX;
    return count;
}

#endif /* TESTS_CORE_FRAMES_REF_H */
