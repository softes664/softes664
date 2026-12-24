/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Memory barriers (see barrier.h). ARM Architecture Reference Manual ARMv7-A/R: DMB, DSB with the
 * SY option. Each instruction sits in a small static function called by the external function; at
 * -O2 it is inlined, so the disassembly of each external body is one barrier instruction and the
 * return.
 */
#include "barrier.h"

/* DMB SY, the one instruction of barrier_dmb(). */
/* Implements: LLR-BSP-221 */
static void dmb_sy(void)
{
    __asm__ volatile("dmb sy" ::: "memory");
}

/* DSB SY, the one instruction of barrier_dsb(). */
/* Implements: LLR-BSP-228 */
static void dsb_sy(void)
{
    __asm__ volatile("dsb sy" ::: "memory");
}

/* Implements: LLR-BSP-221 */
void barrier_dmb(void)
{
    dmb_sy();
}

/* Implements: LLR-BSP-228 */
void barrier_dsb(void)
{
    dsb_sy();
}
