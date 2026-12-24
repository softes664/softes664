/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * WDOG1 watchdog and the kept words. i.MX 6Dual/6Quad Reference Manual: WDOG chapter (WDOG_WCR,
 * WDOG_WSR, WDOG_WMCR; WDE and WMCR PDE are write-once; section 70.4, Figure 70-2: WDOG2, the TZ
 * watchdog, signals its time-out to the SNVS, not to the SRC), SRC chapter (SRC_GPR4, SRC_GPR6,
 * SRC_GPR8, kept across system resets, cleared by a power-on reset: the kept words). WDOG2 (same
 * register layout, section 70.4) is read once (WCR, wdog_init()) and otherwise only serviced by
 * wdog_tz_kick() (safe idle state, when it was enabled at wdog_init()).
 */
#include <stdbool.h>
#include <stdint.h>
#include "wdog.h"
#include "wdog_calc.h"
#include "regs.h"

#define WDOG_WCR            (WDOG1_BASE + 0x00u)
#define WDOG_WSR            (WDOG1_BASE + 0x02u)
#define WDOG_WMCR           (WDOG1_BASE + 0x08u)
#define WDOG2_WCR           (WDOG2_BASE + 0x00u)
#define WDOG2_WSR           (WDOG2_BASE + 0x02u)
#define SRC_GPR4            (SRC_BASE + 0x2Cu)  /* kept word 0 (RM 60.7.10) */
#define SRC_GPR6            (SRC_BASE + 0x34u)  /* kept word 1 (RM 60.7.12) */
#define SRC_GPR8            (SRC_BASE + 0x3Cu)  /* kept word 2 (RM 60.7.14) */
#define WDOG_KEPT_WORDS     3u

#define WDOG_WCR_WDE        0x0004u     /* enable (write-once) */
#define WDOG_WCR_SRS        0x0010u     /* 1: no software reset */
#define WDOG_WCR_WDA        0x0020u     /* 1: no WDOG_B assertion */
#define WDOG_WCR_WT_SHIFT   8u
#define WDOG_WSR_SEQ1       0x5555u
#define WDOG_WSR_SEQ2       0xAAAAu
#define WDOG_WMCR_PDE_OFF   0x0000u     /* power-down counter disabled */

static bool running_at_init;            /* WDOG1 WCR WDE at wdog_init(); false until then */
static bool tz_running_at_init;         /* WDOG2 WCR WDE at wdog_init(); false until then */

/* Service sequence: reloads the WDOG1 counter with the time-out of WT. */
/* Implements: LLR-BSP-162, LLR-BSP-163 */
static void wdog_service(void)
{
    reg_write16(WDOG_WSR, (uint16_t)WDOG_WSR_SEQ1);
    reg_write16(WDOG_WSR, (uint16_t)WDOG_WSR_SEQ2);
}

/* Implements: LLR-BSP-160 */
void wdog_init(void)
{
    running_at_init = wdog_calc_enabled((uint32_t)reg_read16(WDOG_WCR));
    tz_running_at_init = wdog_calc_enabled((uint32_t)reg_read16(WDOG2_WCR));
    reg_write16(WDOG_WMCR, (uint16_t)WDOG_WMCR_PDE_OFF);
}

/* Implements: LLR-BSP-164 */
bool wdog_running_at_init(void)
{
    return running_at_init;
}

/* Implements: LLR-BSP-165 */
bool wdog_tz_running_at_init(void)
{
    return tz_running_at_init;
}

/* Implements: LLR-BSP-162 */
int32_t wdog_start(uint32_t timeout_ms)
{
    const uint32_t wt = wdog_calc_wt(timeout_ms);
    int32_t rc = WDOG_RC_BAD_TIMEOUT;

    if (wt != WDOG_WT_INVALID) {
        reg_write16(WDOG_WCR, (uint16_t)((wt << WDOG_WCR_WT_SHIFT) | WDOG_WCR_WDA |
                                         WDOG_WCR_SRS | WDOG_WCR_WDE));
        wdog_service();
        rc = WDOG_RC_OK;
    }
    return rc;
}

/* Implements: LLR-BSP-163 */
void wdog_kick(void)
{
    wdog_service();
}

/* Implements: LLR-BSP-166 */
void wdog_tz_kick(void)
{
    reg_write16(WDOG2_WSR, (uint16_t)WDOG_WSR_SEQ1);
    reg_write16(WDOG2_WSR, (uint16_t)WDOG_WSR_SEQ2);
}

/* Implements: LLR-BSP-226 */
void wdog_kept_write(uint32_t w0, uint32_t w1, uint32_t w2)
{
    reg_write(SRC_GPR4, w0);
    reg_write(SRC_GPR6, w1);
    reg_write(SRC_GPR8, w2);   /* check word last */
}

/* Implements: LLR-BSP-227 */
uint32_t wdog_kept_read(uint32_t i)
{
    static const uint32_t addr[WDOG_KEPT_WORDS] = { SRC_GPR4, SRC_GPR6, SRC_GPR8 };
    uint32_t value = 0u;

    if (i < WDOG_KEPT_WORDS) {
        value = reg_read(addr[i]);
    }
    return value;
}
