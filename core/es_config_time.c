/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Configuration table check, module es_config, time part (es_config_priv.h): speed and time
 * arithmetic of the rules (ns per byte, speed bit and index, up(t) in ticks, distances of entries,
 * frames of a message, networks of a VL, RX frames in a time) and the conversion of the entry
 * times into ticks after the last rule. Thread level, start-up only. Never changes with the table
 * format. Constant divisors for / and %, 32-bit products bounded below 2^32 and one product widened
 * to 64 bits (th x tpm of es_config_ticks_up()); the one quotient by a table value comes from
 * udiv_u32() of lib/ (LLR-CFG-039), as no runtime library with a division routine is linked.
 */
#include <stdbool.h>
#include <stdint.h>
#include "es_config.h"
#include "es_config_priv.h"
#include "udiv.h"

/* Layout and ranges (HLR-CFG-003 to HLR-CFG-005, HLR-CFG-016, HLR-CFG-017). */
#define PERIOD_MS (ES_CFG_PERIOD_US / ES_CONFIG_US_PER_MS)  /* the schedule period in ms: 128 */
#define SPEED_10_MBPS       10u     /* link speeds of the speed field (HLR-CFG-030) */
#define SPEED_100_MBPS      100u
#define SPEED_1000_MBPS     1000u

/* Transmit lateness bound J (HLR-CFG-027; ns). */
#define NS_BYTE_10_MBPS     800u    /* ns of one byte: 8000 / s for the speed field s */
#define NS_BYTE_100_MBPS    80u
#define NS_BYTE_1000_MBPS   8u

/* Rule group 9 spacing (HLR-CFG-021): link speed index of the board timing functions (the
 * NETIF_SPEED_* bit position), ns of one ms for up(t). */
#define SPEED_IDX_10        0u
#define SPEED_IDX_100       1u
#define SPEED_IDX_1000      2u
#define NS_PER_MS           1000000u

/* Rule group 9 RX room, load and buffers (HLR-CFG-035 to HLR-CFG-037). */
#define BAG_SHIFT_MAX       7u      /* log2 of the largest BAG, 128 ms */

/* Frames of a fragmented message (rules 0x19A and 0x196). */
#define FRAG_MTU_OVERHEAD   39u     /* F = largest multiple of 8 not above lmax - 39 */
#define FRAG_ALIGN_MASK     7u      /* fragment data a multiple of 8 bytes */
#define UDP_HEADER_BYTES    8u

/* ns of one byte on the wire at the speed field mbps (b of LLR-CFG): 8000 / mbps, picked by
 * comparison (800 at 10, 80 at 100, 8 at 1000 Mb/s; the speed field is 10, 100 or 1000 after rule
 * group 3). */
/* Implements: LLR-CFG-032 */
uint32_t es_config_ns_per_byte(uint32_t mbps)
{
    uint32_t npb = NS_BYTE_1000_MBPS;

    if (mbps == SPEED_10_MBPS) {
        npb = NS_BYTE_10_MBPS;
    } else if (mbps == SPEED_100_MBPS) {
        npb = NS_BYTE_100_MBPS;
    } else {
        /* 1000 Mb/s */
    }
    return npb;
}

/* NETIF_SPEED_* bit of a link speed in Mb/s (10, 100 or 1000), 0 for any other value. */
/* Implements: LLR-CFG-017.1 */
uint32_t es_config_table_speed_bit(uint32_t mbps)
{
    uint32_t bit = 0u;

    if (mbps == SPEED_10_MBPS) {
        bit = NETIF_SPEED_10;
    } else if (mbps == SPEED_100_MBPS) {
        bit = NETIF_SPEED_100;
    } else if (mbps == SPEED_1000_MBPS) {
        bit = NETIF_SPEED_1000;
    } else {
        /* not a link speed: no bit */
    }
    return bit;
}

/* frames(m, v): the frames of a message of m bytes on a VL of Lmax lmax (64 to 1518 after rule
 * group 6): 1 for m up to lmax - 47; else ceil((m + 8) / F), F the largest multiple of 8 not above
 * lmax - 39 (24 to 1472), the quotient of m + 8 + F - 1 (below 2^14) by F from udiv_u32(). False
 * when udiv_u32() refuses (not with F of 24 or more; *frames 0 then). */
/* Implements: LLR-CFG-039, LLR-CFG-053 */
bool es_config_msg_frames(uint32_t m, uint32_t lmax, uint32_t *frames)
{
    bool ok = true;

    if (m <= (lmax - ES_CONFIG_UDP_OVERHEAD_BYTES)) {
        *frames = 1u;
    } else {
        const uint32_t f = (lmax - FRAG_MTU_OVERHEAD) & ~FRAG_ALIGN_MASK;
        uint32_t q = 0u;
        uint32_t r = 0u;
        ok = (udiv_u32((m + UDP_HEADER_BYTES + f) - 1u, f, &q, &r) == UDIV_RC_OK);
        *frames = q;
    }
    return ok;
}

/* nets(v): the networks of VL vl, each network bit once. */
/* Implements: LLR-CFG-038, LLR-CFG-053 */
uint32_t es_config_nets_of(const es_cfg_vl_t *vl)
{
    return ((uint32_t)vl->networks & ES_CFG_NET_A) +
           (((uint32_t)vl->networks & ES_CFG_NET_B) >> 1u);
}

/* Converted time C in ticks of a time t in us of the period (0 to 127999) with tpm ticks per ms:
 * floor(t x tpm / 1000) = (t / 1000) x tpm + ((t % 1000) x tpm) / 1000 (32-bit: (t % 1000) x tpm
 * <= 999 x 4294967 < 2^32, (t / 1000) x tpm <= 127 x 4294967 < 2^30, the sum below 128 x 4294967 <
 * 2^30; constant divisor on 32-bit operands): C of LLR-CFG, also used by rule group 9 before the
 * conversion. */
/* Implements: LLR-CFG-024.1, LLR-CFG-024.2, LLR-CFG-025, LLR-CFG-037 */
static uint32_t ticks_of(uint32_t t, uint32_t tpm)
{
    return ((t / ES_CONFIG_US_PER_MS) * tpm) +
           (((t % ES_CONFIG_US_PER_MS) * tpm) / ES_CONFIG_US_PER_MS);
}

/* Link speed index x of the board timing functions for the speed field mbps (10, 100 or 1000 after
 * rule group 3): 0, 1 or 2, picked by comparison. */
/* Implements: LLR-CFG-024.1, LLR-CFG-024.2, LLR-CFG-037 */
uint32_t es_config_speed_index(uint32_t mbps)
{
    uint32_t x = SPEED_IDX_1000;

    if (mbps == SPEED_10_MBPS) {
        x = SPEED_IDX_10;
    } else if (mbps == SPEED_100_MBPS) {
        x = SPEED_IDX_100;
    } else {
        /* 1000 Mb/s */
    }
    return x;
}

/* up(t): a time t in ns in ticks of tpm ticks per ms, rounded up, ceil(t x tpm / 10^6), exact:
 * th = t / 10^6, tl = t % 10^6, A1 = tl x (tpm / 1000) (at most 999999 x 4294 < 2^32),
 * A2 = tl x (tpm % 1000) (below 2^30); t x tpm = 10^6 x th x tpm + 1000 x A1 + A2, so
 * up(t) = th x tpm + A1 / 1000 + A2 / 10^6 + c with c = 0, 1 or 2 for u = 1000 x (A1 % 1000) +
 * A2 % 10^6 (below 2 x 10^6) 0, 1 to 10^6 or above. Constant divisors on 32-bit operands, th x tpm
 * a 32 x 32 to 64-bit product; the result below 2^36. */
/* Implements: LLR-CFG-024.1, LLR-CFG-024.2, LLR-CFG-037 */
uint64_t es_config_ticks_up(uint32_t t, uint32_t tpm)
{
    const uint32_t tl = t % NS_PER_MS;
    const uint32_t a1 = tl * (tpm / ES_CONFIG_US_PER_MS);
    const uint32_t a2 = tl * (tpm % ES_CONFIG_US_PER_MS);
    const uint32_t u = (ES_CONFIG_US_PER_MS * (a1 % ES_CONFIG_US_PER_MS)) + (a2 % NS_PER_MS);
    const uint32_t q1 = a1 / ES_CONFIG_US_PER_MS;
    const uint32_t q2 = a2 / NS_PER_MS;
    const uint32_t th = t / NS_PER_MS;
    uint64_t up = ((uint64_t)th * tpm) + (uint64_t)q1 + (uint64_t)q2;

    if (u > NS_PER_MS) {
        up += 2u;
    } else if (u != 0u) {
        up += 1u;
    } else {
        /* exact: no rounding */
    }
    return up;
}

/* D(a, b) of LLR-CFG on the converted times C (ticks_of() of the entry times in us: rule group 9
 * runs before es_config_convert_times()): C(a) - C(b) when b is lower than a, else C(a) + P - C(b)
 * (P when b = a), P = 128 x tpm. The times increase with the index (rule group 8) and C rounds
 * down, so C(a) >= C(b) for b < a; every value below 2^31. */
/* Implements: LLR-CFG-024.1, LLR-CFG-024.2, LLR-CFG-037 */
uint32_t es_config_ticks_between(uint32_t a, uint32_t b, uint32_t tpm)
{
    /* time_ticks: us until es_config_convert_times() */
    const uint32_t ca = ticks_of(es_config_cfg_store->entry[a].time_ticks, tpm);
    const uint32_t cb = ticks_of(es_config_cfg_store->entry[b].time_ticks, tpm);

    return (b < a) ? (ca - cb) : ((ca + (PERIOD_MS * tpm)) - cb);
}

/* Frames a receive VL v of bag_ms ms can bring in g_us us: ceil(G / (bag_ms x 1000)) =
 * ceil(ceil(G / 1000) / bag_ms), the second by a right shift of ceil(G / 1000) + bag_ms - 1 by
 * log2(bag_ms) (bag_ms a power of two, 1 to 128, after rule group 6; at most 8 shift steps
 * searched; G at most 128000). */
/* Implements: LLR-CFG-038 */
uint32_t es_config_rx_frames_in(uint32_t g_us, uint32_t bag_ms)
{
    const uint32_t g_ms = (g_us + (ES_CONFIG_US_PER_MS - 1u)) / ES_CONFIG_US_PER_MS;
    uint32_t shift = 0u;
    uint32_t b;

    for (b = 0u; b <= BAG_SHIFT_MAX; b++) {
        if (((uint32_t)1u << b) == bag_ms) {
            shift = b;
        }
    }
    return (g_ms + (bag_ms - 1u)) >> shift;
}

/* After the last rule passed: replace every entry time (us) in place by its converted time in
 * ticks, rounded down; set ticks_per_ms. One loop of sched_count iterations (the times are 0 to
 * 127999 after rule group 8). */
/* Implements: LLR-CFG-025 */
void es_config_convert_times(uint32_t tpm)
{
    uint32_t i;

    for (i = 0u; i < es_config_cfg_global.sched_count; i++) {
        es_config_cfg_store->entry[i].time_ticks =
            ticks_of(es_config_cfg_store->entry[i].time_ticks, tpm);
    }
    es_config_cfg_global.ticks_per_ms = tpm;
}
