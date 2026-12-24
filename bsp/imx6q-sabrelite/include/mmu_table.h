/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* First- and second-level translation table builder (pure C, host-testable).
 * Requirements: LLR-BSP-060..066, 223. */
#ifndef BSP_MMU_TABLE_H
#define BSP_MMU_TABLE_H

#include <stdint.h>
#include "mmu.h"

#define MMU_SECTION_SHIFT   20u
#define MMU_SECTION_COUNT   4096u
#define MMU_PAGE_SHIFT      12u
#if (1u << MMU_PAGE_SHIFT) != MMU_PAGE_BYTES
#error "mmu_table.h: MMU_PAGE_SHIFT does not give MMU_PAGE_BYTES"
#endif

/* ARMv7-A short-descriptor section fields (ARM ARM B3.5.1). AP[2:0] (bit 15, bits 11:10): 011
 * read/write at every level, 101 read-only at PL1 (no access at PL0); meanings with SCTLR.AFE
 * clear (mmu_init()). */
#define MMU_SECT_TYPE       0x2u
#define MMU_SECT_B          ((uint32_t)1u << 2)
#define MMU_SECT_C          ((uint32_t)1u << 3)
#define MMU_SECT_XN         ((uint32_t)1u << 4)
#define MMU_SECT_AP_RW      ((uint32_t)3u << 10)      /* AP2=0, AP=11: read/write */
#define MMU_SECT_AP_PL1     ((uint32_t)1u << 10)      /* AP=01 */
#define MMU_SECT_TEX1       ((uint32_t)1u << 12)
#define MMU_SECT_AP2        ((uint32_t)1u << 15)      /* with AP=01: read-only at PL1 */

#define MMU_ATTR_FAULT      0u
#define MMU_ATTR_DEVICE     (MMU_SECT_TYPE | MMU_SECT_B | MMU_SECT_XN | MMU_SECT_AP_RW)
#define MMU_ATTR_NORMAL_WB_XN (MMU_SECT_TYPE | MMU_SECT_TEX1 | MMU_SECT_C | MMU_SECT_B | \
                             MMU_SECT_XN | MMU_SECT_AP_RW)
#define MMU_ATTR_NORMAL_WB_RO (MMU_SECT_TYPE | MMU_SECT_TEX1 | MMU_SECT_C | MMU_SECT_B | \
                             MMU_SECT_XN | MMU_SECT_AP2 | MMU_SECT_AP_PL1)
#define MMU_ATTR_NORMAL_NC  (MMU_SECT_TYPE | MMU_SECT_TEX1 | MMU_SECT_XN | MMU_SECT_AP_RW)

/* First-level coarse page table descriptor (bits 1:0 = 01, domain 0 in bits 8:5, table base in
 * bits 31:10). */
#define MMU_L1_COARSE           0x1u
#define MMU_L1_COARSE_BASE_MASK 0xFFFFFC00u

/* Second-level small page fields (ARM ARM B3.5.1): XN bit 0, small page bit 1, B 2, C 3, AP[1:0]
 * 5:4, TEX 8:6, AP[2] 9, S 10 (0: not shared), nG 11 (0: global). AP[2:0] 101 read-only at PL1,
 * 001 read/write at PL1 (no access at PL0). */
#define MMU_PAGE_XN         0x1u
#define MMU_PAGE_SMALL      0x2u
#define MMU_PAGE_B          ((uint32_t)1u << 2)
#define MMU_PAGE_C          ((uint32_t)1u << 3)
#define MMU_PAGE_AP_PL1     ((uint32_t)1u << 4)       /* AP=01 */
#define MMU_PAGE_TEX1       ((uint32_t)1u << 6)
#define MMU_PAGE_AP2        ((uint32_t)1u << 9)       /* with AP=01: read-only at PL1 */

#define MMU_ATTR_PAGE_DATA   (MMU_PAGE_SMALL | MMU_PAGE_TEX1 | MMU_PAGE_C | MMU_PAGE_B | \
                              MMU_PAGE_AP_PL1 | MMU_PAGE_XN)
#define MMU_ATTR_PAGE_CODE   (MMU_PAGE_SMALL | MMU_PAGE_TEX1 | MMU_PAGE_C | MMU_PAGE_B | \
                              MMU_PAGE_AP2 | MMU_PAGE_AP_PL1)
#define MMU_ATTR_PAGE_RODATA (MMU_ATTR_PAGE_CODE | MMU_PAGE_XN)

/* Page layout of the image section (addresses; the words of mmu_image_layout, mmu.h). */
typedef struct {
    uint32_t image_base;        /* first code page */
    uint32_t rodata_start;      /* first read-only data page */
    uint32_t data_start;        /* first data page (.data, .bss, .stacks) */
    uint32_t image_end;         /* first page above the image */
    uint32_t l2_table;          /* address of the second-level table (1 KB aligned) */
    uint32_t guard[MMU_LAYOUT_GUARD_COUNT];  /* guard pages: FIQ, IRQ, abort, undefined, system,
                                              * SVC stack */
} mmu_layout_t;

/*
 * Fill `ttb` with the board memory map (mmu.h): identity 1 MB sections for the device, DDR and
 * DMA regions (DDR read/write XN, the configuration region read-only XN), fault entries (0) for
 * every other section, and the section at MMU_IMAGE_SECTION_BASE as a coarse descriptor of
 * layout->l2_table. Fill `l2` with the 256 small pages of that section: code (image base up to
 * below rodata_start) read-only executable, rodata_start up to below data_start read-only XN,
 * data_start up to below image_end read/write XN except the guard pages, every other page and
 * each guard page a fault entry (0). One loop over the 256 page addresses: no layout makes it
 * write outside `l2`.
 * Preconditions (link-time checks of link.ld): ttb points to MMU_SECTION_COUNT and l2 to
 * MMU_PAGES_PER_SECTION writable words; every layout address page aligned; image_base <=
 * rodata_start <= data_start <= each guard page < image_end <= MMU_IMAGE_SECTION_BASE +
 * MMU_SECTION_BYTES; l2_table the address of l2, 1 KB aligned. A layout outside them gives a wrong
 * map, never a write outside the tables. Pure function, no hardware access.
 * Side effects: every entry of ttb and of l2 is written; nothing else.
 */
void mmu_table_build(uint32_t ttb[MMU_SECTION_COUNT], uint32_t l2[MMU_PAGES_PER_SECTION],
                     const mmu_layout_t *layout);

#endif /* BSP_MMU_TABLE_H */
