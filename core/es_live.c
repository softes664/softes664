/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Liveness check and watchdog kick in the RX service (es_live.h). Host-tested:
 * tests/core/test_es_live.c.
 *
 * Shared words: this module keeps no state. It reads the liveness stamp (es_main, thread level, one
 * 32-bit word) and the two latch words (es_accident). The latch words are read a second time
 * directly before the kick: the only window left is the kick call itself; a schedule level run that
 * latches an accident stop (es_accident.h) inside it lets this one kick complete. No later kick
 * follows, so the watchdog resets the board one time-out after that kick at the latest.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "es_accident.h"
#include "es_config.h"
#include "es_live.h"
#include "es_main.h"

#define LIVE_PERIOD_MS   128u            /* schedule period in ms: P = 128 x tpm ticks */
#define LIVE_HALF_RANGE  0x80000000u     /* a tick difference at or above it is negative */

/* Implements: LLR-TX-051 */
void es_rx_service(void)
{
    const es_cfg_global_t *g = es_config_global();

    if ((g != NULL) && (!es_accident_latched())) {
        const uint32_t p = LIVE_PERIOD_MS * g->ticks_per_ms;
        const uint32_t now = board_time_now();
        const uint32_t age = now - es_main_stamp();

        if ((age < LIVE_HALF_RANGE) && (age > p)) {
            es_accident_stop_rx((uint32_t)ES_ACCIDENT_REASON_STEP);
        } else if (!es_accident_latched()) {
            board_wdog_kick();
        } else {
            /* latched meanwhile: no kick */
        }
    }
}
