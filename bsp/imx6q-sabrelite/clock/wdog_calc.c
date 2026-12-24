/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Watchdog values (pure C, host-tested: tests/bsp/test_wdog_calc.c). i.MX 6Dual/6Quad Reference
 * Manual, WDOG chapter (WDOG_WCR WT: time-out (WT + 1) * 0.5 s, WDE).
 */
#include <stdbool.h>
#include <stdint.h>
#include "wdog_calc.h"

#define WCR_WDE             ((uint32_t)1u << 2)     /* WDOG1/WDOG2 enabled (write-once) */

/* Implements: LLR-BSP-170 */
uint32_t wdog_calc_wt(uint32_t timeout_ms)
{
    uint32_t wt = WDOG_WT_INVALID;

    if ((timeout_ms >= WDOG_TIMEOUT_MIN_MS) && (timeout_ms <= WDOG_TIMEOUT_MAX_MS) &&
        ((timeout_ms % WDOG_TIMEOUT_STEP_MS) == 0u)) {
        wt = (timeout_ms / WDOG_TIMEOUT_STEP_MS) - 1u;
    }
    return wt;
}

/* Implements: LLR-BSP-172 */
bool wdog_calc_enabled(uint32_t wcr)
{
    return (wcr & WCR_WDE) != 0u;
}
