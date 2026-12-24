/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Watchdog values (pure C, host-testable): WDOG_WCR time-out field and enable bit. i.MX 6Dual/6Quad
 * Reference Manual, WDOG chapter.
 * Requirements: LLR-BSP-170, 172.
 */
#ifndef BSP_WDOG_CALC_H
#define BSP_WDOG_CALC_H

#include <stdbool.h>
#include <stdint.h>

#define WDOG_TIMEOUT_MIN_MS   500u          /* WT 0x00: 0.5 s */
#define WDOG_TIMEOUT_MAX_MS   128000u       /* WT 0xFF: 128 s */
#define WDOG_TIMEOUT_STEP_MS  500u          /* resolution of WT */
#define WDOG_WT_INVALID       0xFFFFFFFFu   /* wdog_calc_wt(): time-out not representable */

/*
 * Returns the WDOG_WCR WT value for a time-out of timeout_ms milliseconds: timeout_ms / 500 - 1
 * when timeout_ms is a multiple of 500 from WDOG_TIMEOUT_MIN_MS to WDOG_TIMEOUT_MAX_MS, else
 * WDOG_WT_INVALID. Preconditions: none. Pure function.
 */
uint32_t wdog_calc_wt(uint32_t timeout_ms);

/*
 * Returns true when WDE (bit 2) of the WDOG_WCR value wcr is set (WDOG1 or WDOG2 enabled), else
 * false. Preconditions: none. Pure function.
 */
bool wdog_calc_enabled(uint32_t wcr);

#endif /* BSP_WDOG_CALC_H */
