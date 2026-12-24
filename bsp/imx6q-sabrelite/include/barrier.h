/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Memory barriers of the BSP (ARMv7-A, Cortex-A9): one instruction each, as functions of their own
 * so that their callers have no inline assembly and the host tests of those callers fake them at
 * link time (barrier.c holds the assembly, one instruction in each of its small static functions).
 * Callable at any level; constant time; no state.
 */
#ifndef BSP_BARRIER_H
#define BSP_BARRIER_H

/* Data Memory Barrier, full system (DMB SY): memory accesses before it are observed before those
 * after it (e.g. the reads of a received or written-back descriptor after its done test). */
void barrier_dmb(void);

/* Data Synchronization Barrier, full system (DSB SY): the core waits until every memory access
 * before it has completed (e.g. descriptor and frame writes before an L2 Cache Sync). */
void barrier_dsb(void);

#endif /* BSP_BARRIER_H */
