/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Clock tree frequencies from CCM and CCM_ANALOG register values (clock_calc.h): pure C, no
 * register access, host-tested (tests/bsp/test_clock_calc.c). Module clock_calc. Details:
 * clock_calc.h.
 */
#include <stdbool.h>
#include <stdint.h>
#include "clock_calc.h"
#include "udiv.h"

/*
 * i.MX 6Dual/6Quad Reference Manual, CCM and CCM_ANALOG chapters.
 * Supported tree: periph_clk from pre_periph_clk = PLL2 (the boot-stage
 * setup on this board). Other selections give 0 (unknown).
 */

#define PLL_LOCK            ((uint32_t)1u << 31)
#define PLL_BYPASS          ((uint32_t)1u << 16)
#define PLL_BYPASS_CLK_SRC  ((uint32_t)3u << 14)    /* 0 = 24 MHz oscillator */
#define PLL_ENABLE          ((uint32_t)1u << 13)
#define PLL_POWERDOWN       ((uint32_t)1u << 12)    /* PLL_ARM, PLL_SYS */
#define PLL_USB_POWER       ((uint32_t)1u << 12)    /* PLL_USB1: 1 = powered */
#define PLL_ARM_DIV_MASK    0x7Fu
#define PLL_SYS_DIV_MASK    0x1u
#define PLL_USB_DIV_SEL     ((uint32_t)1u << 1)     /* bit 0 reserved (RM p. 733-734) */

#define CCSR_PLL1_SW_SEL    ((uint32_t)1u << 2)     /* 1 = step clock */
#define CACRR_ARM_PODF_MASK 0x7u
#define CBCDR_PERIPH_SEL    ((uint32_t)1u << 25)    /* 1 = periph_clk2 */
#define CBCDR_AHB_PODF(r)   (((r) >> 10) & 0x7u)
#define CBCDR_IPG_PODF(r)   (((r) >> 8) & 0x3u)
#define CBCMR_PRE_PERIPH(r) (((r) >> 18) & 0x3u)
#define CSCMR1_PERCLK_PODF  0x3Fu
#define CSCDR1_UART_PODF    0x3Fu

#define PLL3_80M_DIV        6u

/* Implements: LLR-BSP-030, LLR-BSP-035 */
static bool pll_running(uint32_t reg, bool power_bit_on)
{
    const bool powered = power_bit_on ? ((reg & PLL_USB_POWER) != 0u)
                                      : ((reg & PLL_POWERDOWN) == 0u);

    return powered && ((reg & PLL_ENABLE) != 0u) && ((reg & PLL_LOCK) != 0u);
}

/* PLL output (PLL1..3): a bypass source other than the oscillator gives 0, bypassed or not (the
 * field also selects the PLL reference); a bypassed PLL passes the 24 MHz oscillator only with
 * ENABLE set (worst case: the RM does not say whether ENABLE gates the output in bypass). */
/* Implements: LLR-BSP-030 */
static uint32_t pll_out(uint32_t reg, bool power_bit_on, uint32_t locked_hz)
{
    uint32_t hz = 0u;

    if ((reg & PLL_BYPASS_CLK_SRC) != 0u) {
        hz = 0u;
    } else if ((reg & PLL_BYPASS) != 0u) {
        hz = ((reg & PLL_ENABLE) != 0u) ? CLOCK_OSC_HZ : 0u;
    } else if (pll_running(reg, power_bit_on)) {
        hz = locked_hz;
    } else {
        hz = 0u;
    }
    return hz;
}

/* hz / divisor through udiv_u32() of lib/ (no division routine of the compiler runtime in the
 * image). Every caller passes a register field + 1, so the divisor is never 0; a refused division
 * (cannot occur) gives 0, the value for "clock unknown". */
/* Implements: LLR-BSP-031, LLR-BSP-032, LLR-BSP-033, LLR-BSP-034 */
static uint32_t clock_div(uint32_t hz, uint32_t divisor)
{
    uint32_t quotient = 0u;
    uint32_t remainder = 0u;

    if (udiv_u32(hz, divisor, &quotient, &remainder) != UDIV_RC_OK) {
        quotient = 0u;      /* 0 whatever a refusal left */
    }
    return quotient;
}

/* Implements: LLR-BSP-035 */
bool clock_pll3_ok(uint32_t pll_usb1)
{
    return ((pll_usb1 & PLL_BYPASS) == 0u) && pll_running(pll_usb1, true);
}

/* Implements: LLR-BSP-030, LLR-BSP-031, LLR-BSP-032, LLR-BSP-033, LLR-BSP-034 */
void clock_calc(const struct clock_regs *regs, struct clock_freqs *freqs)
{
    /* PLL1: Fout = 24 MHz * DIV_SELECT / 2 */
    const uint32_t pll1_hz = (CLOCK_OSC_HZ / 2u) * (regs->pll_arm & PLL_ARM_DIV_MASK);
    /* PLL2: DIV_SELECT 1 = 528 MHz, 0 = 480 MHz */
    const uint32_t pll2_hz = ((regs->pll_sys & PLL_SYS_DIV_MASK) != 0u) ? 528000000u : 480000000u;
    /* PLL3: DIV_SELECT (bit 1) 0 = 480 MHz, 1 = 528 MHz */
    const uint32_t pll3_hz = ((regs->pll_usb1 & PLL_USB_DIV_SEL) == 0u) ? 480000000u : 528000000u;

    freqs->pll1 = pll_out(regs->pll_arm, false, pll1_hz);
    freqs->pll2 = pll_out(regs->pll_sys, false, pll2_hz);
    freqs->pll3 = pll_out(regs->pll_usb1, true, pll3_hz);

    freqs->arm = ((regs->ccsr & CCSR_PLL1_SW_SEL) == 0u)
                 ? clock_div(freqs->pll1, (regs->cacrr & CACRR_ARM_PODF_MASK) + 1u)
                 : 0u;

    if (((regs->cbcdr & CBCDR_PERIPH_SEL) == 0u) && (CBCMR_PRE_PERIPH(regs->cbcmr) == 0u)) {
        freqs->periph = freqs->pll2;
    } else {
        freqs->periph = 0u;
    }
    freqs->ahb = clock_div(freqs->periph, CBCDR_AHB_PODF(regs->cbcdr) + 1u);
    freqs->ipg = clock_div(freqs->ahb, CBCDR_IPG_PODF(regs->cbcdr) + 1u);

    /* PERCLK always from IPG: CSCMR1 bits 9-6 are reserved on the i.MX6DQ (RM p. 683). */
    freqs->per = clock_div(freqs->ipg, (regs->cscmr1 & CSCMR1_PERCLK_PODF) + 1u);

    /* pll3_80m: division by the constant PLL3_80M_DIV (inline code, no runtime routine). */
    freqs->uart = clock_div(freqs->pll3 / PLL3_80M_DIV, (regs->cscdr1 & CSCDR1_UART_PODF) + 1u);
}
