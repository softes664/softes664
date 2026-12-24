/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Runtime clock setup and clock queries of the SABRE Lite (clock.h): register access to the CCM;
 * the frequency arithmetic is in clock_calc.c. Module clock. Details: clock.h.
 */
#include <stdint.h>
#include "clock.h"
#include "regs.h"
#include "timer.h"

#define CCM_CCSR            (CCM_BASE + 0x0Cu)
#define CCM_CACRR           (CCM_BASE + 0x10u)
#define CCM_CBCDR           (CCM_BASE + 0x14u)
#define CCM_CBCMR           (CCM_BASE + 0x18u)
#define CCM_CSCMR1          (CCM_BASE + 0x1Cu)
#define CCM_CSCDR1          (CCM_BASE + 0x24u)

#define ANADIG_PLL_ARM      (CCM_ANALOG_BASE + 0x000u)
#define ANADIG_PLL_USB1     (CCM_ANALOG_BASE + 0x010u)
#define ANADIG_PLL_USB1_SET (CCM_ANALOG_BASE + 0x014u)
#define ANADIG_PLL_USB1_CLR (CCM_ANALOG_BASE + 0x018u)
#define ANADIG_PLL_SYS      (CCM_ANALOG_BASE + 0x030u)

#define PLL_LOCK            ((uint32_t)1u << 31)
#define PLL_BYPASS          ((uint32_t)1u << 16)
#define PLL_ENABLE          ((uint32_t)1u << 13)
#define PLL_USB_POWER       ((uint32_t)1u << 12)

#define PLL_LOCK_TIMEOUT_US 1000u   /* RM: lock time is well below 1 ms */

static struct clock_freqs freqs;

/* Implements: LLR-BSP-022 */
static void read_regs(struct clock_regs *r)
{
    r->pll_arm = reg_read(ANADIG_PLL_ARM);
    r->pll_sys = reg_read(ANADIG_PLL_SYS);
    r->pll_usb1 = reg_read(ANADIG_PLL_USB1);
    r->ccsr = reg_read(CCM_CCSR);
    r->cacrr = reg_read(CCM_CACRR);
    r->cbcdr = reg_read(CCM_CBCDR);
    r->cbcmr = reg_read(CCM_CBCMR);
    r->cscmr1 = reg_read(CCM_CSCMR1);
    r->cscdr1 = reg_read(CCM_CSCDR1);
}

/* Power PLL3 (480 MHz), wait for lock, enable output, leave bypass. The lock wait is the bounded
 * register wait of the timer (LOCK read after the deadline; second bound by loop count, so a GPT
 * that does not run does not hold it). */
/* Implements: LLR-BSP-020, LLR-BSP-021 */
static int32_t pll3_start(void)
{
    int32_t rc = CLOCK_RC_PLL3_LOCK;

    reg_write(ANADIG_PLL_USB1_SET, PLL_USB_POWER);
    if (timer_wait_reg(ANADIG_PLL_USB1, PLL_LOCK, PLL_LOCK, PLL_LOCK_TIMEOUT_US) == TIMER_RC_OK) {
        rc = CLOCK_RC_OK;
    }
    if (rc == CLOCK_RC_OK) {
        reg_write(ANADIG_PLL_USB1_SET, PLL_ENABLE);
        reg_write(ANADIG_PLL_USB1_CLR, PLL_BYPASS);
    }
    return rc;
}

/* Implements: LLR-BSP-020, LLR-BSP-021, LLR-BSP-022, LLR-BSP-023 */
int32_t clock_init(void)
{
    struct clock_regs r;
    int32_t rc = CLOCK_RC_OK;

    if (!clock_pll3_ok(reg_read(ANADIG_PLL_USB1))) {
        rc = pll3_start();
    }

    read_regs(&r);
    clock_calc(&r, &freqs);

    if ((rc == CLOCK_RC_OK) &&
        ((freqs.arm == 0u) || (freqs.ipg == 0u) || (freqs.uart == 0u))) {
        rc = CLOCK_RC_UNSUPPORTED;
    }
    return rc;
}

/* Implements: LLR-BSP-024 */
const struct clock_freqs *clock_get(void)
{
    return &freqs;
}
