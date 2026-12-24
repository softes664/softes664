/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Main loop of the TX core (es_main.h). Host-tested: tests/core/test_es_main.c.
 *
 * Each pass: liveness stamp (one 32-bit store) and, after a return of es_app_entry(), the largest
 * step; netif_stop() of each network the schedule level marked lost and not yet stopped, then its
 * stopped mark; the running indication; es_app_entry(). No link is read: transmission does not
 * depend on it.
 *
 * Shared words: every word of this module is written at the thread level only. emain_stamp is read
 * by the RX level (es_live), emain_stopped by the schedule level (es_sched); both volatile, each
 * written by one aligned 32-bit store. The lost marks and the degraded flag are es_tx words
 * (schedule level), read here.
 */
#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "es_main.h"
#include "es_tx.h"
#include "netif.h"

#define MAIN_COUNT_MAX  0xFFFFFFFFu

static volatile uint32_t emain_stamp;     /* liveness stamp */
static volatile uint32_t emain_stopped;   /* bit n: lost network n stopped */
static volatile uint32_t emain_restart;   /* 1: restarted, not acknowledged */
static volatile uint32_t emain_largest;   /* largest application step, ticks */
static volatile uint32_t emain_stop_count[NETIF_COUNT];

/* Implements: LLR-TX-054, LLR-TX-055 */
void es_main_init(void)
{
    netif_id_t n;

    emain_stopped = 0u;
    emain_largest = 0u;
    for (n = 0u; n < NETIF_COUNT; n++) {
        emain_stop_count[n] = 0u;
    }
}

/* Implements: LLR-TX-057 */
void es_main_set_restart(bool restarted)
{
    if (restarted) {
        emain_restart = 1u;
    } else {
        emain_restart = 0u;
    }
}

/* Implements: LLR-TX-052 */
void es_main_stamp_set(void)
{
    emain_stamp = board_time_now();
}

/* Implements: LLR-TX-052 */
uint32_t es_main_stamp(void)
{
    return emain_stamp;
}

/* Implements: LLR-TX-054 */
uint32_t es_main_stopped(void)
{
    return emain_stopped;
}

/* Implements: LLR-TX-055 */
uint32_t es_main_largest_step(void)
{
    return emain_largest;
}

/* Implements: LLR-TX-054 */
uint32_t es_main_stop_count(netif_id_t net)
{
    return (net < NETIF_COUNT) ? emain_stop_count[net] : 0u;
}

/* Implements: LLR-TX-056, LLR-TX-057 */
bool es_main_restarted(void)
{
    return emain_restart != 0u;
}

/* Implements: LLR-TX-057 */
void es_main_restart_ack(void)
{
    emain_restart = 0u;
}

/* Liveness stamp; after a return of es_app_entry() (returned) the step to the previous stamp
 * enters the largest step. */
/* Implements: LLR-TX-052, LLR-TX-055 */
static void emain_stamp_pass(bool returned)
{
    const uint32_t now = board_time_now();
    const uint32_t step = now - emain_stamp;

    if (returned && (step > emain_largest)) {
        emain_largest = step;
    }
    emain_stamp = now;
}

/* Stop of the lost networks not yet stopped, then their stopped mark. */
/* Implements: LLR-TX-054 */
static void emain_networks(void)
{
    const uint32_t lost = es_tx_lost();
    netif_id_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        const uint32_t bit = (uint32_t)1u << n;

        if (((lost & bit) != 0u) && ((emain_stopped & bit) == 0u)) {
            if ((netif_stop(n) != NETIF_RC_OK) && (emain_stop_count[n] != MAIN_COUNT_MAX)) {
                emain_stop_count[n] = emain_stop_count[n] + 1u;
            }
            emain_stopped = emain_stopped | bit;
        }
    }
}

/* Running indication: DEGRADED, else RESTARTED, else RUNNING. */
/* Implements: LLR-TX-056 */
static void emain_indicate(void)
{
    board_ind_t state = BOARD_IND_RUNNING;

    if (es_tx_degraded()) {
        state = BOARD_IND_DEGRADED;
    } else if (emain_restart != 0u) {
        state = BOARD_IND_RESTARTED;
    } else {
        /* running */
    }
    board_indicate(state, 0, 0u);
}

/* Implements: LLR-TX-052 */
void es_main(void)
{
    bool returned = false;

    /* Exception (unbounded loop): main loop of LLR-TX-052, runs until reset; its liveness is
     * checked by es_live (LLR-TX-051), a stale stamp stops the ES and the watchdog resets it. */
    for (;;) {
        emain_stamp_pass(returned);
        emain_networks();
        emain_indicate();
        es_app_entry();
        returned = true;
    }
}
