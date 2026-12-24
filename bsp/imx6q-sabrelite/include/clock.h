/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Runtime clock setup: PLL1 (ARM), PLL2 (bus, DDR) and DDR are set by the boot stage. This module
 * makes sure PLL3 (UART) runs, computes the clock tree and refuses unsupported configurations.
 * The ENET 125 MHz reference comes from the PHY (IOMUXC_GPR1 ENET_CLK_SEL=0);
 * PLL6 is not used.
 * Requirements: LLR-BSP-020..024.
 */
#ifndef BSP_CLOCK_H
#define BSP_CLOCK_H

#include <stdint.h>
#include "clock_calc.h"

#define CLOCK_RC_OK           0
#define CLOCK_RC_PLL3_LOCK   -1     /* PLL3 did not lock */
#define CLOCK_RC_UNSUPPORTED -2     /* clock tree not supported (see clock_calc.c) */

/*
 * Make sure PLL3 (UART clock) runs: when it is not usable, power it, wait for lock at most 1 ms,
 * then enable its output and leave bypass. Then read the CCM registers and store the clock tree
 * computed by clock_calc() (read with clock_get()).
 * Preconditions: timer_init() done (time base of the lock time-out).
 * Returns CLOCK_RC_OK; CLOCK_RC_PLL3_LOCK when PLL3 did not lock in time; CLOCK_RC_UNSUPPORTED
 * when the stored ARM, IPG or UART frequency is 0.
 * Side effects: CCM_ANALOG_PLL_USB1 written when PLL3 was not usable; busy wait up to 1 ms; the
 * stored frequencies are replaced.
 */
int32_t clock_init(void);

/*
 * Returns a pointer (never NULL) to the frequencies stored by the last clock_init(); all fields
 * are 0 before the first clock_init().
 * Preconditions: none. Side effects: none. The record changes at the next clock_init().
 */
const struct clock_freqs *clock_get(void);

#endif /* BSP_CLOCK_H */
