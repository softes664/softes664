/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Flat (identity) map with 1 MB sections, L1 caches on, and 4 KB pages in the image section. The
 * L2 cache (PL310) is enabled separately by l2c_init(); the DMA region below is non-cacheable in L1
 * and L2, so DMA buffers need no cache maintenance, only barriers and an L2 Cache Sync before the
 * DMA master reads them. Access permissions: the pages of the image section PL1 only (AP 001) or
 * PL1 read-only (AP 101), the configuration region PL1 read-only (AP 101), the device, DDR and DMA
 * sections read/write at every level (AP 011); all code runs at PL1, so PL0 access is never used.
 *
 * The named regions below give the memory map (LLR-BSP-053). Every section outside them faults, the
 * first megabyte too, so an access through a NULL pointer aborts.
 */
#ifndef BSP_MMU_H
#define BSP_MMU_H

#include <stdint.h>
#include "board_config.h"

/* 1 MB section (the Makefile reads it with sed: keep the form '#define NAME 0x...u'). */
#define MMU_SECTION_BYTES  0x00100000u

/*
 * Named regions of the map, bases and sizes in bytes, in address order; every other section is a
 * fault. The write-back DDR part is derived: it ends where the RX DMA region (below) starts.
 * The Makefile reads MMU_DMA_BASE/MMU_DMA_SIZE and MMU_CFG_BASE/MMU_CFG_SIZE with sed (and
 * RX_DMA_BYTES and CORE_MEM_BYTES from board_config.h): keep those four lines in the form
 * '#define NAME 0x...u'.
 */
/* Implements: LLR-BSP-053 */
#define MMU_DEV_BASE     0x00100000u                         /* device, XN */
#define MMU_DEV_SIZE     0x0FF00000u                         /* 255 MB */
#define MMU_DDR_WB_BASE  0x10000000u                         /* normal write-back DDR */
#define MMU_DDR_WB_SIZE  (MMU_RXDMA_BASE - MMU_DDR_WB_BASE)  /* 1022 MB with RX_DMA_BYTES 1 MB */
#define MMU_DMA_BASE  0x4FF00000u
#define MMU_DMA_SIZE  0x00100000u
/* Build checks of the named regions: whole sections, size not 0, end at or below 2^32, each region
 * of this list ends at or below the base of the next one in the list. A base is compared before the
 * difference that uses it is formed, and || stops at the first true operand, so no subtraction
 * wraps. The end of the physical DDR (0x50000000, 1 GB on the SABRE Lite) is not checked here: the
 * values are fixed by LLR-BSP-053, so moving the DMA region is a change of that requirement. */
#if ((MMU_DEV_BASE % MMU_SECTION_BYTES) != 0u) || ((MMU_DEV_SIZE % MMU_SECTION_BYTES) != 0u) \
    || ((MMU_DDR_WB_BASE % MMU_SECTION_BYTES) != 0u) \
    || ((MMU_DMA_BASE % MMU_SECTION_BYTES) != 0u) || ((MMU_DMA_SIZE % MMU_SECTION_BYTES) != 0u)
#error "mmu.h: a region base or size is not a whole number of 1 MB sections"
#endif
#if (MMU_DEV_SIZE == 0u) || (MMU_DMA_SIZE == 0u) || (MMU_DMA_BASE <= MMU_DDR_WB_BASE)
#error "mmu.h: a region size is 0 (the write-back DDR part needs MMU_DMA_BASE above its base)"
#endif
#if (MMU_DEV_BASE >= MMU_DDR_WB_BASE) || (MMU_DEV_SIZE > (MMU_DDR_WB_BASE - MMU_DEV_BASE))
#error "mmu.h: the device region does not end at or below MMU_DDR_WB_BASE"
#endif
#if (MMU_DMA_SIZE - 1u) > (UINT32_MAX - MMU_DMA_BASE)
#error "mmu.h: the DMA region ends above 2^32"
#endif

/*
 * Configuration region: the configuration table is loaded here before the image starts (by
 * U-Boot over TFTP), not linked into the image; normal write-back DDR, mapped read-only and XN
 * (mmu_table_build()), so a write by the image faults (data abort, permission fault; core/ and the
 * board binding only read it, board.h board_config_area()). The linker script reserves it (region
 * CFG (r), checked against these values) and defines the object mmu_cfg_region at its start, so
 * the binding reaches it without an integer-to-pointer conversion (only regs.h has them).
 */
/* Implements: LLR-BSP-052 */
#define MMU_CFG_BASE  0x11000000u
#define MMU_CFG_SIZE  0x00100000u
/* Whole sections of the write-back DDR part (MMU_DDR_WB_BASE up to the DMA region); the image
 * region is the linker script's, which checks that the two do not overlap. The end is compared
 * as the room left below the DMA region after the base is checked against it: no subtraction
 * can wrap. */
#if ((MMU_CFG_BASE % MMU_SECTION_BYTES) != 0u) || ((MMU_CFG_SIZE % MMU_SECTION_BYTES) != 0u) \
    || (MMU_CFG_SIZE == 0u) || (MMU_CFG_BASE < MMU_DDR_WB_BASE) \
    || (MMU_CFG_BASE >= MMU_DMA_BASE) || (MMU_CFG_SIZE > (MMU_DMA_BASE - MMU_CFG_BASE))
#error "mmu.h: MMU_CFG_BASE/MMU_CFG_SIZE not whole sections of the write-back DDR part"
#endif
/* Implements: LLR-BSP-052 */
extern const uint8_t mmu_cfg_region[MMU_CFG_SIZE];

/*
 * Core memory region: CORE_MEM_BYTES bytes directly above the configuration region, for
 * the storage the board gives to core/ (board_storage.c) and nothing else: no driver, no DMA.
 * Normal write-back DDR, read/write, XN as the DDR around it (mmu_table_build(), no entry of its
 * own), so no cache maintenance: only the CPU accesses it. Its size CORE_MEM_BYTES (a multiple of
 * 1 MB) is set in the board configuration header (board_config.h); the Makefile reads it there and
 * passes base and size to the linker script, which places the arrays of board_storage.c in the
 * region (CORE, checked against these values). Not loaded; startup clears the part the arrays use.
 */
/* Implements: LLR-BSP-236 */
#define MMU_CORE_BASE  (MMU_CFG_BASE + MMU_CFG_SIZE)
#define MMU_CORE_SIZE  (CORE_MEM_BYTES)
/* Whole sections, size not 0. The upper end is checked once, by the RX DMA region below. */
#if ((MMU_CORE_SIZE % MMU_SECTION_BYTES) != 0u) || (MMU_CORE_SIZE == 0u)
#error "mmu.h: CORE_MEM_BYTES is 0 or not a whole number of 1 MB sections"
#endif

/*
 * RX DMA region (for the receive driver, not implemented yet): RX_DMA_BYTES bytes directly below
 * the DMA region, normal non-cacheable in L1 and L2, read/write at PL1, XN (mmu_table_build()), so
 * the controller's receive DMA and the CPU share it without cache maintenance. Its size
 * RX_DMA_BYTES (a multiple of 1 MB) is set in the board configuration header (board_config.h); the
 * Makefile reads it there and passes size and base to the linker script, which reserves the region
 * (RXDMA, nothing placed in it, checked against these values) and defines the object
 * mmu_rxdma_region at its start (no integer-to-pointer conversion in its users). The binding's
 * rx_dma_bytes is RX_DMA_BYTES too.
 */
/* Implements: LLR-BSP-222 */
#define MMU_RXDMA_SIZE  (RX_DMA_BYTES)
#define MMU_RXDMA_BASE  (MMU_DMA_BASE - MMU_RXDMA_SIZE)
/* Whole sections, size not 0, and the region starts at or above the end of the core memory region:
 * both fit between MMU_CORE_BASE and MMU_DMA_BASE (the CFG check above keeps MMU_CORE_BASE at or
 * below MMU_DMA_BASE; the core size is compared before it is subtracted, so no difference wraps;
 * the sizes are compared before the base is formed). */
#if ((MMU_RXDMA_SIZE % MMU_SECTION_BYTES) != 0u) || (MMU_RXDMA_SIZE == 0u)
#error "mmu.h: RX_DMA_BYTES is 0 or not a whole number of 1 MB sections"
#endif
#if (MMU_CORE_SIZE > (MMU_DMA_BASE - MMU_CORE_BASE)) \
    || (MMU_RXDMA_SIZE > ((MMU_DMA_BASE - MMU_CORE_BASE) - MMU_CORE_SIZE))
#error "mmu.h: the RX DMA region starts below the end of the core memory region"
#endif
/* Implements: LLR-BSP-222 */
extern uint8_t mmu_rxdma_region[MMU_RXDMA_SIZE];

/*
 * TX pool (laid out by the netif binding, netif_tx_layout() of netif_1port_enet_tx_start.c):
 * TX_POOL_BYTES bytes at the fixed offset MMU_TX_POOL_OFFSET of the DMA region, above the ENET
 * rings of .dma (link.ld checks that .dma ends at or below it). So the bus address of a piece in
 * the pool is MMU_TX_POOL_BASE, a build constant, plus the offset of the piece (enet_tx_start.c),
 * never formed from a pointer. Normal non-cacheable, XN, read/write as the whole DMA region. The
 * linker script defines the object mmu_tx_pool at MMU_TX_POOL_BASE (not loaded, not cleared by startup) and checks it against these values; the
 * Makefile reads MMU_TX_POOL_OFFSET here and TX_POOL_BYTES in board_config.h with sed (keep the
 * form '#define NAME 0x...u'). A TX layout that does not fit TX_POOL_BYTES is refused at start-up
 * (NETIF_RC_NO_MEMORY): the need follows the configuration table, which no build knows.
 * TX_POOL_BYTES is the board's pool size, set in the board configuration header; 16-byte multiples
 * keep base and end aligned. The end is compared as the room left after the offset is checked: no
 * sum wraps.
 */
/* Implements: LLR-BSP-229 */
#define MMU_TX_POOL_OFFSET  0x00010000u
#define MMU_TX_POOL_BASE  (MMU_DMA_BASE + MMU_TX_POOL_OFFSET)
#if (TX_POOL_BYTES == 0u) || ((TX_POOL_BYTES % 16u) != 0u) || ((MMU_TX_POOL_OFFSET % 16u) != 0u)
#error "mmu.h: TX_POOL_BYTES is 0, or TX_POOL_BYTES or MMU_TX_POOL_OFFSET not a multiple of 16"
#endif
#if (MMU_TX_POOL_OFFSET > MMU_DMA_SIZE) || (TX_POOL_BYTES > (MMU_DMA_SIZE - MMU_TX_POOL_OFFSET))
#error "mmu.h: the TX pool ends above the DMA region"
#endif
/* Implements: LLR-BSP-229 */
extern uint8_t mmu_tx_pool[TX_POOL_BYTES];

/*
 * Image section and its page layout. The image (link.ld region DDR, up to the end
 * of .stacks) lies wholly in the 1 MB section at MMU_IMAGE_SECTION_BASE (link-time check); that
 * section is mapped by one second-level table of MMU_PAGES_PER_SECTION small pages of
 * MMU_PAGE_BYTES, mmu_l2_table (an object defined by the linker script in .bss, like the guard
 * slots of bsp_stack.h; 1 KB, aligned to its size; written only by mmu_init()).
 * The Makefile reads MMU_PAGE_BYTES and MMU_IMAGE_SECTION_BASE (form '#define NAME 0x...u') and
 * MMU_LAYOUT_WORDS (form '#define NAME <n>u') with sed and passes them to the linker script
 * (--defsym), which stops the link when its values differ.
 * mmu_image_layout: read-only object defined by the linker script (words emitted in .rodata, like
 * mmu_cfg_region: no integer-to-pointer conversion), MMU_LAYOUT_WORDS words at the indices below:
 * image base, start of .rodata, start of .data, image end, address of mmu_l2_table, then the guard
 * page addresses of the FIQ, IRQ, abort, undefined, system and SVC stacks. The linker script checks
 * the word count, the page alignment and the order (the preconditions of mmu_table_build()).
 */
/* 4 KB small page: the section base is page aligned, MMU_PAGE_BYTES = 4096 (0x1000). */
/* Implements: LLR-BSP-054 */
#define MMU_PAGE_BYTES  0x00001000u
#define MMU_IMAGE_SECTION_BASE  0x10800000u
#define MMU_PAGES_PER_SECTION   (MMU_SECTION_BYTES / MMU_PAGE_BYTES)        /* 256 */
#define MMU_LAYOUT_WORDS        11u
#define MMU_LAYOUT_IMAGE_BASE   0u
#define MMU_LAYOUT_RODATA       1u
#define MMU_LAYOUT_DATA         2u
#define MMU_LAYOUT_IMAGE_END    3u
#define MMU_LAYOUT_L2_TABLE     4u
#define MMU_LAYOUT_GUARD_FIRST  5u      /* FIQ; then IRQ, abort, undefined, system, SVC */
#define MMU_LAYOUT_GUARD_COUNT  6u
/* Build checks: the image section is a whole 1 MB section of the write-back DDR part below the
 * configuration region (base compared before any sum that uses it: no wrap); the page size is the
 * ARMv7-A small page, 4 KB (it then divides the section; the builder's page shift MMU_PAGE_SHIFT
 * of mmu_table.h is checked against it there); the layout indices fill exactly MMU_LAYOUT_WORDS
 * words. */
#if ((MMU_IMAGE_SECTION_BASE % MMU_SECTION_BYTES) != 0u) \
    || (MMU_IMAGE_SECTION_BASE < MMU_DDR_WB_BASE) || (MMU_IMAGE_SECTION_BASE >= MMU_CFG_BASE)
#error "mmu.h: MMU_IMAGE_SECTION_BASE not a whole DDR write-back section below MMU_CFG_BASE"
#endif
#if (MMU_PAGE_BYTES != 0x00001000u) \
    || ((MMU_LAYOUT_GUARD_FIRST + MMU_LAYOUT_GUARD_COUNT) != MMU_LAYOUT_WORDS)
#error "mmu.h: page size or layout word count inconsistent"
#endif
/* Implements: LLR-BSP-054 */
extern const uint32_t mmu_image_layout[MMU_LAYOUT_WORDS];
/* Implements: LLR-BSP-054 */
extern uint32_t mmu_l2_table[MMU_PAGES_PER_SECTION];

/*
 * Build the translation tables (mmu_table_build(): first-level table and mmu_l2_table, page layout
 * from mmu_image_layout), clear SCTLR TRE and AFE and enable MMU, D-cache, I-cache and branch
 * prediction (the L2 cache stays off: l2c_init()).
 * Preconditions: called once on core 0, MMU and caches off (startup), before l2c_init().
 * Side effects: TTBCR, TTBR0, DACR and SCTLR set; TLB, I-cache, branch predictor and (by set/way)
 * L1 D-cache invalidated;
 * from return on, memory attributes and access permissions follow the map above (an access to a
 * fault section or page, a write to a read-only page or section, or an instruction fetch from an
 * XN page aborts: bsp_exception()).
 */
void mmu_init(void);

#endif /* BSP_MMU_H */
