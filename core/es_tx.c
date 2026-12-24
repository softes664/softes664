/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Frame start of a TX entry (es_tx.h; ARINC 664 P7-1 3.2.6.1, 3.3.1.3). Host-tested:
 * tests/core/test_es_tx.c.
 *
 * An entry: checks per network (lost, gate (A) spacing to the last start, gate (C) result of the
 * frame before), selection of the next ready frame, starts with the gate (B) deadline. A started
 * frame is in flight, and its VL starts no other, until its outcome: sent or possibly sent, it is
 * finished and never sent again; not taken by any network that started it, its message, the round
 * robin and the sequence number stay as they are for a later entry.
 *
 * Shared words: every word of this module is written at the schedule level only, or by
 * es_tx_init()/es_tx_lose()/es_tx_set_degraded() at the thread level at start-up before the first
 * schedule entry is armed. lost_nets, degraded and the counts are read at other levels (volatile; a
 * count through count64_read()). No runtime division; loops bounded by NETIF_COUNT and the sub-VL
 * count (at most 4). Constant time per entry: at most one check, one result and one start per
 * network and one ready look per sub-VL.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "count64.h"
#include "es_accident.h"
#include "es_config.h"
#include "es_sched.h"
#include "es_storage.h"
#include "es_tx.h"
#include "es_txport.h"
#include "netif.h"

#define TX_NONE        0xFFFFFFFFu       /* no sub-VL, no VL */
#define TX_SN_LAST     255u              /* sequence number after which 1 follows */
#define TX_HALF_RANGE  0x80000000u       /* a tick difference at or above it is negative */

/* Result of a network for the frame it holds (flight_result()). */
#define RESULT_NOT_TAKEN   0u            /* certainly not sent by this network */
#define RESULT_LEFT        1u            /* left, with or without a transmit error */
#define RESULT_UNCERTAIN   2u            /* no certain result: possibly sent */

/* Result of the checks of one network at an entry (check_net()). */
#define CHECK_PASS         0u            /* the start may go on */
#define CHECK_NOT_VL       1u            /* not a network of the VL */
#define CHECK_SPACING      2u            /* gate (A) */
#define CHECK_UNAVAILABLE  3u            /* lost before this entry, or not ready */
#define CHECK_REFUSED      4u            /* a code of gate (C) not expected */
#define CHECK_LOST         5u            /* lost at this check (counted there) */

static volatile es_tx_counts_t tx_counts;
/* Arrays of the storage of the board (es_storage.h), index table VL, taken by es_tx_init() and used
 * only below tx_vl_count, which is 0 without a passed table. */
static es_tx_vl_state_t *vl_state;
static volatile es_tx_vl_counts_t *vl_counts;
static uint32_t tx_vl_count;             /* VLs of the table */
static uint32_t taken_vl[NETIF_COUNT];   /* table VL of the frame taken by the network (started,
                                          * left state not collected), else TX_NONE */
static volatile uint32_t lost_nets;      /* bit n: network n lost */
static volatile uint32_t degraded;       /* 1: degraded until the next board reset */

/* Sub-VL after s of a VL with subs sub-VLs. */
/* Implements: LLR-TX-011 */
static uint32_t sub_next(uint32_t s, uint32_t subs)
{
    return ((s + 1u) < subs) ? (s + 1u) : 0u;
}

/* Implements: LLR-TX-011, LLR-TX-020, LLR-TX-022, LLR-TX-026, LLR-TX-029, LLR-TX-067 */
void es_tx_init(void)
{
    const es_cfg_global_t *g = es_config_global();
    uint32_t i;
    uint32_t n;

    tx_vl_count = 0u;
    if (g != NULL) {
        const es_storage_t *store = board_storage();

        vl_state = store->tx_vl;
        vl_counts = store->tx_vl_counts;
        tx_vl_count = g->vl_count;
    }
    for (i = 0u; i < tx_vl_count; i++) {
        vl_state[i].sn = 0u;
        vl_state[i].rr = (uint8_t)(ES_CFG_SUB_VL_MAX - 1u);    /* sub-VL 0 is next */
        vl_state[i].body_id = ES_TXPORT_NONE;
        vl_state[i].nets = 0u;
        vl_state[i].sub = 0u;
        count64_clear(&vl_counts[i].not_started);
        count64_clear(&vl_counts[i].uncertain);
        for (n = 0u; n < NETIF_COUNT; n++) {
            count64_clear(&vl_counts[i].not_sent[n]);
            count64_clear(&vl_counts[i].skipped[n]);
        }
    }
    for (n = 0u; n < NETIF_COUNT; n++) {
        count64_clear(&tx_counts.net[n].spacing);
        count64_clear(&tx_counts.net[n].late);
        count64_clear(&tx_counts.net[n].held);
        count64_clear(&tx_counts.net[n].unavailable);
        count64_clear(&tx_counts.net[n].refused);
        count64_clear(&tx_counts.net[n].not_sent);
        count64_clear(&tx_counts.net[n].tx_errors);
        count64_clear(&tx_counts.net[n].lost);
        taken_vl[n] = TX_NONE;
    }
    lost_nets = 0u;
    degraded = 0u;
}

/* The frame of VL v in flight was or may have been on a wire: finished, once per frame, as its
 * record closes here. */
/* Implements: LLR-TX-067 */
static void finish_frame(uint32_t v)
{
    vl_state[v].sn = (vl_state[v].sn == (uint8_t)TX_SN_LAST) ? 1u : (uint8_t)(vl_state[v].sn + 1u);
    vl_state[v].rr = vl_state[v].sub;
    vl_state[v].nets = 0u;
    es_txport_sent(v, vl_state[v].sub, vl_state[v].body_id);
}

/* Result (RESULT_*) on network n of the frame n holds: left and uncertain finish it, uncertain also
 * counted for its VL; not taken closes n. Nothing when an earlier result has already ended the
 * flight of that frame. Before the release of its body and before n is reported lost. */
/* Implements: LLR-TX-029, LLR-TX-067 */
static void flight_result(netif_id_t n, uint32_t result)
{
    uint32_t v = taken_vl[n];
    uint32_t bit = (uint32_t)1u << n;

    if ((v < tx_vl_count) && ((vl_state[v].nets & bit) != 0u)) {
        if (result != RESULT_NOT_TAKEN) {
            if (result == RESULT_UNCERTAIN) {
                count64_inc(&vl_counts[v].uncertain);
            }
            finish_frame(v);
        } else {
            vl_state[v].nets = (uint8_t)(vl_state[v].nets & ~bit);
            if (vl_state[v].nets == 0u) {
                es_txport_flight(v, vl_state[v].sub, false);
            }
        }
    }
}

/* Implements: LLR-TX-022, LLR-TX-067 */
void es_tx_lose(netif_id_t net)
{
    if (net < NETIF_COUNT) {
        uint32_t bit = (uint32_t)1u << net;

        if ((lost_nets & bit) == 0u) {
            lost_nets = lost_nets | bit;
            count64_inc(&tx_counts.net[net].lost);
            degraded = 1u;
            flight_result(net, RESULT_UNCERTAIN);
            es_accident_nets_lost(lost_nets);
        }
    }
}

/* Implements: LLR-TX-013, LLR-TX-022 */
uint32_t es_tx_lost(void)
{
    return lost_nets;
}

/* Implements: LLR-TX-022 */
void es_tx_set_degraded(void)
{
    degraded = 1u;
}

/* Implements: LLR-TX-022 */
bool es_tx_degraded(void)
{
    return degraded != 0u;
}

/* Implements: LLR-TX-026 */
const volatile es_tx_counts_t *es_tx_counts(void)
{
    return &tx_counts;
}

/* Implements: LLR-TX-029, LLR-TX-073 */
const volatile es_tx_vl_counts_t *es_tx_vl_counts(uint32_t vl_index)
{
    return (vl_index < tx_vl_count) ? &vl_counts[vl_index] : NULL;
}

/* Next ready frame of VL vl_index in round robin order after the sub-VL of the last finished one:
 * its sub-VL, TX_NONE when no sub-VL has one (*f then not valid). */
/* Implements: LLR-TX-011 */
static uint32_t select_frame(uint32_t vl_index, uint32_t subs, es_txport_frame_t *f)
{
    uint32_t s = sub_next(vl_state[vl_index].rr, subs);
    uint32_t found = TX_NONE;
    uint32_t k;

    for (k = 0u; (k < subs) && (found == TX_NONE); k++) {
        if (es_txport_ready(vl_index, s, f)) {
            found = s;
        } else {
            s = sub_next(s, subs);
        }
    }
    return found;
}

/* Gate (A) on network n: true when the last start on n is up(f(lmax)) back (es_sched), or none is
 * kept. The counter is read before the other checks of n. */
/* Implements: LLR-TX-014 */
static bool spacing_ok(netif_id_t n)
{
    uint32_t now = board_time_now();
    uint32_t t_ref = 0u;
    uint32_t span = 0u;
    bool kept = es_sched_last_start(n, &t_ref, &span);
    uint32_t d = now - t_ref;

    /* signed difference below span: negative (d at or above 2^31) or below span */
    return (!kept) || ((d < TX_HALF_RANGE) && (d >= span));
}

/* First OK or TX_FAILED of the left state after a start on n: release its body; TX_FAILED
 * counted. */
/* Implements: LLR-TX-016 */
static void collect(netif_id_t n, bool failed)
{
    if (taken_vl[n] != TX_NONE) {
        taken_vl[n] = TX_NONE;
        es_txport_release(n);
        if (failed) {
            count64_inc(&tx_counts.net[n].tx_errors);
        }
    }
}

/* A frame held in the controller (counted held) or a bus error halt on n: n lost. */
/* Implements: LLR-TX-022, LLR-TX-026 */
static void lose_on(netif_id_t n, int32_t rc)
{
    if (rc == NETIF_RC_TX_HELD) {
        count64_inc(&tx_counts.net[n].held);
    }
    es_tx_lose(n);
}

/* Gate (C) on network n and the result of the frame n holds: only NETIF_RC_TX_NOT_TAKEN proves that
 * it was never on the wire. A code the LLR does not name (not expected for a valid network) refuses
 * the start. */
/* Implements: LLR-TX-015, LLR-TX-016, LLR-TX-022, LLR-TX-067 */
static uint32_t gate_left(netif_id_t n)
{
    int32_t rc = netif_tx_left(n);
    uint32_t check = CHECK_PASS;

    if ((rc == NETIF_RC_OK) || (rc == NETIF_RC_TX_FAILED)) {
        flight_result(n, RESULT_LEFT);
        collect(n, rc == NETIF_RC_TX_FAILED);
    } else if (rc == NETIF_RC_TX_NOT_TAKEN) {
        flight_result(n, RESULT_NOT_TAKEN);      /* the start replaces the frame */
    } else {
        flight_result(n, RESULT_UNCERTAIN);
        if ((rc == NETIF_RC_TX_HELD) || (rc == NETIF_RC_HW_ERROR)) {
            lose_on(n, rc);
            check = CHECK_LOST;
        } else if (rc == NETIF_RC_NOT_READY) {
            check = CHECK_UNAVAILABLE;
        } else {
            check = CHECK_REFUSED;
        }
    }
    return check;
}

/* Checks of network n before the selection: lost (no netif call), gate (A), gate (C). */
/* Implements: LLR-TX-012, LLR-TX-013, LLR-TX-014 */
static uint32_t check_net(netif_id_t n)
{
    uint32_t check;

    if ((lost_nets & ((uint32_t)1u << n)) != 0u) {
        check = CHECK_UNAVAILABLE;
    } else if (!spacing_ok(n)) {
        check = CHECK_SPACING;
    } else {
        check = gate_left(n);
    }
    return check;
}

/* The entry has a frame and the checks skip its start on n: counted by their result. */
/* Implements: LLR-TX-013, LLR-TX-014, LLR-TX-015 */
static void skip_count(netif_id_t n, uint32_t check)
{
    if (check == CHECK_SPACING) {
        count64_inc(&tx_counts.net[n].spacing);
    } else if (check == CHECK_UNAVAILABLE) {
        count64_inc(&tx_counts.net[n].unavailable);
    } else if (check == CHECK_REFUSED) {
        count64_inc(&tx_counts.net[n].refused);
    } else {
        /* lost at this check: counted there */
    }
}

/* The frame taken by n was dropped unsent by the start: counted for n and its VL, body released. */
/* Implements: LLR-TX-028 */
static void drop_taken(netif_id_t n)
{
    uint32_t v = taken_vl[n];

    count64_inc(&tx_counts.net[n].not_sent);
    if (v < tx_vl_count) {
        count64_inc(&vl_counts[v].not_sent[n]);
    }
    taken_vl[n] = TX_NONE;
    es_txport_release(n);
}

/* Result of the start on n: true when started. */
/* Implements: LLR-TX-019, LLR-TX-022 */
static bool start_result(netif_id_t n, uint32_t vl_index, const es_txport_frame_t *f, int32_t rc,
                         uint32_t t_ref)
{
    bool started = false;

    if (rc == NETIF_RC_OK) {
        es_txport_take(n, f->body_id);
        taken_vl[n] = vl_index;
        es_sched_keep_start(n, t_ref, vl_index);
        started = true;
    } else if (rc == NETIF_RC_TX_LATE) {
        count64_inc(&tx_counts.net[n].late);
    } else if (rc == NETIF_RC_NOT_READY) {
        count64_inc(&tx_counts.net[n].unavailable);
    } else if ((rc == NETIF_RC_TX_HELD) || (rc == NETIF_RC_HW_ERROR)) {
        lose_on(n, rc);
    } else {
        count64_inc(&tx_counts.net[n].refused);
    }
    return started;
}

/* SN byte, start with the gate (B) deadline, dropped report, result: true when started. Without
 * an SN piece (no layout) nothing is started and the start counts as refused. */
/* Implements: LLR-TX-017, LLR-TX-018, LLR-TX-025, LLR-TX-028 */
static bool start_on(netif_id_t n, uint32_t vl_index, const es_txport_frame_t *f)
{
    uint8_t *sn = netif_tx_sn(f->frame.vl, n);
    bool started = false;

    if (sn == NULL) {
        count64_inc(&tx_counts.net[n].refused);
    } else {
        uint32_t deadline;
        uint32_t t_ref = 0u;
        uint32_t dropped = 0u;
        int32_t rc;

        *sn = vl_state[vl_index].sn;
        deadline = es_sched_time() + (uint32_t)es_sched_lb(n);
        rc = netif_tx_start(n, &f->frame, deadline, &t_ref, &dropped);
        if ((rc != NETIF_RC_BAD_NET) && (rc != NETIF_RC_NOT_CONFIGURED) &&
            (rc != NETIF_RC_BAD_ARG) && (dropped == 1u)) {
            drop_taken(n);
        }
        started = start_result(n, vl_index, f, rc, t_ref);
    }
    return started;
}

/* The frame of the entry on network n with the result check of its checks: true when started; a
 * skip or refusal counted for the VL. */
/* Implements: LLR-TX-012, LLR-TX-025, LLR-TX-029 */
static bool attempt(netif_id_t n, uint32_t vl_index, const es_txport_frame_t *f, uint32_t check)
{
    bool started = false;

    if (check == CHECK_PASS) {
        started = start_on(n, vl_index, f);
    } else {
        skip_count(n, check);
    }
    if (!started) {
        count64_inc(&vl_counts[vl_index].skipped[n]);
    }
    return started;
}

/* After the attempts of the frame with body body_id of sub-VL s, started on the networks nets: the
 * frame in flight, reported to es_txport; with none the VL counts it not started. The ready frame,
 * the round robin and the SN do not change. */
/* Implements: LLR-TX-020, LLR-TX-029 */
static void flight_begin(uint32_t vl_index, uint32_t s, uint32_t body_id, uint32_t nets)
{
    if (nets != 0u) {
        vl_state[vl_index].body_id = body_id;
        vl_state[vl_index].nets = (uint8_t)nets;
        vl_state[vl_index].sub = (uint8_t)s;
        es_txport_flight(vl_index, s, true);
    } else {
        count64_inc(&vl_counts[vl_index].not_started);
    }
}

/* Attempts of the frame of the entry on the networks of the VL, A first; check: the results of
 * their checks. Bit n of the return value set for each network that started it. */
/* Implements: LLR-TX-012, LLR-TX-025 */
static uint32_t start_on_nets(uint32_t vl_index, const es_txport_frame_t *f, const uint32_t *check)
{
    uint32_t nets = 0u;
    netif_id_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        if ((check[n] != CHECK_NOT_VL) && attempt(n, vl_index, f, check[n])) {
            nets |= (uint32_t)1u << n;
        }
    }
    return nets;
}

/* The transmit VL vl_index of the table with a valid sub-VL count, else NULL. */
/* Implements: LLR-TX-011 */
static const es_cfg_vl_t *tx_vl(uint32_t vl_index)
{
    const es_cfg_vl_t *v = (vl_index < tx_vl_count) ? es_config_vl(vl_index) : NULL;

    if ((v != NULL) && ((v->dir != (uint8_t)ES_CFG_DIR_TX) || (v->sub_vl_count < 1u) ||
                        (v->sub_vl_count > (uint8_t)ES_CFG_SUB_VL_MAX))) {
        v = NULL;
    }
    return v;
}

/* Implements: LLR-TX-011, LLR-TX-012, LLR-TX-020 */
void es_tx_entry(uint32_t vl_index)
{
    const es_cfg_vl_t *v = tx_vl(vl_index);

    if ((!es_accident_latched()) && (v != NULL)) {
        es_txport_frame_t f = { { 0u, 0u, 0u }, 0u };
        uint32_t s = TX_NONE;
        uint32_t check[NETIF_COUNT];
        netif_id_t n;

        for (n = 0u; n < NETIF_COUNT; n++) {
            check[n] = ((((uint32_t)v->networks >> n) & 1u) != 0u) ? check_net(n) : CHECK_NOT_VL;
        }
        if (vl_state[vl_index].nets == 0u) {
            s = select_frame(vl_index, v->sub_vl_count, &f);
        }
        if (s != TX_NONE) {
            flight_begin(vl_index, s, f.body_id, start_on_nets(vl_index, &f, check));
        }
    }
}
