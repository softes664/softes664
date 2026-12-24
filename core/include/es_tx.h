/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Frame start of a TX entry (es_tx, schedule level L1). The entry: es_tx_entry() below.
 *
 * A started frame has one of two outcomes; the VL starts no other frame before it is known. Any
 * result but "not taken" on a network that started it: the frame was sent or possibly sent, it is
 * finished and never sent again. "Not taken" on every network that started it: it was certainly
 * not sent, its message (or a newer sampling message) goes at a later entry as a new frame with the
 * same sequence number.
 *
 * Levels: es_tx_entry() runs only within a run of es_sched_handler(), once per run; es_tx_lose()
 * at that level and at the thread level at start-up before the first schedule entry is armed;
 * es_tx_init() at the thread level at start-up; es_tx_lost(), es_tx_degraded(), es_tx_counts() and
 * es_tx_vl_counts() at any level. Every word of this module is written at one level only (the
 * schedule level, or the start-up before the schedule runs).
 */
#ifndef CORE_ES_TX_H
#define CORE_ES_TX_H

#include <stdbool.h>
#include <stdint.h>
#include "count64.h"
#include "es_storage.h"
#include "netif.h"

/* Counts of one network (64 bits, count64.h, from start-up; read through count64_read()). */
typedef struct {
    count64_t spacing;                   /* starts skipped by gate (A) */
    count64_t late;                      /* starts refused late (TX_LATE, gate (B)) */
    count64_t held;                      /* previous frame held (TX_HELD) */
    count64_t unavailable;               /* not ready, or network lost */
    count64_t refused;                   /* start refused with another code */
    count64_t not_sent;                  /* frames started and dropped unsent (netif dropped) */
    count64_t tx_errors;                 /* frames released with a transmit error */
    count64_t lost;                      /* lost events */
} es_tx_net_counts_t;

/* Counts of es_tx per network, readable by the health readout (per VL: es_tx_vl_counts()). */
typedef struct {
    es_tx_net_counts_t net[NETIF_COUNT];
} es_tx_counts_t;

/*
 * Initial state (thread level, start-up, before the first netif_start()): every sequence number 0,
 * every round robin at sub-VL 0, no frame taken or in flight, no network lost, the degraded flag
 * clear, every count 0.
 */
void es_tx_init(void);

/*
 * Frame start of the TX entry of table VL vl_index (schedule level, once per run of
 * es_sched_handler()). Nothing while an accident stop is latched or for a VL that is not a transmit
 * VL of the table. When no sub-VL of the VL has a ready frame or a frame of the VL is in flight:
 * only the checks of its networks (results of their previous frames), no start and no skip counted.
 * Constant time: at most one check and one start per network of the VL and sub_vl_count ready
 * looks.
 *
 * At each TX entry of a transmit VL the schedule handler (es_sched.h) calls es_tx_entry(): it
 * checks each network of the VL (network A first) by the gates (A) spacing and (C) previous
 * frame, takes the next ready frame of the sub-VLs of the VL in round robin order (es_txport.h),
 * and attempts its start once on each network that passed, with the sequence number byte written
 * right before and the gate (B) deadline in netif_tx_start(). The link of a network has no effect:
 * a frame started without one is released by its controller and so counts as sent.
 */
void es_tx_entry(uint32_t vl_index);

/*
 * Mark network net lost until the next board reset (when not lost yet): lost count plus one, the
 * degraded flag set, a frame in flight with its result on net open finished as possibly sent
 * (marked sent, counted uncertain, sequence number and round robin moved on; not sent again), then
 * es_accident_nets_lost() with the lost networks. The body of the frame net holds stays taken until
 * es_sched releases it. Nothing for net not below NETIF_COUNT or a network already lost. Constant
 * time.
 */
void es_tx_lose(netif_id_t net);

/* Lost networks: bit n set for each network n marked lost. Side effects: none. */
uint32_t es_tx_lost(void);

/*
 * Set the degraded flag (kept until the next board reset): schedule level, and the thread level at
 * start-up before the first schedule entry is armed. Constant time.
 */
void es_tx_set_degraded(void);

/* True when the degraded flag is set. Side effects: none. */
bool es_tx_degraded(void);

/*
 * The counts of es_tx per network (written only at the schedule level, and cleared at start-up). A
 * reader at a lower level reads each count through count64_read(). Side effects: none.
 */
const volatile es_tx_counts_t *es_tx_counts(void);

/*
 * The counts of table VL vl_index (es_storage.h; those of a receive VL stay 0), or NULL for an
 * index not below vl_count of the checked table of es_tx_init() (any index before it or without
 * one). Written and read as the counts of es_tx_counts(). Constant time. Side effects: none.
 */
const volatile es_tx_vl_counts_t *es_tx_vl_counts(uint32_t vl_index);

#endif /* CORE_ES_TX_H */
