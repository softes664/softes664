/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Main loop of the TX core (es_main, thread level L3).
 *
 * After start-up (es_start.h) the ES owns the thread level: es_main() runs forever a loop that
 * stores the liveness stamp (read by the RX level, es_live), stops each network the schedule level
 * marked lost and then marks it stopped (the schedule level then releases its pieces), shows the
 * running indication, and calls the application entry point es_app_entry(). The largest
 * application step (stamp to stamp) is kept. The restart flag (set at start-up after a reset during
 * operation) is cleared by es_main_restart_ack().
 *
 * Levels: es_main(), es_main_restart_ack() and the start-up functions at the thread level;
 * es_main_stamp() and es_main_stopped() are read at the RX and schedule levels. Each word has one
 * writer level, the thread level.
 */
#ifndef CORE_ES_MAIN_H
#define CORE_ES_MAIN_H

#include <stdbool.h>
#include <stdint.h>
#include "netif.h"

/*
 * Application entry point, defined by the application: called by es_main() once per loop pass at
 * the thread level; it does one application step and returns (within 128 ms of the previous
 * return, or the RX level stops the ES: accident stop, reset by the watchdog).
 */
void es_app_entry(void);

/*
 * Initial state (thread level, start-up, before the first netif_start()): no network marked
 * stopped, largest step 0, stop counts 0. Leaves the restart flag unchanged.
 */
void es_main_init(void);

/* Restart flag (thread level): set when restarted is true, else clear. Called at start-up only. */
void es_main_set_restart(bool restarted);

/* Store the counter value as the liveness stamp (one aligned 32-bit store). Thread level. */
void es_main_stamp_set(void);

/* The last liveness stamp. Callable at any level. Side effects: none. */
uint32_t es_main_stamp(void);

/* Networks marked stopped by the main loop: bit n for network n. Any level. Side effects: none. */
uint32_t es_main_stopped(void);

/* Largest application step since start-up in ticks. Any level. Side effects: none. */
uint32_t es_main_largest_step(void);

/* netif_stop() calls on network net that did not return NETIF_RC_OK (0 for net not below
 * NETIF_COUNT). Any level. Side effects: none. */
uint32_t es_main_stop_count(netif_id_t net);

/* True while the restart flag is set. Any level. Side effects: none. */
bool es_main_restarted(void);

/*
 * Restart acknowledge of the application (port API, thread level): clears the restart flag, so the
 * indication changes from RESTARTED to RUNNING (DEGRADED stays).
 */
void es_main_restart_ack(void);

/* Main loop (thread level, after a successful es_start()). Does not return. */
void es_main(void);

#endif /* CORE_ES_MAIN_H */
