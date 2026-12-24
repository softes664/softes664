/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * PL310 L2 cache controller (i.MX6Q: r3p1-50rel0, 1 MB, 16 ways of 64 KB).
 * Prefetch and double linefill stay off (PL310 erratum 752271 on r3p1): l2c_init() writes the
 * Auxiliary Control register (AUX_CTRL) with 0x02070000 (round-robin replacement, 16 ways, way
 * size 64 KB; instruction and data prefetch, early BRESP, parity, event bus, full line of zeros
 * off) and the Prefetch Control register with 0 (double linefill, prefetch offset, prefetch drop
 * off), so no loader setting persists. 0x02070000 is also the value U-Boot leaves on this board.
 * An L2 cache left on by the loader is cleaned, invalidated and disabled by startup.S before
 * main(); when that flush does not end within its bound the L2 cache is left enabled (no memory
 * write while the L1 data cache may still be on); the board binding then stops the start-up
 * before mmu_init() (l2c_enabled() true), and l2c_init() refuses an enabled cache too
 * (L2C_RC_ENABLED).
 * Non-cacheable memory (mmu.h DMA region) bypasses L2: no maintenance needed.
 * Requirements: LLR-BSP-010..015.
 */
#ifndef BSP_L2C_H
#define BSP_L2C_H

#include <stdbool.h>
#include <stdint.h>

/* Status codes. */
#define L2C_RC_OK       ((int32_t)0)
#define L2C_RC_TIMEOUT  ((int32_t)-1)   /* operation did not finish within the time-out */
#define L2C_RC_ENABLED  ((int32_t)-2)   /* l2c_init(): L2 cache enabled at entry, nothing written */

/*
 * Check that the L2 cache is disabled (CTRL bit 0 clear), then write AUX_CTRL (0x02070000) and
 * the Prefetch Control register (0), set the tag and data RAM latencies, invalidate the 16 ways
 * (way mask 0xFFFF, wait at most 10 ms) and enable the L2 cache.
 * Preconditions: mmu_init() done; timer_init() done (time-out).
 * Returns L2C_RC_OK with the L2 cache enabled; L2C_RC_ENABLED when the L2 cache was enabled at
 * entry (the startup flush did not end, or another enable before the call: no PL310 write, the
 * cache stays as it is); L2C_RC_TIMEOUT when the invalidation did not finish in time (L2 cache
 * left disabled).
 * Side effects: PL310 configuration; L2 contents invalidated; busy wait up to 10 ms.
 */
int32_t l2c_init(void);

/*
 * Returns true when the L2 cache is enabled (CTRL bit 0 set), else false.
 * Preconditions: none. Side effects: none (one register read).
 */
bool l2c_enabled(void);

/*
 * Cache Sync: drain the PL310 store and eviction buffers, so that earlier CPU writes (also to
 * non-cacheable normal memory) are visible to other bus masters (DMA). The PL310 r3p1 store
 * buffer has no automatic drain (erratum 769419, IMX6DQCE ERR005199: STR, DSB, Cache Sync).
 * Waits for completion for at most timeout_us microseconds (timer_wait_reg()).
 * Preconditions: called after a DSB; timer_init() done; timeout_us <= 10000000 (timer_wait_reg()).
 * Returns L2C_RC_OK, or L2C_RC_TIMEOUT when the sync was still running at the time-out.
 * Side effects: PL310 buffers drained; busy wait up to timeout_us.
 */
int32_t l2c_sync(uint32_t timeout_us);

#endif /* BSP_L2C_H */
