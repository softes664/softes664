/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Console baud divisor from the UART module clock (pure C, host-testable).
 * Requirements: LLR-BSP-180. */
#ifndef BSP_UART_CALC_H
#define BSP_UART_CALC_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Lowest UART module clock accepted for 115200 baud: with RFDIV /2 and UBIR 15 the baud rate is
 * (module_hz / 2) / (UBMR + 1) (i.MX6DQ RM 64.5, Figure 64-10); UBMR + 1 is the divisor rounded to
 * the nearest integer, so the baud error is at most 0.5 / (UBMR + 1). From UBMR + 1 = 25 on it is
 * at most 2 %: reference clock (25 - 0.5) x 115200 = 2822400 Hz, module clock 5644800 Hz.
 * Below 115200 Hz the rounded divisor would be 0 and UBMR = 0 - 1 = 0xFFFFFFFF.
 */
#define UART_CALC_MODULE_HZ_MIN  5644800u

/*
 * Baud divisor of the console: for module_hz >= UART_CALC_MODULE_HZ_MIN write
 * ((module_hz / 2 + 57600) / 115200) - 1 to *ubmr (115200 baud with RFDIV /2 and UBIR 15; 346 for
 * the 80 MHz of this board) and return true; else return false and leave *ubmr unchanged.
 * Preconditions: ubmr points to a valid object. Pure function, no hardware access.
 * Side effects: *ubmr on success only.
 */
bool uart_calc_ubmr(uint32_t module_hz, uint32_t *ubmr);

#endif /* BSP_UART_CALC_H */
