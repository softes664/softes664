/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Clock tree frequencies from CCM/CCM_ANALOG register values (pure C, host-testable).
 * Requirements: LLR-BSP-030..035. */
#ifndef BSP_CLOCK_CALC_H
#define BSP_CLOCK_CALC_H

#include <stdbool.h>
#include <stdint.h>

#define CLOCK_OSC_HZ  24000000u

struct clock_regs {
    uint32_t pll_arm;       /* CCM_ANALOG_PLL_ARM */
    uint32_t pll_sys;       /* CCM_ANALOG_PLL_SYS (PLL2) */
    uint32_t pll_usb1;      /* CCM_ANALOG_PLL_USB1 (PLL3) */
    uint32_t ccsr;
    uint32_t cacrr;
    uint32_t cbcdr;
    uint32_t cbcmr;
    uint32_t cscmr1;
    uint32_t cscdr1;
};

/* 0 means "not running or configuration not supported". */
struct clock_freqs {
    uint32_t pll1;
    uint32_t pll2;
    uint32_t pll3;
    uint32_t arm;
    uint32_t periph;
    uint32_t ahb;
    uint32_t ipg;
    uint32_t per;
    uint32_t uart;          /* UART module clock (before the UART's own RFDIV) */
};

/*
 * Compute the clock tree frequencies (Hz) from the register values in *regs into *freqs:
 * PLL1..3, ARM, periph, AHB, IPG, PERCLK and the UART module clock. A PLL that is not running or
 * a clock selection outside the supported tree gives 0. A PLL1..3 whose BYPASS_CLK_SRC (bits
 * 15:14) is not 0 (the 24 MHz oscillator) gives 0, bypassed or not (the field selects the bypass
 * source and the PLL reference, RM CCM_ANALOG_PLL_ARM/SYS/USB1). A bypassed PLL gives the 24 MHz
 * oscillator only while its ENABLE bit is set, else 0 (the RM does not say whether ENABLE gates
 * the output in BYPASS: the worst case is taken). Reserved register bits are not read (CSCMR1 bits
 * 9-6: PERCLK always from IPG; PLL_USB1 bit 0: DIV_SELECT is bit 1).
 * Preconditions: regs and freqs point to valid objects. Pure function, no hardware access.
 * Side effects: every field of *freqs is written; nothing else.
 */
void clock_calc(const struct clock_regs *regs, struct clock_freqs *freqs);

/*
 * Returns true when the CCM_ANALOG_PLL_USB1 value pll_usb1 shows PLL3 usable: not bypassed,
 * powered, enabled and locked; else false.
 * Preconditions: none. Pure function, no side effects.
 */
bool clock_pll3_ok(uint32_t pll_usb1);

#endif /* BSP_CLOCK_CALC_H */
