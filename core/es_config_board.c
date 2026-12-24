/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Configuration table check, module es_config, board part (es_config_priv.h): the transmit storage
 * rule of group 7, the BAG spacing rules of group 8, the board feasibility rules of group 9 (TX
 * spacing, entry spacing, RX room and K, RX load, receive buffers; T and R through the target
 * functions) and the transmit lateness bound J.
 * Thread level, start-up only. Changes with the schedule model, not with the table format. Every
 * loop is bounded by a count checked in rule group 4, by a fixed count or, in rx_k(), by the target
 * value platform.rx_ring_total.
 */
#include <stdbool.h>
#include <stdint.h>
#include "es_config.h"
#include "es_config_priv.h"

/* Transmit lateness bound J (HLR-CFG-027; ns). */
#define WIRE_OVERHEAD_BYTES 20u     /* preamble, SFD and inter-frame gap */
#define J_BASE_NS           40000u  /* J of a network without a transmit VL */
#define J_CAP_NS            500000u /* largest J */

/* Rule group 9 RX room, load and buffers (HLR-CFG-035 to HLR-CFG-037). */
#define NO_RX_ENTRY         0xFFFFu /* index1 of 0x194 for a table without an RX entry */
#define SAMPLING_CHAINS     2u      /* chains of a receive sampling port: read and newest */

/* Message and body elements of the transmit ports (the needs of the order ring and of the use ring
 * of es_txport): adds to *msgs queue_depth + 1 per queuing port (the messages not yet started and
 * the one in flight) and 1 per sampling port, to *bodies (queue_depth + 1) x frames(max_msg, its
 * VL) + nets(VL) per queuing port. *msgs below 2^32, *bodies below 65535 x (65536 x 342 + 2) <
 * 2^41. False when a frames() quotient is refused. One loop of port_count iterations. */
/* Implements: LLR-CFG-053 */
static bool tx_elements(uint64_t *msgs, uint64_t *bodies)
{
    bool ok = true;
    uint32_t i;

    for (i = 0u; i < es_config_cfg_global.port_count; i++) {
        const es_cfg_port_t *p = &es_config_cfg_store->port[i];
        if ((p->dir == (uint8_t)ES_CFG_DIR_TX) && (p->mode == (uint8_t)ES_CFG_MODE_QUEUING)) {
            const es_cfg_vl_t *vl = &es_config_cfg_store->vl[p->vl_index];
            const uint64_t held = (uint64_t)p->queue_depth + 1u;
            uint32_t f = 0u;
            if (!es_config_msg_frames(p->max_msg, vl->lmax, &f)) {
                ok = false;
            }
            *msgs += held;
            *bodies += (held * f) + es_config_nets_of(vl);
        } else if (p->dir == (uint8_t)ES_CFG_DIR_TX) {
            *msgs += 1u;                /* sampling: no transmit SAP port after rule 0x199 */
        } else {
            /* receive port: no transmit element */
        }
    }
    return ok;
}

/* Rule group 7, transmit storage (last rule of the group): reject (0, 0) when the transmit ports
 * need more message elements than msg_cap of the storage, then (0, 1) when their queuing ports need
 * more body elements than body_cap, or when a frames() quotient is refused. */
/* Implements: LLR-CFG-053 */
bool es_config_check_tx_storage(es_cfg_result_t *res)
{
    uint64_t msgs = 0u;
    uint64_t bodies = 0u;
    bool ok = tx_elements(&msgs, &bodies);

    if (msgs > (uint64_t)es_config_cfg_store->msg_cap) {
        es_config_reject(res, ES_CFG_RULE_TX_STORAGE, 0u, 0u);
        ok = false;
    } else if (!ok || (bodies > (uint64_t)es_config_cfg_store->body_cap)) {
        es_config_reject(res, ES_CFG_RULE_TX_STORAGE, 0u, 1u);
        ok = false;
    } else {
        /* both needs within the capacities: ok stays true */
    }
    return ok;
}

/* Per transmit VL v, in vl_work[v]: entries = the number of its entries and time_us = the time of
 * its entry with the highest index, the previous entry of its entry with the lowest index (taken
 * one period earlier). One loop of vl_count and one of sched_count iterations; the entries passed
 * the entry checks (a TX entry names a transmit VL). */
/* Implements: LLR-CFG-023.1, LLR-CFG-023.2 */
void es_config_vl_last_entries(void)
{
    uint32_t i;

    for (i = 0u; i < es_config_cfg_global.vl_count; i++) {
        es_config_cfg_store->vl_work[i].entries = 0u;
        es_config_cfg_store->vl_work[i].time_us = 0u;
    }
    for (i = 0u; i < es_config_cfg_global.sched_count; i++) {
        const es_cfg_entry_t *e = &es_config_cfg_store->entry[i];
        if ((e->actions & (uint8_t)ES_CFG_ACT_TX) != 0u) {
            es_cfg_vl_work_t *w = &es_config_cfg_store->vl_work[e->vl_index];
            w->entries++;
            w->time_us = e->time_ticks;             /* us until es_config_convert_times() */
        }
    }
}

/* Rule group 8, TX entries in index order (VL v): Dus to the previous entry of v at least
 * bag_ms x 1000 us, else reject (i, v). time_us of vl_work[v] holds the time of the previous entry:
 * an earlier entry of v (time below that of i: the times increase) or, for the entry of v with the
 * lowest index, the entry of v with the highest index (time not below that of i; equal for the only
 * entry of v), then taken one period earlier: Dus = time(i) + 128000 - its time (128000 for the
 * only entry). Times in us, below 128000: 32-bit. */
/* Implements: LLR-CFG-023.1 */
bool es_config_check_vl_spacing(es_cfg_result_t *res)
{
    bool ok = true;
    uint32_t i;

    for (i = 0u; (i < es_config_cfg_global.sched_count) && ok; i++) {
        const es_cfg_entry_t *e = &es_config_cfg_store->entry[i];
        if ((e->actions & (uint8_t)ES_CFG_ACT_TX) != 0u) {
            uint32_t v = e->vl_index;
            uint32_t t = e->time_ticks;             /* us until es_config_convert_times() */
            uint32_t tp = es_config_cfg_store->vl_work[v].time_us;
            uint32_t dus = (tp < t) ? (t - tp) : ((t + ES_CFG_PERIOD_US) - tp);
            if (dus < ((uint32_t)es_config_cfg_store->vl[v].bag_ms * ES_CONFIG_US_PER_MS)) {
                es_config_reject(res, ES_CFG_RULE_SPACING, i, v);
                ok = false;
            } else {
                es_config_cfg_store->vl_work[v].time_us = t;
            }
        }
    }
    return ok;
}

/* Rule group 8: every transmit VL has 128 / bag_ms entries, compared as entries x bag_ms = 128
 * (bag_ms a power of two up to 128 after rule group 6; product below 2^24). */
/* Implements: LLR-CFG-023.2 */
bool es_config_check_vl_entries(es_cfg_result_t *res)
{
    bool ok = true;
    uint32_t v;

    for (v = 0u; (v < es_config_cfg_global.vl_count) && ok; v++) {
        const es_cfg_vl_t *vl = &es_config_cfg_store->vl[v];
        if ((vl->dir == (uint8_t)ES_CFG_DIR_TX) &&
            ((es_config_cfg_store->vl_work[v].entries * vl->bag_ms) !=
             (ES_CFG_PERIOD_US / ES_CONFIG_US_PER_MS))) {
            es_config_reject(res, ES_CFG_RULE_VL_ENTRIES, v, 0u);
            ok = false;
        }
    }
    return ok;
}

/* Index of the TX entry with the highest index: ptx of the TX entry with the lowest index (cyclic
 * over the period); 0 without a TX entry (then no caller uses it). One loop of sched_count
 * iterations. */
/* Implements: LLR-CFG-024.1 */
static uint32_t last_tx_entry(void)
{
    uint32_t last = 0u;
    uint32_t i;

    for (i = 0u; i < es_config_cfg_global.sched_count; i++) {
        if ((es_config_cfg_store->entry[i].actions & (uint8_t)ES_CFG_ACT_TX) != 0u) {
            last = i;
        }
    }
    return last;
}

/* Rule group 9, TX spacing: each TX entry i in index order at least up(T(lmax(ptx(i)))) ticks
 * after its previous TX entry ptx(i) (cyclic: the TX entry with the lowest index against the one
 * with the highest index one period earlier, itself when it is the only one: D = P), T of the
 * target at the speed index of the table, one timeline whatever the networks; D below 2^31, up()
 * below 2^36: 64-bit compare; detail i and ptx(i). */
/* Implements: LLR-CFG-024.1 */
static bool check_tx_spacing(const es_cfg_target_t *target, es_cfg_result_t *res)
{
    const uint32_t tpm = target->ticks_per_ms;
    const uint32_t x = es_config_speed_index(es_config_cfg_global.speed_mbps);
    uint32_t prev = last_tx_entry();        /* ptx of the next TX entry */
    bool ok = true;
    uint32_t i;

    for (i = 0u; (i < es_config_cfg_global.sched_count) && ok; i++) {
        if ((es_config_cfg_store->entry[i].actions & (uint8_t)ES_CFG_ACT_TX) != 0u) {
            /* prev: a TX entry */
            const uint32_t v_p = es_config_cfg_store->entry[prev].vl_index;
            const uint32_t lmax_p = es_config_cfg_store->vl[v_p].lmax;
            const uint64_t need = es_config_ticks_up(target->t_ns(lmax_p, x), tpm);
            if ((uint64_t)es_config_ticks_between(i, prev, tpm) < need) {
                es_config_reject(res, ES_CFG_RULE_TX_SPACING, i, prev);
                ok = false;
            } else {
                prev = i;
            }
        }
    }
    return ok;
}

/* Rule group 9, entry spacing: each entry i in index order at least up(T(0)) ticks after the
 * entry pe(i) before it (cyclic: entry 0 against the last entry one period earlier, the only entry
 * against itself: D = P), whatever the actions; T(0) of the target at the speed index of the
 * table, taken once; 64-bit compare; detail i and pe(i). */
/* Implements: LLR-CFG-024.2 */
static bool check_entry_spacing(const es_cfg_target_t *target, es_cfg_result_t *res)
{
    const uint32_t tpm = target->ticks_per_ms;
    const uint32_t n = es_config_cfg_global.sched_count;
    const uint64_t need =
        es_config_ticks_up(target->t_ns(0u, es_config_speed_index(es_config_cfg_global.speed_mbps)),
                           tpm);
    bool ok = true;
    uint32_t i;

    for (i = 0u; (i < n) && ok; i++) {
        const uint32_t pe = (i > 0u) ? (i - 1u) : (n - 1u);
        if ((uint64_t)es_config_ticks_between(i, pe, tpm) < need) {
            es_config_reject(res, ES_CFG_RULE_ENTRY_SPACING, i, pe);
            ok = false;
        }
    }
    return ok;
}

/* Smallest room of the RX entries and G (rule group 9, after the spacing checks passed). */
typedef struct {
    uint64_t room;                      /* smallest room in ticks (below 2^30) */
    uint32_t index;                     /* lowest index of an RX entry with that room */
    uint32_t g_us;                      /* longest time in us from an RX entry to its next one */
} rx_rooms_t;

/* Index of the RX entry with the lowest index: the next RX entry of the RX entry with the highest
 * index (cyclic); sched_count without an RX entry. One backward loop of sched_count iterations. */
/* Implements: LLR-CFG-037, LLR-CFG-038 */
static uint32_t first_rx_entry(void)
{
    uint32_t first = es_config_cfg_global.sched_count;
    uint32_t i;

    for (i = es_config_cfg_global.sched_count; i > 0u; i--) {
        if ((es_config_cfg_store->entry[i - 1u].actions & (uint8_t)ES_CFG_ACT_RX) != 0u) {
            first = i - 1u;
        }
    }
    return first;
}

/* Rooms of the RX entries in one backward pass (the next RX entry nrx(i) of each RX entry i is the
 * RX entry seen last, starting with the first RX entry for the wrap): room(i) = D(nrx(i), i) -
 * n(i) x u0, n(i) the entries from i up to nrx(i), that one excluded (N for a single RX entry,
 * D = P), u0 = up(T(0)); after the entry spacing check passed, D(nrx(i), i) is the sum of the n(i)
 * gaps of at least u0 each, so the difference is 0 or more and below 2^30; n(i) x u0 below 2^52.
 * The smallest room with the lowest index of an RX entry that has it (a lower index replaces an
 * equal room), and G = the longest time in us from an RX entry to its next RX entry (128000 for a
 * single one; times in us before the conversion). first: the first RX entry (an RX entry
 * exists). */
/* Implements: LLR-CFG-037, LLR-CFG-038 */
static void rx_rooms(uint32_t first, uint64_t u0, uint32_t tpm, rx_rooms_t *rooms)
{
    const uint32_t n = es_config_cfg_global.sched_count;
    uint32_t nrx = first;               /* next RX entry of the entries below the loop index */
    uint32_t i;

    rooms->room = UINT64_MAX;
    rooms->index = first;
    rooms->g_us = 0u;
    for (i = n; i > 0u; i--) {
        const uint32_t e = i - 1u;
        if ((es_config_cfg_store->entry[e].actions & (uint8_t)ES_CFG_ACT_RX) != 0u) {
            /* us until es_config_convert_times() */
            const uint32_t te = es_config_cfg_store->entry[e].time_ticks;
            const uint32_t tn = es_config_cfg_store->entry[nrx].time_ticks;
            const uint32_t cnt = (nrx > e) ? (nrx - e) : ((nrx + n) - e);
            const uint32_t gap_us = (nrx > e) ? (tn - te) : ((tn + ES_CFG_PERIOD_US) - te);
            const uint64_t room =
                (uint64_t)es_config_ticks_between(nrx, e, tpm) - ((uint64_t)cnt * u0);
            if (room <= rooms->room) {
                rooms->room = room;
                rooms->index = e;
            }
            if (gap_us > rooms->g_us) {
                rooms->g_us = gap_us;
            }
            nrx = e;
        }
    }
}

/* True when the table has a receive VL. One loop of vl_count iterations. */
/* Implements: LLR-CFG-033, LLR-CFG-037 */
static bool has_rx_vl(void)
{
    bool rx = false;
    uint32_t v;

    for (v = 0u; v < es_config_cfg_global.vl_count; v++) {
        if (es_config_cfg_store->vl[v].dir == (uint8_t)ES_CFG_DIR_RX) {
            rx = true;
        }
    }
    return rx;
}

/* True when R(k) of the target at speed index x in ticks rounded up is lower than room. */
/* Implements: LLR-CFG-033, LLR-CFG-037 */
static bool rx_fits(const es_cfg_target_t *target, uint32_t k, uint32_t x, uint64_t room)
{
    return es_config_ticks_up(target->r_ns(k, x), target->ticks_per_ms) < room;
}

/* K search of the RX room check: the largest k from 1 to N_ring (target platform rx_ring_total)
 * with up(R(k)) below room over the whole range, 0 when none (N_ring calls of r_ns, k from 1);
 * *fit1 true when R(1) fits. */
/* Implements: LLR-CFG-033, LLR-CFG-037 */
static uint32_t rx_k(const es_cfg_target_t *target, uint32_t x, uint64_t room, bool *fit1)
{
    const uint32_t n_ring = target->platform.rx_ring_total;
    uint32_t k_fit = 0u;
    uint32_t i;

    *fit1 = false;
    for (i = 0u; i < n_ring; i++) {
        if (rx_fits(target, i + 1u, x, room)) {
            k_fit = i + 1u;
            if (i == 0u) {
                *fit1 = true;               /* R(1) fits */
            }
        }
    }
    return k_fit;
}

/* Rule group 9, RX room: no RX entry: reject (0xFFFF, 0). Else, with a receive VL: K = the largest
 * k from 1 to N_ring (target platform rx_ring_total) with up(R(k)) below the smallest room, over
 * the whole range (R need not be non-decreasing; N_ring calls of r_ns, k from 1: no overflow for
 * N_ring 0xFFFFFFFF); reject (r, 0) when N_ring is 0 or R(1) does not fit. Without a receive VL:
 * K = 0, reject (r, 0) when R(0) does not fit. r: the lowest index of an RX entry with the smallest
 * room. K is written into the decoded header (valid only after the last rule passed); G for the
 * load check into *g_us. */
/* Implements: LLR-CFG-033, LLR-CFG-037 */
static bool check_rx_room(const es_cfg_target_t *target, uint32_t *g_us, es_cfg_result_t *res)
{
    const uint32_t tpm = target->ticks_per_ms;
    const uint32_t x = es_config_speed_index(es_config_cfg_global.speed_mbps);
    const uint32_t first = first_rx_entry();
    bool ok = false;

    if (first == es_config_cfg_global.sched_count) {
        es_config_reject(res, ES_CFG_RULE_RX_ROOM, NO_RX_ENTRY, 0u);
    } else {
        rx_rooms_t rooms;
        rx_rooms(first, es_config_ticks_up(target->t_ns(0u, x), tpm), tpm, &rooms);
        *g_us = rooms.g_us;
        if (has_rx_vl()) {
            es_config_cfg_global.k = rx_k(target, x, rooms.room, &ok);
        } else {
            es_config_cfg_global.k = 0u;
            ok = rx_fits(target, 0u, x, rooms.room);
        }
        if (!ok) {
            es_config_reject(res, ES_CFG_RULE_RX_ROOM, rooms.index, 0u);
        }
    }
    return ok;
}

/* Rule group 9, RX load: the sum over the receive VLs of nets(v) x the frames in G (each network
 * bit of the VL once; at most 65534 x 2 x 128 < 2^25) not above K (decoded header k of the room
 * check); reject (0, 0). One loop of vl_count iterations. */
/* Implements: LLR-CFG-038 */
static bool check_rx_load(uint32_t g_us, es_cfg_result_t *res)
{
    uint32_t sum = 0u;
    uint32_t v;

    for (v = 0u; v < es_config_cfg_global.vl_count; v++) {
        const es_cfg_vl_t *vl = &es_config_cfg_store->vl[v];
        if (vl->dir == (uint8_t)ES_CFG_DIR_RX) {
            sum += es_config_nets_of(vl) * es_config_rx_frames_in(g_us, vl->bag_ms);
        }
    }
    return es_config_passed(res, (sum > es_config_cfg_global.k) ? ES_CFG_RULE_RX_LOAD :
                                                                  ES_CONFIG_RULE_PASS);
}

/* Receive port part of B (rule group 9, receive buffers): adds to *b for each receive port its
 * chains (queuing or SAP: queue_depth, sampling: 2) x frames(max_msg, its VL) and sets rx_msg of
 * vl_work[v] to the largest max_msg of the receive ports of VL v (cleared by the caller). False
 * when a frames() quotient is refused. One loop of port_count iterations. */
/* Implements: LLR-CFG-039 */
static bool rx_port_buffers(uint64_t *b)
{
    bool ok = true;
    uint32_t i;

    for (i = 0u; i < es_config_cfg_global.port_count; i++) {
        const es_cfg_port_t *p = &es_config_cfg_store->port[i];
        if (p->dir == (uint8_t)ES_CFG_DIR_RX) {
            const uint32_t chains = (p->mode == (uint8_t)ES_CFG_MODE_SAMPLING) ?
                                    SAMPLING_CHAINS : (uint32_t)p->queue_depth;
            es_cfg_vl_work_t *w = &es_config_cfg_store->vl_work[p->vl_index];
            uint32_t f = 0u;
            if (!es_config_msg_frames(p->max_msg, es_config_cfg_store->vl[p->vl_index].lmax, &f)) {
                ok = false;
            }
            *b += (uint64_t)chains * f;
            if (p->max_msg > w->rx_msg) {
                w->rx_msg = p->max_msg;
            }
        }
    }
    return ok;
}

/* Rule group 9, receive buffers: B = N_ring + for each receive port its chains x frames(max_msg,
 * its VL) (rx_port_buffers()) + for each receive VL with a receive port rx_slots x frames(the
 * largest max_msg of its receive ports, v); reject (0, 0) when 1536 x B is above target platform
 * rx_dma_bytes, or when a frames() quotient is refused. B below 2^42, 1536 x B below 2^53: 64
 * bits. vl_work[v].rx_msg: the largest max_msg of the receive ports of VL v (max_msg 1 or more
 * after rule group 7, 0: no receive port). One loop of vl_count iterations to clear it, the port
 * loop of rx_port_buffers() and one loop of vl_count iterations. */
/* Implements: LLR-CFG-039 */
static bool check_rx_buffers(const es_cfg_target_t *target, es_cfg_result_t *res)
{
    uint64_t b = target->platform.rx_ring_total;
    bool ok;
    uint32_t i;

    for (i = 0u; i < es_config_cfg_global.vl_count; i++) {
        es_config_cfg_store->vl_work[i].rx_msg = 0u;
    }
    ok = rx_port_buffers(&b);
    for (i = 0u; i < es_config_cfg_global.vl_count; i++) {
        const uint32_t rx_msg = es_config_cfg_store->vl_work[i].rx_msg;
        if (rx_msg != 0u) {
            uint32_t f = 0u;
            if (!es_config_msg_frames(rx_msg, es_config_cfg_store->vl[i].lmax, &f)) {
                ok = false;
            }
            b += (uint64_t)es_config_cfg_store->vl[i].rx_slots * f;
        }
    }
    if (((uint64_t)ES_CFG_RX_BUF_BYTES * b) > (uint64_t)target->platform.rx_dma_bytes) {
        ok = false;
    }
    return es_config_passed(res, ok ? ES_CONFIG_RULE_PASS : ES_CFG_RULE_RX_BUFFERS);
}

/* Rule group 9 in its order: TX spacing, entry spacing, RX room (K), RX load, receive buffers. */
/* Implements: LLR-CFG-014 */
bool es_config_check_board(const es_cfg_target_t *target, es_cfg_result_t *res)
{
    uint32_t g_us = 0u;                     /* G of the room check, for the load check */
    bool ok = check_tx_spacing(target, res);

    if (ok) {
        ok = check_entry_spacing(target, res);
    }
    if (ok) {
        ok = check_rx_room(target, &g_us, res);
    }
    if (ok) {
        ok = check_rx_load(g_us, res);
    }
    if (ok) {
        ok = check_rx_buffers(target, res);
    }
    return ok;
}

/* After the last rule passed: j_ns[n] = min(40000 + S_n, 500000) ns, S_n the sum over the transmit
 * VLs on network n (networks bit n) of (lmax + 20) x b, b the ns per byte of the speed field; S_n
 * at most 65534 x 1538 x 800 < 2^37: 64-bit sum, the result a 32-bit value. One loop of vl_count
 * iterations and one of the two networks. */
/* Implements: LLR-CFG-032 */
void es_config_derive_j(void)
{
    const uint64_t b = es_config_ns_per_byte(es_config_cfg_global.speed_mbps);
    uint64_t sum[ES_CFG_NETWORKS];
    uint32_t n;
    uint32_t v;

    for (n = 0u; n < ES_CFG_NETWORKS; n++) {
        sum[n] = 0u;
    }
    for (v = 0u; v < es_config_cfg_global.vl_count; v++) {
        const es_cfg_vl_t *vl = &es_config_cfg_store->vl[v];
        if (vl->dir == (uint8_t)ES_CFG_DIR_TX) {
            const uint64_t wire_ns = ((uint64_t)vl->lmax + WIRE_OVERHEAD_BYTES) * b;
            for (n = 0u; n < ES_CFG_NETWORKS; n++) {
                if (((uint32_t)vl->networks & (1u << n)) != 0u) {
                    sum[n] += wire_ns;
                }
            }
        }
    }
    for (n = 0u; n < ES_CFG_NETWORKS; n++) {
        const uint64_t j = J_BASE_NS + sum[n];
        es_config_cfg_global.j_ns[n] = (j > J_CAP_NS) ? J_CAP_NS : (uint32_t)j;
    }
}
