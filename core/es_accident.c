/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Accident stop and accident count of the TX core (es_accident; interface and levels:
 * es_accident.h). Host-tested: tests/core/test_es_accident.c.
 *
 * Shared words (one writer level per word, no masking): latch_sched is written only by the schedule
 * level, latch_rx only by the RX level; the one exception is the start-up, which clears both words
 * before the first schedule entry is armed. Both are read at every level. accident_count and tx_nets
 * are written only at the thread level at start-up, before the first schedule entry is armed, and
 * only read afterwards.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "es_accident.h"
#include "es_config.h"

#define ACC_COUNT_MAX  0xFFFFFFFFu       /* accident count saturates at the largest 32-bit value */

static volatile uint32_t latch_sched;    /* 1: stopped at the schedule level */
static volatile uint32_t latch_rx;       /* 1: stopped at the RX level */
static uint32_t accident_count;          /* accident count of this start-up */
static uint32_t tx_nets;                 /* networks (bit n) that carry a transmit VL */

/* Implements: LLR-TX-050, LLR-TX-066 */
void es_accident_init(void)
{
    const es_cfg_global_t *g = es_config_global();
    uint32_t nets = 0u;

    latch_sched = 0u;
    latch_rx = 0u;
    if (g != NULL) {
        uint32_t i;

        for (i = 0u; i < g->vl_count; i++) {
            const es_cfg_vl_t *v = es_config_vl(i);

            if ((v != NULL) && (v->dir == (uint8_t)ES_CFG_DIR_TX)) {
                nets |= (uint32_t)v->networks;
            }
        }
    }
    tx_nets = nets;
}

/* Implements: LLR-TX-059 */
uint32_t es_accident_start(uint32_t accident_limit, uint32_t *reason)
{
    uint32_t r = 0u;
    uint32_t c = 0u;
    uint32_t count;

    board_reset_info_get(&r, &c);
    if (r == (uint32_t)ES_ACCIDENT_REASON_NONE) {
        count = 0u;
    } else if (c == ACC_COUNT_MAX) {
        count = c;
    } else {
        count = c + 1u;
    }
    accident_count = count;
    if (count < accident_limit) {
        board_reset_info_set((uint32_t)ES_ACCIDENT_REASON_RUN, count);
    }
    if (reason != NULL) {
        *reason = r;
    }
    return count;
}

/* Accident stop at the level of the latch word chosen by rx: reason and count kept first, then the
 * latch; nothing when either word is set. The check and the set are not one step: a schedule level
 * stop that preempts an RX level stop between its latch reads and its latch set also sets its own
 * word, and the reason of the later board_reset_info_set() is kept (LLR-TX-050); transmission and
 * kicks stop all the same. */
/* Implements: LLR-TX-050 */
static void stop_at(bool rx, uint32_t reason)
{
    if ((latch_sched == 0u) && (latch_rx == 0u)) {
        board_reset_info_set(reason, accident_count);
        if (rx) {
            latch_rx = 1u;
        } else {
            latch_sched = 1u;
        }
    }
}

/* Implements: LLR-TX-050 */
void es_accident_stop_sched(uint32_t reason)
{
    stop_at(false, reason);
}

/* Implements: LLR-TX-050 */
void es_accident_stop_rx(uint32_t reason)
{
    stop_at(true, reason);
}

/* Implements: LLR-TX-050 */
bool es_accident_latched(void)
{
    bool sched = (latch_sched != 0u);
    bool rx = (latch_rx != 0u);

    return sched || rx;
}

/* Implements: LLR-TX-066 */
void es_accident_nets_lost(uint32_t lost)
{
    if ((tx_nets != 0u) && ((lost & tx_nets) == tx_nets)) {
        stop_at(false, (uint32_t)ES_ACCIDENT_REASON_NETS);
    }
}
