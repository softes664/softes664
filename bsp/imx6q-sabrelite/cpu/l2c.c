/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * PL310 L2 cache controller driver (l2c.h): enable with the errata settings, bounded cache sync and
 * state query. Module l2c. Details: l2c.h.
 */
#include <stdbool.h>
#include <stdint.h>
#include "l2c.h"
#include "regs.h"
#include "timer.h"

/* CoreLink Level 2 Cache Controller L2C-310 TRM, register summary. */
#define L2C_BASE        (A9_PERIPH_BASE + 0x2000u)
#define L2C_CTRL        (L2C_BASE + 0x100u)
#define L2C_AUX_CTRL    (L2C_BASE + 0x104u)
#define L2C_TAG_LAT     (L2C_BASE + 0x108u)
#define L2C_DATA_LAT    (L2C_BASE + 0x10Cu)
#define L2C_SYNC        (L2C_BASE + 0x730u)
#define L2C_INV_WAY     (L2C_BASE + 0x77Cu)
#define L2C_PREFETCH    (L2C_BASE + 0xF60u)     /* Prefetch Control register */

#define L2C_CTRL_EN     0x1u
#define L2C_SYNC_BUSY   0x1u        /* Cache Sync register bit 0: operation in progress */
/* AUX_CTRL: bit 25 round-robin replacement, bits 19:17 way size 64 KB (011), bit 16 16 ways; all
 * other bits 0 (full line of zeros, event monitor bus, parity, shared attribute override,
 * instruction and data prefetch, early BRESP off). U-Boot of this board leaves the same value
 * (l2c.h). */
#define L2C_AUX_VALUE   ((uint32_t)0x02070000u)
/* Prefetch Control: double linefill, instruction and data prefetch, prefetch drop and offset off
 * (PL310 erratum 752271 on r3p1). */
#define L2C_PREFETCH_OFF 0u
/* RAM latencies read 4, write 2, setup 3 cycles (Linux/U-Boot i.MX6Q values). */
#define L2C_LATENCY     0x132u
/* All 16 ways (1 MB = 16 ways of 64 KB, the geometry AUX_CTRL is written with). */
#define L2C_WAYS_16     ((uint32_t)0xFFFFu)

#define L2C_TIMEOUT_US  10000u

/* Implements: LLR-BSP-010, LLR-BSP-011, LLR-BSP-012, LLR-BSP-015 */
int32_t l2c_init(void)
{
    int32_t rc = L2C_RC_ENABLED;

    /* Startup disabled an L2 cache the loader left on; still enabled here means that flush did not
     * end (or another enable): no write to a cache that may hold dirty lines. */
    if ((reg_read(L2C_CTRL) & L2C_CTRL_EN) == 0u) {
        rc = L2C_RC_TIMEOUT;
        reg_write(L2C_AUX_CTRL, L2C_AUX_VALUE);
        reg_write(L2C_PREFETCH, L2C_PREFETCH_OFF);
        reg_write(L2C_TAG_LAT, L2C_LATENCY);
        reg_write(L2C_DATA_LAT, L2C_LATENCY);

        reg_write(L2C_INV_WAY, L2C_WAYS_16);
        if (timer_wait_reg(L2C_INV_WAY, L2C_WAYS_16, 0u, L2C_TIMEOUT_US) == TIMER_RC_OK) {
            rc = L2C_RC_OK;
            reg_write(L2C_SYNC, 0u);
            reg_write(L2C_CTRL, L2C_CTRL_EN);
        }
    }
    return rc;
}

/* Implements: LLR-BSP-013 */
bool l2c_enabled(void)
{
    return (reg_read(L2C_CTRL) & L2C_CTRL_EN) != 0u;
}

/* Bounded Cache Sync (see l2c.h). */
/* Implements: LLR-BSP-014 */
int32_t l2c_sync(uint32_t timeout_us)
{
    reg_write(L2C_SYNC, 0u);
    return (timer_wait_reg(L2C_SYNC, L2C_SYNC_BUSY, 0u, timeout_us) == TIMER_RC_OK)
           ? L2C_RC_OK : L2C_RC_TIMEOUT;
}
