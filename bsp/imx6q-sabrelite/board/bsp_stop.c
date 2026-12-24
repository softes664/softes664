/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Fatal stop step of the BSP (bsp.h bsp_fatal_stop(), bsp_quiet_stop()): the first step of every
 * path that ends the image in a reset, so that the reset is on its way and nothing more is sent
 * before any report. No assembly and no register access of its own: every hardware step is a call
 * (irq_mask_all(), board_indicate(), wdog_start(), netif_fatal_stop()), so the host test fakes them
 * (tests/bsp/test_bsp_stop.c).
 */
#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "netif.h"
#include "bsp.h"
#include "irq.h"
#include "wdog.h"

/* Entries of the stop step since the reset (stop_entries, static in stop_step(); .bss: 0 after the
 * start-up clear, which comes before the exception vectors are installed, startup.S), held at
 * STOP_ENTRY_LATER: 1 first entry done (indication, WDOG1, network stop), 2 second entry (WDOG1
 * only), 3 third and later entries (no hardware access); any other value (0 after the reset, or a
 * value no entry writes) is taken as no entry yet, so the step starts WDOG1. Volatile, one writer
 * (the stop step, at any level): written before any later step of the entry, so an exception inside
 * that step finds it advanced. */
#define STOP_ENTRY_FIRST    1u
#define STOP_ENTRY_SECOND   2u
#define STOP_ENTRY_LATER    3u

/* The stop step of bsp_fatal_stop() (indicate true) and bsp_quiet_stop() (indicate false:
 * bsp_exit(0), the normal end). The fatal indication is shown once, by the first entry that asks
 * for it when that is the first or the second entry (a fault on the normal exit path still shows
 * FATAL). Returns true on the first entry. */
/* Implements: LLR-BSP-088 */
static bool stop_step(bool indicate, int32_t code, uint32_t detail)
{
    static volatile uint32_t stop_entries;  /* STOP_ENTRY_*; block scope (MISRA 8.9) */
    static volatile bool stop_indicated;    /* board_indicate() called by an earlier entry */
    uint32_t entries;
    bool first = false;

    irq_mask_all();                         /* CPSR write, no bus access: first on every entry */
    entries = stop_entries;                 /* read after the masking (LLR-BSP-088) */
    if (entries == STOP_ENTRY_FIRST) {
        const bool indicated = stop_indicated;  /* read once (MISRA 13.5) */

        stop_entries = STOP_ENTRY_SECOND;
        if (indicate && !indicated) {       /* first entry was bsp_quiet_stop() */
            stop_indicated = true;
            board_indicate(BOARD_IND_FATAL, code, detail);  /* constant time, no wait */
        }
        (void)wdog_start(WDOG_TIMEOUT_MIN_MS);  /* the first entry did the rest, or faulted in it */
    } else if ((entries == STOP_ENTRY_SECOND) || (entries == STOP_ENTRY_LATER)) {
        stop_entries = STOP_ENTRY_LATER;    /* no hardware access: WDOG1 runs from an earlier
                                             * entry */
    } else {                                /* 0 after the reset, or a value no entry writes */
        stop_entries = STOP_ENTRY_FIRST;
        if (indicate) {
            stop_indicated = true;
            board_indicate(BOARD_IND_FATAL, code, detail);  /* constant time, no wait */
        }
        (void)wdog_start(WDOG_TIMEOUT_MIN_MS);  /* valid constant: WDOG_RC_OK; reloads a running
                                                 * WDOG1 */
        netif_fatal_stop();                 /* no wait; no effect before netif_init() */
        first = true;
    }
    return first;
}

/* Implements: LLR-BSP-088 */
bool bsp_fatal_stop(int32_t code, uint32_t detail)
{
    return stop_step(true, code, detail);
}

/* Implements: LLR-BSP-088 */
bool bsp_quiet_stop(void)
{
    return stop_step(false, 0, 0u);
}
