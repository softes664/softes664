/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Liveness check of the TX core (es_live, RX level L2).
 *
 * es_rx_service() (the entry point the board calls at the RX level, board.h) runs after every RX
 * entry of the schedule. Before any RX work it checks the liveness stamp of the main loop
 * (es_main.h): a stamp older than one period P (128 ms) is an accident stop with the reason
 * ES_ACCIDENT_REASON_STEP (es_accident.h); a fresh stamp kicks the board watchdog, unless an
 * accident stop is latched. The RX work (receive path) is not part of the TX core. The entry point
 * is declared in board.h; this header has no further function.
 */
#ifndef CORE_ES_LIVE_H
#define CORE_ES_LIVE_H

#include "board.h"

#endif /* CORE_ES_LIVE_H */
