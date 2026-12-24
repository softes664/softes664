/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Console baud divisor, i.MX 6Dual/6Quad Reference Manual 64.5 (BRM, Figure 64-10): with RFDIV /2
 * and UBIR 15 the baud rate is (module_hz / 2) / (UBMR + 1). Both divisions are by constants, so
 * they need no division routine (the Cortex-A9 has no divide instruction).
 */
#include <stdbool.h>
#include <stdint.h>
#include "uart_calc.h"

#define UART_CALC_RFDIV  2u          /* UFCR RFDIV /2 (uart.c) */
#define UART_CALC_BAUD   115200u     /* console baud rate */

/* Implements: LLR-BSP-180 */
bool uart_calc_ubmr(uint32_t module_hz, uint32_t *ubmr)
{
    bool ok = false;

    if (module_hz >= UART_CALC_MODULE_HZ_MIN) {
        /* (module_hz / 2) <= 0x7FFFFFFF: the rounding term cannot overflow; the quotient is at
         * least 25 at the bound, so UBMR is at least 24. */
        *ubmr = (((module_hz / UART_CALC_RFDIV) + (UART_CALC_BAUD / 2u)) / UART_CALC_BAUD) - 1u;
        ok = true;
    }
    return ok;
}
