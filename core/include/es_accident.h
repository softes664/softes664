/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Accident stop and accident count of the TX core (es_accident).
 *
 * An accident stop ends all transmission and every watchdog kick decision until the next board
 * reset: the board watchdog then resets the board. Its reason and the accident count of this
 * start-up are written to the kept reset information of the board (board.h
 * board_reset_info_set()) before the stop is latched, so that the next start-up reads them
 * (es_accident_start()). Two latch words, one per level that may stop: the schedule level (repeated
 * late entries, every TX network lost; also the start-up before the first schedule entry is armed)
 * and the RX level (liveness check). Each word has one writer level; "latched" is either word set.
 * No masking: if both levels stop at the same time the reason of the later
 * board_reset_info_set() call is kept.
 */
#ifndef CORE_ES_ACCIDENT_H
#define CORE_ES_ACCIDENT_H

#include <stdbool.h>
#include <stdint.h>

/* Kept reasons (the reason value of board_reset_info_set()); 0 and 0 is what the board gives after
 * a power-on reset or for kept values not intact. */
/* Implements: LLR-TX-058 */
enum {
    ES_ACCIDENT_REASON_NONE = 0,         /* nothing kept */
    ES_ACCIDENT_REASON_RUN  = 1,         /* reset while running, no reason recorded */
    ES_ACCIDENT_REASON_LATE = 2,         /* repeated late entries */
    ES_ACCIDENT_REASON_STEP = 3,         /* application step overrun (liveness) */
    ES_ACCIDENT_REASON_NETS = 4          /* every network that carries a transmit VL lost */
};

/*
 * Initial state: no accident stop latched; the networks that carry a transmit VL of the checked
 * table (es_config_vl(), networks bit n for network n; none when the tables are invalid). Leaves
 * the accident count of es_accident_start() unchanged.
 * Called at the thread level at start-up, after the table check and before the first schedule
 * entry is armed. Side effects: the state of this module.
 */
void es_accident_init(void);

/*
 * Accident count at start-up: reads (r, c) by board_reset_info_get(), takes the count as 0 when r
 * is ES_ACCIDENT_REASON_NONE and else c + 1 (0xFFFFFFFF stays 0xFFFFFFFF), keeps it as the
 * accident count of this start-up and, when it is below accident_limit, calls
 * board_reset_info_set(ES_ACCIDENT_REASON_RUN, count). Writes r to *reason when reason is not
 * NULL. Returns the count.
 * Called once at the thread level at start-up after the table check passed, before any network is
 * started.
 */
uint32_t es_accident_start(uint32_t accident_limit, uint32_t *reason);

/*
 * Accident stop with reason at the schedule level (and at start-up before entry 0 is armed): when
 * no accident stop is latched, board_reset_info_set(reason, accident count of this start-up), then
 * the schedule-level latch word is set. Nothing when already latched. Constant time.
 */
void es_accident_stop_sched(uint32_t reason);

/*
 * Accident stop with reason at the RX level (es_rx_service()): as es_accident_stop_sched(), with
 * the RX-level latch word. Constant time.
 */
void es_accident_stop_rx(uint32_t reason);

/*
 * True when an accident stop is latched at either level. Reads the two latch words once each.
 * Callable at any level. Side effects: none.
 */
bool es_accident_latched(void);

/*
 * Networks lost (called by the schedule level, and by the start-up before entry 0 is armed, each
 * time they mark a network lost): lost has bit n set for each network marked lost. When the table
 * has a transmit VL and every network that carries a transmit VL has its bit set in lost, accident
 * stop with ES_ACCIDENT_REASON_NETS at the schedule level (es_accident_stop_sched()). Constant
 * time.
 */
void es_accident_nets_lost(uint32_t lost);

#endif /* CORE_ES_ACCIDENT_H */
