/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Start-up of the TX core (es_start, thread level).
 *
 * es_start() runs once at the thread level after board_init() and a passed table check
 * (es_config_init()): the accident count and the start report (or, at the accident limit, the safe
 * idle state), the initial state of the TX core, the TX layout of the board (a table whose transmit
 * frame memory does not fit: safe idle 0x197), the header pieces, the network starts (a network
 * that does not start is lost), the watchdog start, the first liveness stamp, the period base and
 * the arm of entry 0. Then the caller runs the main loop (es_main.h).
 */
#ifndef CORE_ES_START_H
#define CORE_ES_START_H

#include <stdint.h>

/* Codes in the core range 0x100..0x1FF (board.h board_idle(), board_report()); no table rule
 * uses them. */
/* Implements: LLR-TX-062, LLR-TX-064 */
enum {
    ES_START_IDLE_ACCIDENT = 0x1E0,      /* idle at the accident limit: detail (r << 24) | count */
    ES_START_REPORT        = 0x1E1       /* start report: detail (r << 24) | count */
};

/* Result codes of es_start(). */
/* Implements: LLR-TX-060 */
enum {
    ES_START_RC_OK       = 0,            /* started: entry 0 armed (or pended) */
    ES_START_RC_NO_TABLE = -1,           /* no checked table: nothing done */
    ES_START_RC_IDLE     = -2,           /* board_idle() returned (host test fakes only) */
    ES_START_RC_WDOG     = -3            /* board_wdog_start() refused wdog_ms: networks started,
                                            schedule not armed; the caller stops (fatal) */
};

/*
 * Start-up order of LLR-TX-060 (thread level, once, after es_config_init() returned
 * ES_CFG_RC_OK). Returns ES_START_RC_OK when entry 0 is armed; the caller then calls es_main().
 * At the accident limit or when the TX layout does not fit it enters the safe idle state
 * (board_idle(), no return on the target).
 */
int32_t es_start(void);

#endif /* CORE_ES_START_H */
