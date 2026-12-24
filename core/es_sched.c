/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Schedule handler of the TX core (es_sched.h). Host-tested: tests/core/test_es_sched.c.
 *
 * One run handles one schedule entry in constant time: late check, arm of the next entry (pend
 * when it has passed), state of the networks, TX work, RX raise, exit check.
 *
 * Times: ticks of board_time_now(); a difference a - b is taken modulo 2^32 as a signed 32-bit
 * value: negative when the unsigned difference is 2^31 or more. Lb and up(f(lmax)) are computed
 * exactly in integers with constant divisors on 32-bit operands and 32 x 32 to 64-bit products, so
 * no division routine of a runtime library is needed.
 *
 * Shared words: every word of this module is written at the schedule level only, or by
 * es_sched_init()/es_sched_begin() at the thread level at start-up before entry 0 is armed (the
 * handler cannot run then). The counts are read at other levels (volatile; a 64-bit count through
 * count64_read()). The stopped mark of a lost network is written by the main loop
 * (es_main_stopped()), the released mark here.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "count64.h"
#include "es_accident.h"
#include "es_config.h"
#include "es_main.h"
#include "es_sched.h"
#include "es_storage.h"
#include "es_tx.h"
#include "es_txport.h"
#include "netif.h"

#define SCHED_CONSEC_MAX   255u          /* the consecutive late count saturates here */
#define SCHED_HALF_RANGE   0x80000000u   /* a tick difference at or above it is negative */
#define SCHED_PERIOD_MS    128u          /* schedule period in ms */
#define SCHED_NS_PER_MS    1000000u
#define SCHED_US_PER_MS    1000u
#define SCHED_J_NO_TX_NS   40000u        /* J of a table without a transmit VL (LLR-TX-006) */
#define SCHED_SPEED_10     10u
#define SCHED_SPEED_100    100u
#define SCHED_IDX_10       0u
#define SCHED_IDX_100      1u
#define SCHED_IDX_1000     2u
#define SCHED_SPAN_MAX     0xFFFFFFFFu

static volatile es_sched_counts_t esch_counts;
static uint32_t esch_active;            /* 1: es_sched_begin() done, the handler works */
static uint32_t esch_base;              /* period base of the current entry */
static uint32_t esch_cur;               /* index of the current entry */
static uint32_t esch_n;                 /* entries of the table */
static uint32_t esch_p;                 /* period P = 128 x tpm ticks */
static int32_t esch_lb[NETIF_COUNT];    /* Lb per network */
static int32_t esch_le_ticks;           /* Le */
/* up(f(lmax)) per table VL: the span kept after a start. Array of the storage of the board
 * (es_storage.h), taken by es_sched_init() and used only below esch_vl_count. */
static uint32_t *esch_span;
static uint32_t esch_vl_count;          /* VLs of the table, 0 without a passed one */
static uint32_t esch_kept_valid[NETIF_COUNT]; /* 1: a last start kept */
static uint32_t esch_kept_tref[NETIF_COUNT];
static uint32_t esch_kept_span[NETIF_COUNT];
static uint32_t esch_released;          /* bit n: lost network n released (LLR-TX-024) */

/* Speed index of a link speed in Mb/s (10, 100, else 1000). */
/* Implements: LLR-TX-006, LLR-TX-021 */
static uint32_t esch_speed_index(uint32_t mbps)
{
    uint32_t x = SCHED_IDX_1000;

    if (mbps == SCHED_SPEED_10) {
        x = SCHED_IDX_10;
    } else if (mbps == SCHED_SPEED_100) {
        x = SCHED_IDX_100;
    } else {
        /* 1000 Mb/s */
    }
    return x;
}

/* up(t): t ns in ticks of tpm ticks per ms rounded up, ceil(t x tpm / 10^6), exact:
 * th = t / 10^6, tl = t % 10^6, a1 = tl x (tpm / 1000) (below 2^32), a2 = tl x (tpm % 1000) (below
 * 2^30): t x tpm = 10^6 x th x tpm + 1000 x a1 + a2, so up(t) = th x tpm + a1 / 1000 + a2 / 10^6
 * + c, c = 0, 1 or 2 for u = 1000 x (a1 % 1000) + a2 % 10^6 equal to 0, 1 to 10^6, or above.
 * Saturates at 0xFFFFFFFF. */
/* Implements: LLR-TX-021 */
static uint32_t esch_up(uint32_t t, uint32_t tpm)
{
    const uint32_t tl = t % SCHED_NS_PER_MS;
    const uint32_t a1 = tl * (tpm / SCHED_US_PER_MS);
    const uint32_t a2 = tl * (tpm % SCHED_US_PER_MS);
    const uint32_t u = (SCHED_US_PER_MS * (a1 % SCHED_US_PER_MS)) + (a2 % SCHED_NS_PER_MS);
    const uint32_t th = t / SCHED_NS_PER_MS;
    const uint32_t q1 = a1 / SCHED_US_PER_MS;
    const uint32_t q2 = a2 / SCHED_NS_PER_MS;
    uint64_t up = ((uint64_t)th * tpm) + (uint64_t)q1 + (uint64_t)q2;

    if (u > SCHED_NS_PER_MS) {
        up += 2u;
    } else if (u != 0u) {
        up += 1u;
    } else {
        /* exact */
    }
    return (up > (uint64_t)SCHED_SPAN_MAX) ? SCHED_SPAN_MAX : (uint32_t)up;
}

/* dn(t): t ns in ticks rounded down, floor(t x tpm / 10^6) = th x tpm + a1 / 1000 +
 * floor((1000 x (a1 % 1000) + a2) / 10^6) with th, a1, a2 as in esch_up() (the last numerator
 * below 10^6 + 2^30). Saturates at 0x7FFFFFFF. */
/* Implements: LLR-TX-006 */
static int32_t esch_dn(uint32_t t, uint32_t tpm)
{
    const uint32_t tl = t % SCHED_NS_PER_MS;
    const uint32_t a1 = tl * (tpm / SCHED_US_PER_MS);
    const uint32_t a2 = tl * (tpm % SCHED_US_PER_MS);
    const uint32_t rest = (SCHED_US_PER_MS * (a1 % SCHED_US_PER_MS)) + a2;
    const uint32_t th = t / SCHED_NS_PER_MS;
    const uint32_t q1 = a1 / SCHED_US_PER_MS;
    const uint32_t q2 = rest / SCHED_NS_PER_MS;
    const uint64_t dn = ((uint64_t)th * tpm) + (uint64_t)q1 + (uint64_t)q2;

    return (dn > (uint64_t)INT32_MAX) ? INT32_MAX : (int32_t)dn;
}

/* Lateness bound of a J in ns: dn(J - V) when J is above V, else -1. */
/* Implements: LLR-TX-006 */
static int32_t esch_bound(uint32_t j_ns, uint32_t v_ns, uint32_t tpm)
{
    return (j_ns > v_ns) ? esch_dn(j_ns - v_ns, tpm) : -1;
}

/* Lb per network, Le, up(f(lmax)) per VL of the checked table g: f(x), not the T(x) = f(x) + m of
 * the table check, so m is left for the variation of the handler. */
/* Implements: LLR-TX-006, LLR-TX-021 */
static void esch_bounds(const es_cfg_global_t *g)
{
    const uint32_t s = esch_speed_index(g->speed_mbps);
    const uint32_t v_ns = board_tx_var_ns(s);
    const uint32_t tpm = g->ticks_per_ms;
    uint32_t tx_nets = 0u;
    int32_t le = INT32_MAX;
    uint32_t i;
    netif_id_t n;

    for (i = 0u; i < esch_vl_count; i++) {
        const es_cfg_vl_t *v = es_config_vl(i);

        esch_span[i] = 0u;
        if (v != NULL) {
            esch_span[i] = esch_up(board_tx_frame_ns(v->lmax, s), tpm);
            if (v->dir == (uint8_t)ES_CFG_DIR_TX) {
                tx_nets |= (uint32_t)v->networks;
            }
        }
    }
    for (n = 0u; n < NETIF_COUNT; n++) {
        esch_lb[n] = esch_bound(g->j_ns[n], v_ns, tpm);
        if (((tx_nets >> n) & 1u) != 0u) {
            le = (esch_lb[n] < le) ? esch_lb[n] : le;
        }
    }
    esch_le_ticks = (tx_nets == 0u) ? esch_bound(SCHED_J_NO_TX_NS, v_ns, tpm) : le;
}

/* Implements: LLR-TX-002, LLR-TX-006, LLR-TX-021, LLR-TX-024, LLR-TX-027 */
void es_sched_init(void)
{
    const es_cfg_global_t *g = es_config_global();
    netif_id_t n;

    esch_active = 0u;
    esch_base = 0u;
    esch_cur = 0u;
    esch_n = 0u;
    esch_vl_count = 0u;
    esch_p = 0u;
    esch_le_ticks = -1;
    esch_released = 0u;
    count64_clear(&esch_counts.late);
    count64_clear(&esch_counts.repeated_late);
    count64_clear(&esch_counts.arm_late);
    count64_clear(&esch_counts.spurious);
    count64_clear(&esch_counts.overrun);
    esch_counts.consecutive = 0u;
    for (n = 0u; n < NETIF_COUNT; n++) {
        esch_lb[n] = -1;
        esch_kept_valid[n] = 0u;
        esch_kept_tref[n] = 0u;
        esch_kept_span[n] = 0u;
    }
    if (g != NULL) {
        const es_storage_t *store = board_storage();

        esch_span = store->span;
        esch_vl_count = g->vl_count;
        esch_n = g->sched_count;
        esch_p = SCHED_PERIOD_MS * g->ticks_per_ms;
        esch_bounds(g);
    }
}

/* Scheduled time of entry index in the period that starts at base; base when there is no entry. */
/* Implements: LLR-TX-002 */
static uint32_t esch_entry_time(uint32_t index, uint32_t base)
{
    const es_cfg_entry_t *e = es_config_entry(index);

    return (e != NULL) ? (base + e->time_ticks) : base;
}

/* Implements: LLR-TX-001, LLR-TX-002 */
uint32_t es_sched_begin(uint32_t base)
{
    esch_base = base;
    esch_cur = 0u;
    esch_active = 0u;
    if ((esch_n != 0u) && (es_config_entry(0u) != NULL)) {
        esch_active = 1u;
    }
    return esch_entry_time(0u, base);
}

/* Implements: LLR-TX-002 */
uint32_t es_sched_time(void)
{
    return esch_entry_time(esch_cur, esch_base);
}

/* Implements: LLR-TX-006 */
int32_t es_sched_lb(netif_id_t net)
{
    return (net < NETIF_COUNT) ? esch_lb[net] : 0;
}

/* Implements: LLR-TX-005, LLR-TX-006 */
int32_t es_sched_le(void)
{
    return esch_le_ticks;
}

/* Implements: LLR-TX-021 */
bool es_sched_last_start(netif_id_t net, uint32_t *t_ref, uint32_t *span)
{
    bool kept = false;

    if ((net < NETIF_COUNT) && (t_ref != NULL) && (span != NULL) && (esch_kept_valid[net] != 0u)) {
        *t_ref = esch_kept_tref[net];
        *span = esch_kept_span[net];
        kept = true;
    }
    return kept;
}

/* Implements: LLR-TX-021 */
void es_sched_keep_start(netif_id_t net, uint32_t t_ref, uint32_t vl_index)
{
    if ((net < NETIF_COUNT) && (vl_index < esch_vl_count) && (es_config_vl(vl_index) != NULL)) {
        esch_kept_tref[net] = t_ref;
        esch_kept_span[net] = esch_span[vl_index];
        esch_kept_valid[net] = 1u;
    }
}

/* Implements: LLR-TX-027 */
const volatile es_sched_counts_t *es_sched_counts(void)
{
    return &esch_counts;
}

/* Late entry check at the counter value d ticks after the scheduled time (d not negative), and the
 * reaction when the consecutive late count changes to late_m. */
/* Implements: LLR-TX-005, LLR-TX-007, LLR-TX-008, LLR-TX-027 */
static void esch_late(uint32_t d)
{
    const es_cfg_global_t *g = es_config_global();

    if ((esch_le_ticks < 0) || (d > (uint32_t)esch_le_ticks)) {
        const uint32_t before = esch_counts.consecutive;

        count64_inc(&esch_counts.late);
        if (before < SCHED_CONSEC_MAX) {
            esch_counts.consecutive = before + 1u;
        }
        if ((g != NULL) && (esch_counts.consecutive != before) &&
            (esch_counts.consecutive == (uint32_t)g->late_m)) {
            if (g->late_reaction == (uint8_t)ES_CFG_LATE_ACCIDENT) {
                es_accident_stop_sched((uint32_t)ES_ACCIDENT_REASON_LATE);
            } else {
                count64_inc(&esch_counts.repeated_late);
                es_tx_set_degraded();
            }
        }
    } else {
        esch_counts.consecutive = 0u;
    }
}

/* Index and period base of the entry after the current one. */
/* Implements: LLR-TX-001, LLR-TX-002 */
static uint32_t esch_next_index(uint32_t *base)
{
    uint32_t next = esch_cur + 1u;

    *base = esch_base;
    if (next >= esch_n) {
        next = 0u;
        *base = esch_base + esch_p;
    }
    return next;
}

/* Arm the entry that follows the current one; pend and count when it has passed. Returns its
 * scheduled time. */
/* Implements: LLR-TX-003, LLR-TX-027 */
static uint32_t esch_arm_next(void)
{
    uint32_t base = 0u;
    const uint32_t next = esch_next_index(&base);
    const uint32_t t_next = esch_entry_time(next, base);

    if (board_sched_arm(t_next) == BOARD_RC_SCHED_LATE) {
        board_sched_pend();
        count64_inc(&esch_counts.arm_late);
    }
    return t_next;
}

/* Kept last starts that no longer matter discarded (counter value now at the handler entry), and
 * the lost networks stopped by the main loop released once. */
/* Implements: LLR-TX-021, LLR-TX-024 */
static void esch_networks(uint32_t now)
{
    const uint32_t stopped = es_main_stopped();
    netif_id_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        const uint32_t bit = (uint32_t)1u << n;
        const uint32_t d = now - esch_kept_tref[n];

        if ((esch_kept_valid[n] != 0u) && (d < SCHED_HALF_RANGE) && (d >= esch_kept_span[n])) {
            esch_kept_valid[n] = 0u;
        }
        if (((stopped & bit) != 0u) && ((esch_released & bit) == 0u)) {
            es_txport_release(n);
            esch_kept_valid[n] = 0u;
            esch_released |= bit;
        }
    }
}

/* Implements: LLR-TX-001, LLR-TX-003, LLR-TX-004, LLR-TX-009, LLR-TX-010, LLR-TX-027 */
void es_sched_handler(void)
{
    const uint32_t now = board_time_now();

    if (esch_active != 0u) {
        const uint32_t t_cur = es_sched_time();
        const uint32_t d = now - t_cur;

        if (d >= SCHED_HALF_RANGE) {
            /* not reached yet: armed again; passed during the arm: pended, as LLR-TX-003 */
            if (board_sched_arm(t_cur) == BOARD_RC_SCHED_LATE) {
                board_sched_pend();
            }
            count64_inc(&esch_counts.spurious);
        } else {
            const es_cfg_entry_t *e = es_config_entry(esch_cur);
            uint32_t t_next;
            uint32_t t_exit;
            uint32_t base = 0u;

            esch_late(d);
            t_next = esch_arm_next();
            esch_networks(now);
            if ((e != NULL) && ((e->actions & (uint8_t)ES_CFG_ACT_TX) != 0u)) {
                es_tx_entry((uint32_t)e->vl_index);
            }
            if ((e != NULL) && ((e->actions & (uint8_t)ES_CFG_ACT_RX) != 0u)) {
                board_rx_raise();
            }
            esch_cur = esch_next_index(&base);
            esch_base = base;
            t_exit = board_time_now();
            if ((t_exit - t_next) < SCHED_HALF_RANGE) {
                count64_inc(&esch_counts.overrun);
            }
        }
    }
}
