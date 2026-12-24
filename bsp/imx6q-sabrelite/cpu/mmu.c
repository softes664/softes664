/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * MMU and L1 cache enable (Cortex-A9). Table contents: mmu_table.c. One system register access,
 * maintenance operation or barrier per inline asm statement, each in its own static function.
 * ARM ARM ARMv7-A/R: VMSA (TTBCR, TTBR0, DACR, SCTLR), cache and TLB maintenance (TLBIALL, ICIALLU,
 * BPIALL, DCISW), CSSELR and CCSIDR. The operand of a write goes through a local copy: the MISRA
 * checker does not see asm operands, so it would report the parameter as unused (Rule 2.7); the
 * TTBR0 table pointer is passed as such (no conversion in C, Rule 11.4). The page layout of the
 * image section and the address of mmu_l2_table come as words of the linker-defined object
 * mmu_image_layout (mmu.h): no integer-to-pointer or pointer-to-integer conversion either.
 */
#include <stdint.h>
#include "cache_calc.h"
#include "mmu.h"
#include "mmu_table.h"

#define TTBCR_TTBR0_ONLY  0x0u        /* N = 0: TTBR0 translates the whole address space */
#define DACR_D0_CLIENT    0x1u        /* domain 0 client: AP bits are checked */
#define CSSELR_L1_DATA    0x0u        /* Level 0 (= level 1), InD 0: data or unified cache */
#define CP15_SBZ          0x0u        /* operand of the maintenance operations that ignore it */

#define SCTLR_M         ((uint32_t)1u << 0)
#define SCTLR_C         ((uint32_t)1u << 2)
#define SCTLR_Z         ((uint32_t)1u << 11)
#define SCTLR_I         ((uint32_t)1u << 12)
/* Cleared by mmu_init(): TEX remap off (TEX, C, B are the attributes), access flag off (AP[0] is a
 * permission bit), so the descriptors of mmu_table.h mean what they say. */
#define SCTLR_TRE       ((uint32_t)1u << 28)
#define SCTLR_AFE       ((uint32_t)1u << 29)

/* Data synchronization barrier: earlier memory accesses and maintenance operations complete. */
/* Implements: LLR-BSP-050 */
static void mmu_dsb(void)
{
    __asm__ volatile("dsb" ::: "memory");
}

/* Instruction synchronization barrier: later instructions see the system register changes. */
/* Implements: LLR-BSP-050, LLR-BSP-051 */
static void mmu_isb(void)
{
    __asm__ volatile("isb" ::: "memory");
}

/* TTBCR write: TTBR0 translates the whole address space. */
/* Implements: LLR-BSP-050 */
static void ttbcr_write_ttbr0_only(void)
{
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 2" : : "r"(TTBCR_TTBR0_ONLY) : "memory");
}

/* TTBR0 write: table address, attribute bits 0 (walks non-cacheable; the table is 16 KB aligned,
 * so its address has the attribute bits 0). The pointer is the register operand: no conversion in
 * C. */
/* Implements: LLR-BSP-050 */
static void ttbr0_write(const uint32_t *table)
{
    const uint32_t *const operand = table;      /* local copy, see the file comment */
    __asm__ volatile("mcr p15, 0, %0, c2, c0, 0" : : "r"(operand) : "memory");
}

/* DACR write: domain 0 client, the other domains no access. */
/* Implements: LLR-BSP-050 */
static void dacr_write_d0_client(void)
{
    __asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(DACR_D0_CLIENT) : "memory");
}

/* TLBIALL: invalidate the whole unified TLB. */
/* Implements: LLR-BSP-050 */
static void tlb_invalidate_all(void)
{
    __asm__ volatile("mcr p15, 0, %0, c8, c7, 0" : : "r"(CP15_SBZ) : "memory");
}

/* ICIALLU: invalidate the whole instruction cache to the point of unification. */
/* Implements: LLR-BSP-050 */
static void icache_invalidate_all(void)
{
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 0" : : "r"(CP15_SBZ) : "memory");
}

/* BPIALL: invalidate the whole branch predictor. */
/* Implements: LLR-BSP-050 */
static void bp_invalidate_all(void)
{
    __asm__ volatile("mcr p15, 0, %0, c7, c5, 6" : : "r"(CP15_SBZ) : "memory");
}

/* CSSELR write: level 1 data cache, the cache that CCSIDR then describes. */
/* Implements: LLR-BSP-050 */
static void csselr_write_l1_data(void)
{
    __asm__ volatile("mcr p15, 2, %0, c0, c0, 0" : : "r"(CSSELR_L1_DATA) : "memory");
}

/* CCSIDR read: geometry of the cache selected by CSSELR. */
/* Implements: LLR-BSP-050 */
static uint32_t ccsidr_read(void)
{
    uint32_t value;
    __asm__ volatile("mrc p15, 1, %0, c0, c0, 0" : "=r"(value));
    return value;
}

/* DCISW: invalidate one data cache line by set/way (operand from cache_calc_setway()). */
/* Implements: LLR-BSP-050 */
static void dcache_invalidate_setway(uint32_t setway)
{
    const uint32_t operand = setway;            /* local copy, see the file comment */
    __asm__ volatile("mcr p15, 0, %0, c7, c6, 2" : : "r"(operand) : "memory");
}

/* SCTLR read (system control). */
/* Implements: LLR-BSP-051 */
static uint32_t mmu_sctlr_read(void)
{
    uint32_t value;
    __asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(value));
    return value;
}

/* SCTLR write (system control). */
/* Implements: LLR-BSP-051 */
static void mmu_sctlr_write(uint32_t value)
{
    const uint32_t operand = value;             /* local copy, see the file comment */
    __asm__ volatile("mcr p15, 0, %0, c1, c0, 0" : : "r"(operand) : "memory");
}

/* Invalidate every line of the L1 data cache by set/way; the geometry is read from CCSIDR. The
 * loops are bounded by the CCSIDR field widths (at most 32768 sets and 1024 ways; the Cortex-A9 of
 * the i.MX6Q: 256 sets, 4 ways). Invalidate, not clean: no dirty line can exist here. The startup
 * code cleans and invalidates every line; between that clean and the clear of
 * SCTLR.C it writes only PL310 registers (Device memory, not cached) in its L2 flush
 * (l2c_flush_disable), and from then on SCTLR.C stays clear until mmu_init() sets it, so no line
 * is allocated or dirtied. */
/* Implements: LLR-BSP-050 */
static void l1_dcache_invalidate_all(void)
{
    uint32_t ccsidr;
    uint32_t sets;
    uint32_t ways;
    uint32_t set;
    uint32_t way;

    csselr_write_l1_data();
    mmu_isb();                  /* CCSIDR read below sees the CSSELR selection */
    ccsidr = ccsidr_read();
    sets = cache_calc_sets(ccsidr);
    ways = cache_calc_ways(ccsidr);
    for (way = 0u; way < ways; way++) {
        for (set = 0u; set < sets; set++) {
            dcache_invalidate_setway(cache_calc_setway(ccsidr, set, way));
        }
    }
    mmu_dsb();                  /* every invalidate completes before SCTLR.C is set */
}

/* Page layout of the image section from the words of mmu_image_layout (mmu.h order). */
/* Implements: LLR-BSP-050 */
static void mmu_layout_read(mmu_layout_t *layout)
{
    uint32_t k;

    layout->image_base = mmu_image_layout[MMU_LAYOUT_IMAGE_BASE];
    layout->rodata_start = mmu_image_layout[MMU_LAYOUT_RODATA];
    layout->data_start = mmu_image_layout[MMU_LAYOUT_DATA];
    layout->image_end = mmu_image_layout[MMU_LAYOUT_IMAGE_END];
    layout->l2_table = mmu_image_layout[MMU_LAYOUT_L2_TABLE];
    for (k = 0u; k < MMU_LAYOUT_GUARD_COUNT; k++) {
        layout->guard[k] = mmu_image_layout[MMU_LAYOUT_GUARD_FIRST + k];
    }
}

/* Implements: LLR-BSP-050, LLR-BSP-051 */
void mmu_init(void)
{
    static uint32_t ttb[MMU_SECTION_COUNT] __attribute__((aligned(16384)));
    mmu_layout_t layout;
    uint32_t sctlr;

    mmu_layout_read(&layout);
    mmu_table_build(ttb, mmu_l2_table, &layout);   /* MMU and D-cache are off: both tables go
                                                    * straight to DDR */

    mmu_dsb();          /* table writes complete before the first table walk */
    ttbcr_write_ttbr0_only();
    ttbr0_write(ttb);
    dacr_write_d0_client();
    tlb_invalidate_all();
    icache_invalidate_all();
    bp_invalidate_all();
    mmu_dsb();
    mmu_isb();

    l1_dcache_invalidate_all();

    sctlr = mmu_sctlr_read();
    sctlr &= ~(SCTLR_TRE | SCTLR_AFE);  /* attributes and permissions as the tables say */
    sctlr |= SCTLR_M | SCTLR_C | SCTLR_I | SCTLR_Z;
    mmu_sctlr_write(sctlr);
    mmu_isb();
}
