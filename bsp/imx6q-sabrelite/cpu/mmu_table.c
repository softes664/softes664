/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Translation table builder of the memory map (mmu_table.h): pure C, no register access,
 * host-tested (tests/bsp/test_mmu_table.c); the map of mmu.h in 1 MB sections and the 4 KB pages
 * of the image section. Module mmu_table; mmu.c installs the tables. Details: mmu.h, mmu_table.h.
 */
#include <stdbool.h>
#include <stdint.h>
#include "mmu.h"
#include "mmu_table.h"

struct mmu_region {
    uint32_t base;      /* 1 MB aligned */
    uint32_t sections;
    uint32_t attr;
};

/* Attributes of the small page at `page` (page aligned, inside the image section) for the layout;
 * MMU_ATTR_FAULT for a guard page and every page outside the image. Compares only, no access
 * through any address. */
/* Implements: LLR-BSP-065 */
static uint32_t mmu_page_attr(uint32_t page, const mmu_layout_t *layout)
{
    uint32_t attr;
    bool guard = false;
    uint32_t k;

    for (k = 0u; k < MMU_LAYOUT_GUARD_COUNT; k++) {
        if (page == layout->guard[k]) {
            guard = true;
        }
    }
    if (page < layout->image_base) {
        attr = MMU_ATTR_FAULT;
    } else if (page < layout->rodata_start) {
        attr = MMU_ATTR_PAGE_CODE;
    } else if (page < layout->data_start) {
        attr = MMU_ATTR_PAGE_RODATA;
    } else if ((page < layout->image_end) && !guard) {
        attr = MMU_ATTR_PAGE_DATA;
    } else {
        attr = MMU_ATTR_FAULT;
    }
    return attr;
}

/* Implements: LLR-BSP-060, LLR-BSP-061, LLR-BSP-062, LLR-BSP-063, LLR-BSP-064, LLR-BSP-065,
 * LLR-BSP-066, LLR-BSP-223 */
void mmu_table_build(uint32_t ttb[MMU_SECTION_COUNT], uint32_t l2[MMU_PAGES_PER_SECTION],
                     const mmu_layout_t *layout)
{
    /* Board memory map, see mmu.h. Sections not listed are faults; a later region of the list
     * replaces the entries of an earlier one (the configuration region inside the DDR part). */
    static const struct mmu_region regions[] = {
        { MMU_DEV_BASE,    MMU_DEV_SIZE >> MMU_SECTION_SHIFT,    MMU_ATTR_DEVICE       },
        { MMU_DDR_WB_BASE, MMU_DDR_WB_SIZE >> MMU_SECTION_SHIFT, MMU_ATTR_NORMAL_WB_XN },
        { MMU_CFG_BASE,    MMU_CFG_SIZE >> MMU_SECTION_SHIFT,    MMU_ATTR_NORMAL_WB_RO },
        { MMU_RXDMA_BASE,  MMU_RXDMA_SIZE >> MMU_SECTION_SHIFT,  MMU_ATTR_NORMAL_NC    },
        { MMU_DMA_BASE,    MMU_DMA_SIZE >> MMU_SECTION_SHIFT,    MMU_ATTR_NORMAL_NC    },
    };
    uint32_t i;
    uint32_t r;

    for (i = 0u; i < MMU_SECTION_COUNT; i++) {
        ttb[i] = MMU_ATTR_FAULT;
    }
    for (r = 0u; r < (sizeof(regions) / sizeof(regions[0])); r++) {
        const uint32_t first = regions[r].base >> MMU_SECTION_SHIFT;
        for (i = 0u; i < regions[r].sections; i++) {
            const uint32_t idx = first + i;
            ttb[idx] = (idx << MMU_SECTION_SHIFT) | regions[r].attr;
        }
    }
    /* Image section: coarse descriptor of the second-level table (domain 0). */
    ttb[MMU_IMAGE_SECTION_BASE >> MMU_SECTION_SHIFT] =
        (layout->l2_table & MMU_L1_COARSE_BASE_MASK) | MMU_L1_COARSE;
    /* One entry per page of the image section, classified by its address only. */
    for (i = 0u; i < MMU_PAGES_PER_SECTION; i++) {
        const uint32_t page = MMU_IMAGE_SECTION_BASE + (i << MMU_PAGE_SHIFT);
        const uint32_t attr = mmu_page_attr(page, layout);
        l2[i] = (attr == MMU_ATTR_FAULT) ? MMU_ATTR_FAULT : (page | attr);
    }
}
