/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Schedule handler of the TX core (es_sched, schedule level L1).
 *
 * es_sched_handler() (the entry point the board calls, board.h) handles one schedule entry per run
 * and calls the frame start of a TX entry (es_tx.h) for it. This header gives the values of the
 * entry being handled and of the networks that es_tx reads and keeps: the scheduled time of the
 * current entry, the lateness bound Lb per network and the kept last start per network (gate (A)).
 * es_sched_time(), es_sched_lb(), es_sched_last_start() and es_sched_keep_start() run at the
 * schedule level only (within a run of es_sched_handler()); es_sched_init() and es_sched_begin() at
 * the thread level at start-up before the first schedule entry is armed; es_sched_le() and
 * es_sched_counts() at any level. The words behind them are written only at the schedule level
 * (and by the two start-up functions).
 * Times are ticks of board_time_now(); a difference a - b is taken modulo 2^32 as a signed 32-bit
 * value.
 */
#ifndef CORE_ES_SCHED_H
#define CORE_ES_SCHED_H

#include <stdbool.h>
#include <stdint.h>
#include "count64.h"
#include "netif.h"

/*
 * Scheduled time of the current entry (the entry being handled by this run): the period base plus
 * the converted time of the entry, modulo 2^32. Side effects: none.
 */
uint32_t es_sched_time(void);

/*
 * Lateness bound Lb(net) in ticks, computed once at start-up: J - V of network net rounded down to
 * ticks, or -1 when J is not above V (every start late). 0 for net not below NETIF_COUNT.
 * Side effects: none.
 */
int32_t es_sched_lb(netif_id_t net);

/*
 * Kept last start of network net: when one is kept, writes its start reference to *t_ref and
 * up(f(lmax)) of its VL in ticks (f(x): board_tx_frame_ns()) to *span and returns true; else
 * returns false and writes nothing (also for net not below NETIF_COUNT or a NULL pointer). Side
 * effects: none.
 */
bool es_sched_last_start(netif_id_t net, uint32_t *t_ref, uint32_t *span);

/*
 * Keep the accepted start of a frame of table VL vl_index on network net with start reference t_ref
 * as the last start of net (replacing the one kept before). Nothing for net not below NETIF_COUNT
 * or vl_index not a VL of the table. Constant time.
 */
void es_sched_keep_start(netif_id_t net, uint32_t t_ref, uint32_t vl_index);

/* Counts of the schedule handler (from start-up, written only at the schedule level): five
 * monitoring counts of 64 bits (count64.h, read through count64_read()) and the consecutive late
 * count, a control value of the late reaction (uint32_t, one 32-bit word). */
typedef struct {
    count64_t late;                      /* late entries */
    count64_t repeated_late;             /* runs of late_m consecutive late entries */
    count64_t arm_late;                  /* arms of the next entry that returned
                                            BOARD_RC_SCHED_LATE */
    count64_t spurious;                  /* spurious calls */
    count64_t overrun;                   /* runs that ended at or after the time they armed */
    uint32_t consecutive;                /* consecutive late entries (saturating at 255) */
} es_sched_counts_t;

/*
 * Initial state (thread level, start-up, after the table check and before es_sched_begin()):
 * computes Lb per network, Le and up(f(lmax)) per VL from the checked table and the board timing
 * functions, sets every count to 0, no kept last start and no lost network released; the handler
 * does nothing until es_sched_begin(). With invalid tables the handler stays inactive.
 */
void es_sched_init(void);

/*
 * Period start (thread level, start-up, last step before entry 0 is armed): the period base is
 * base, entry 0 the current entry and the handler active. Returns the scheduled time of entry 0
 * (base + its converted time). The caller arms it (board_sched_arm()).
 */
uint32_t es_sched_begin(uint32_t base);

/* Late entry bound Le in ticks (-1: every entry late), valid after es_sched_init(). Side effects:
 * none. */
int32_t es_sched_le(void);

/* The counts of es_sched (written only at the schedule level). Side effects: none. */
const volatile es_sched_counts_t *es_sched_counts(void);

#endif /* CORE_ES_SCHED_H */
