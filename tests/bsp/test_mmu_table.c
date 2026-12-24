/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: first- and second-level translation tables for the SABRE Lite map. */
#include <stdint.h>
#include "unity.h"
#include "mmu.h"
#include "mmu_table.h"

/* Second-level table with sentinel words after it: the builder must write exactly the 256 entries
 * of the image section (LLR-BSP-065). */
#define L2_SENTINELS    16u
#define FILL            0xDEADBEEFu

/* Test layout (page aligned, ordered, inside the image section: the preconditions of
 * mmu_table_build()): code pages 0..4, read-only data pages 5..6, data from page 7, guard pages
 * 0x10, 0x12, 0x14, 0x16, 0x18, 0x1E (FIQ .. SVC), image end page 0x24; second-level table address
 * as the builder only stores it (not dereferenced): L2_ADDR is not the address of `l2`, so the
 * coarse descriptor tests show that the builder takes layout->l2_table verbatim (mmu_init() passes
 * mmu_l2_table and the layout word of the same linker symbol, LLR-BSP-064). */
#define SEC             0x10800000u
#define PAGE(n)         (SEC + ((uint32_t)(n) * 0x1000u))
#define L2_ADDR         0x10812C00u

/* Descriptor fields checked by the tests (ARM ARM B3.5.1; literal masks, independent of the
 * builder's names): section AP[2] bit 15 and AP[1:0] bits 11:10, TEX 14:12, C 3, B 2; small page
 * AP[2] bit 9 and AP[1:0] bits 5:4, nG 11, S 10, TEX 8:6, C 3, B 2, bit 1 (small page). */
#define T_SECT_AP_MASK  0x00008C00u
#define T_SECT_AP_RW    0x00000C00u     /* AP[2:0] 011 */
#define T_SECT_AP_RO    0x00008400u     /* AP[2:0] 101 */
#define T_SECT_XN       0x00000010u
#define T_SECT_TEX_C_B  0x0000700Cu
#define T_SECT_WB       0x0000100Cu     /* TEX 001, C, B */
#define T_PAGE_AP_MASK  0x00000230u
#define T_PAGE_AP_RO    0x00000210u     /* AP[2:0] 101 */
#define T_PAGE_AP_RW    0x00000010u     /* AP[2:0] 001 */
#define T_PAGE_XN       0x00000001u
#define T_PAGE_ATTR     0x00000DCEu     /* nG, S, TEX, C, B, small page bit */
#define T_PAGE_WB       0x0000004Eu     /* TEX 001, C, B, small page; S 0, nG 0 */

static uint32_t ttb[MMU_SECTION_COUNT];
static uint32_t l2[MMU_PAGES_PER_SECTION + L2_SENTINELS];
static mmu_layout_t layout;

static uint32_t entry(uint32_t addr)
{
    return ttb[addr >> MMU_SECTION_SHIFT];
}

static uint32_t page_entry(uint32_t addr)
{
    return l2[(addr - SEC) >> 12];
}

static void layout_default(mmu_layout_t *l)
{
    l->image_base = PAGE(0x00u);
    l->rodata_start = PAGE(0x05u);
    l->data_start = PAGE(0x07u);
    l->image_end = PAGE(0x24u);
    l->l2_table = L2_ADDR;
    l->guard[0] = PAGE(0x10u);
    l->guard[1] = PAGE(0x12u);
    l->guard[2] = PAGE(0x14u);
    l->guard[3] = PAGE(0x16u);
    l->guard[4] = PAGE(0x18u);
    l->guard[5] = PAGE(0x1Eu);
}

static void fill_and_build(void)
{
    uint32_t i;
    for (i = 0u; i < MMU_SECTION_COUNT; i++) {
        ttb[i] = FILL;                  /* builder must overwrite every entry */
    }
    for (i = 0u; i < (MMU_PAGES_PER_SECTION + L2_SENTINELS); i++) {
        l2[i] = FILL;
    }
    mmu_table_build(ttb, l2, &layout);
}

void setUp(void)
{
    layout_default(&layout);
    fill_and_build();
}

void tearDown(void)
{
}

/* LLR-BSP-060: the section at address 0 is not mapped. */
static void test_null_section_faults(void)
{
    TEST_ASSERT_EQUAL_HEX32(MMU_ATTR_FAULT, entry(0x00000000u));
}

/* LLR-BSP-061: peripheral sections are Device memory, execute never. */
static void test_peripherals_are_device_xn(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00100000u | MMU_ATTR_DEVICE, entry(0x00100000u));
    TEST_ASSERT_EQUAL_HEX32(0x00A00000u | MMU_ATTR_DEVICE, entry(0x00A00000u));  /* GIC */
    TEST_ASSERT_EQUAL_HEX32(0x02100000u | MMU_ATTR_DEVICE, entry(0x021E8000u));  /* UART2 */
    TEST_ASSERT_EQUAL_HEX32(0x0FF00000u | MMU_ATTR_DEVICE, entry(0x0FF00000u));
    TEST_ASSERT_BITS_HIGH(T_SECT_XN, entry(0x021E8000u));
}

/* LLR-BSP-062: DDR sections are Normal write-back memory, read/write, execute-never (first, last
 * below the RX DMA region, around the image section and around the configuration region). */
static void test_ddr_is_cacheable_and_xn(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x10000000u | MMU_ATTR_NORMAL_WB_XN, entry(0x10000000u));
    TEST_ASSERT_EQUAL_HEX32(0x10700000u | MMU_ATTR_NORMAL_WB_XN, entry(0x10700000u));
    TEST_ASSERT_EQUAL_HEX32(0x10900000u | MMU_ATTR_NORMAL_WB_XN, entry(0x10900000u));
    TEST_ASSERT_EQUAL_HEX32(0x10F00000u | MMU_ATTR_NORMAL_WB_XN, entry(0x10F00000u));
    TEST_ASSERT_EQUAL_HEX32(0x11100000u | MMU_ATTR_NORMAL_WB_XN, entry(0x11100000u));
    TEST_ASSERT_EQUAL_HEX32(0x4FD00000u | MMU_ATTR_NORMAL_WB_XN, entry(0x4FD00000u));
    TEST_ASSERT_BITS_HIGH(T_SECT_XN, entry(0x10000000u));
    TEST_ASSERT_BITS(T_SECT_AP_MASK, T_SECT_AP_RW, entry(0x10000000u));
    TEST_ASSERT_BITS(T_SECT_TEX_C_B, T_SECT_WB, entry(0x4FD00000u));
}

/* LLR-BSP-066: the configuration region is Normal write-back, read-only at PL1 (AP[2] = 1,
 * AP[1:0] = 01), execute-never; the sections next to it are read/write. */
static void test_cfg_region_read_only(void)
{
    const uint32_t last = MMU_CFG_BASE + MMU_CFG_SIZE - MMU_SECTION_BYTES;

    TEST_ASSERT_EQUAL_HEX32(MMU_CFG_BASE | MMU_ATTR_NORMAL_WB_RO, entry(MMU_CFG_BASE));
    TEST_ASSERT_EQUAL_HEX32(last | MMU_ATTR_NORMAL_WB_RO, entry(last));
    TEST_ASSERT_BITS(T_SECT_AP_MASK, T_SECT_AP_RO, entry(MMU_CFG_BASE));
    TEST_ASSERT_BITS(T_SECT_AP_MASK, T_SECT_AP_RO, entry(last));
    TEST_ASSERT_BITS_HIGH(T_SECT_XN, entry(MMU_CFG_BASE));
    TEST_ASSERT_BITS(T_SECT_TEX_C_B, T_SECT_WB, entry(MMU_CFG_BASE));
    TEST_ASSERT_BITS(T_SECT_AP_MASK, T_SECT_AP_RW, entry(MMU_CFG_BASE - MMU_SECTION_BYTES));
    TEST_ASSERT_BITS(T_SECT_AP_MASK, T_SECT_AP_RW, entry(MMU_CFG_BASE + MMU_CFG_SIZE));
    TEST_ASSERT_EQUAL_HEX32(0x11000000u, MMU_CFG_BASE);
}

/* LLR-BSP-064: the image section entry is a coarse page table descriptor, domain 0, with the
 * second-level table address of the layout. */
static void test_image_section_coarse(void)
{
    TEST_ASSERT_EQUAL_HEX32(L2_ADDR | MMU_L1_COARSE, entry(MMU_IMAGE_SECTION_BASE));
    TEST_ASSERT_EQUAL_HEX32(0x10812C01u, entry(0x10800000u));
    TEST_ASSERT_EQUAL_HEX32(0x0u, entry(MMU_IMAGE_SECTION_BASE) & 0x000003E0u);  /* domain, bit 9 */
    TEST_ASSERT_EQUAL_HEX32(0x10800000u, MMU_IMAGE_SECTION_BASE);
}

/* LLR-BSP-064: only bits 31:10 of the table address reach the descriptor. */
static void test_image_section_table_base_bits(void)
{
    layout.l2_table = 0x10813FFFu;
    fill_and_build();
    TEST_ASSERT_EQUAL_HEX32(0x10813C01u, entry(MMU_IMAGE_SECTION_BASE));
}

/* LLR-BSP-065: code pages (first and last) read-only at PL1 and executable. */
static void test_code_pages(void)
{
    TEST_ASSERT_EQUAL_HEX32(PAGE(0x00u) | MMU_ATTR_PAGE_CODE, page_entry(PAGE(0x00u)));
    TEST_ASSERT_EQUAL_HEX32(PAGE(0x04u) | MMU_ATTR_PAGE_CODE, page_entry(PAGE(0x04u)));
    TEST_ASSERT_BITS_LOW(T_PAGE_XN, page_entry(PAGE(0x00u)));
    TEST_ASSERT_BITS_LOW(T_PAGE_XN, page_entry(PAGE(0x04u)));
    TEST_ASSERT_BITS(T_PAGE_AP_MASK, T_PAGE_AP_RO, page_entry(PAGE(0x00u)));
    TEST_ASSERT_BITS(T_PAGE_AP_MASK, T_PAGE_AP_RO, page_entry(PAGE(0x04u)));
}

/* LLR-BSP-065: read-only data pages (first and last) read-only at PL1, execute-never. */
static void test_rodata_pages(void)
{
    TEST_ASSERT_EQUAL_HEX32(PAGE(0x05u) | MMU_ATTR_PAGE_RODATA, page_entry(PAGE(0x05u)));
    TEST_ASSERT_EQUAL_HEX32(PAGE(0x06u) | MMU_ATTR_PAGE_RODATA, page_entry(PAGE(0x06u)));
    TEST_ASSERT_BITS_HIGH(T_PAGE_XN, page_entry(PAGE(0x05u)));
    TEST_ASSERT_BITS_HIGH(T_PAGE_XN, page_entry(PAGE(0x06u)));
    TEST_ASSERT_BITS(T_PAGE_AP_MASK, T_PAGE_AP_RO, page_entry(PAGE(0x05u)));
    TEST_ASSERT_BITS(T_PAGE_AP_MASK, T_PAGE_AP_RO, page_entry(PAGE(0x06u)));
}

/* LLR-BSP-065: data pages (first, around each guard page, last) read/write at PL1 (AP[2] = 0,
 * AP[1:0] = 01), execute-never. */
static void test_data_pages(void)
{
    static const uint32_t pages[] = { 0x07u, 0x0Fu, 0x11u, 0x13u, 0x15u, 0x17u, 0x19u, 0x1Du,
                                      0x1Fu, 0x23u };
    uint32_t k;

    for (k = 0u; k < (sizeof(pages) / sizeof(pages[0])); k++) {
        TEST_ASSERT_EQUAL_HEX32(PAGE(pages[k]) | MMU_ATTR_PAGE_DATA, page_entry(PAGE(pages[k])));
    }
    TEST_ASSERT_BITS_HIGH(T_PAGE_XN, page_entry(PAGE(0x07u)));
    TEST_ASSERT_BITS_HIGH(T_PAGE_XN, page_entry(PAGE(0x23u)));
    TEST_ASSERT_BITS(T_PAGE_AP_MASK, T_PAGE_AP_RW, page_entry(PAGE(0x07u)));
    TEST_ASSERT_BITS(T_PAGE_AP_MASK, T_PAGE_AP_RW, page_entry(PAGE(0x23u)));
}

/* LLR-BSP-065: each of the six guard pages is a fault entry. */
static void test_guard_pages_fault(void)
{
    uint32_t k;

    for (k = 0u; k < MMU_LAYOUT_GUARD_COUNT; k++) {
        TEST_ASSERT_EQUAL_HEX32(MMU_ATTR_FAULT, page_entry(layout.guard[k]));
    }
}

/* LLR-BSP-065: every page from the image end to the end of the section is a fault entry. */
static void test_pages_above_image_end_fault(void)
{
    uint32_t i;

    for (i = 0x24u; i < MMU_PAGES_PER_SECTION; i++) {
        TEST_ASSERT_EQUAL_HEX32(MMU_ATTR_FAULT, l2[i]);
    }
}

/* LLR-BSP-065: every valid page entry is a small page of Normal write-back write-allocate memory
 * (TEX 001, C, B), not shared, global. */
static void test_valid_pages_normal_wb(void)
{
    uint32_t i;

    for (i = 0u; i < MMU_PAGES_PER_SECTION; i++) {
        if (l2[i] != MMU_ATTR_FAULT) {
            TEST_ASSERT_BITS(T_PAGE_ATTR, T_PAGE_WB, l2[i]);
        }
    }
}

/* LLR-BSP-065: one page per range (code, read-only data, data between the guard pages). */
static void test_one_page_per_range(void)
{
    uint32_t k;

    layout.image_base = PAGE(0u);
    layout.rodata_start = PAGE(1u);
    layout.data_start = PAGE(2u);
    for (k = 0u; k < MMU_LAYOUT_GUARD_COUNT; k++) {
        layout.guard[k] = PAGE(3u + (2u * k));      /* 3, 5, .., 13; data 2, 4, .., 14 */
    }
    layout.image_end = PAGE(15u);
    fill_and_build();
    TEST_ASSERT_EQUAL_HEX32(PAGE(0u) | 0x25Eu, l2[0]);
    TEST_ASSERT_EQUAL_HEX32(PAGE(1u) | 0x25Fu, l2[1]);
    for (k = 0u; k < MMU_LAYOUT_GUARD_COUNT; k++) {
        TEST_ASSERT_EQUAL_HEX32(PAGE(2u + (2u * k)) | 0x05Fu, l2[2u + (2u * k)]);
        TEST_ASSERT_EQUAL_HEX32(0u, l2[3u + (2u * k)]);
    }
    TEST_ASSERT_EQUAL_HEX32(PAGE(14u) | 0x05Fu, l2[14]);
    TEST_ASSERT_EQUAL_HEX32(0u, l2[15]);
}

/* LLR-BSP-065: pages below the image base are faults (image base above the section base). */
static void test_pages_below_image_base_fault(void)
{
    layout.image_base = PAGE(0x02u);
    fill_and_build();
    TEST_ASSERT_EQUAL_HEX32(0u, l2[0x00u]);
    TEST_ASSERT_EQUAL_HEX32(0u, l2[0x01u]);
    TEST_ASSERT_EQUAL_HEX32(PAGE(0x02u) | 0x25Eu, l2[0x02u]);
    TEST_ASSERT_EQUAL_HEX32(PAGE(0x04u) | 0x25Eu, l2[0x04u]);
    TEST_ASSERT_EQUAL_HEX32(PAGE(0x05u) | 0x25Fu, l2[0x05u]);
}

/* LLR-BSP-065: the image up to the last page of the section (image end = end of the section). */
static void test_image_up_to_section_end(void)
{
    layout.image_end = SEC + MMU_SECTION_BYTES;
    fill_and_build();
    TEST_ASSERT_EQUAL_HEX32(PAGE(0xFFu) | 0x05Fu, l2[0xFFu]);
    TEST_ASSERT_EQUAL_HEX32(FILL, l2[MMU_PAGES_PER_SECTION]);
}

/* LLR-BSP-065: a layout outside the precondition (image end and a guard page past the section)
 * writes only the 256 entries of the second-level table. */
static void test_layout_past_section_writes_only_table(void)
{
    uint32_t i;

    layout.image_end = SEC + (2u * MMU_SECTION_BYTES);
    layout.guard[5] = SEC + MMU_SECTION_BYTES + 0x1000u;
    fill_and_build();
    for (i = MMU_PAGES_PER_SECTION; i < (MMU_PAGES_PER_SECTION + L2_SENTINELS); i++) {
        TEST_ASSERT_EQUAL_HEX32(FILL, l2[i]);
    }
    for (i = 0u; i < MMU_PAGES_PER_SECTION; i++) {
        TEST_ASSERT_NOT_EQUAL_HEX32(FILL, l2[i]);
    }
}

/* LLR-BSP-060, 065: every entry of both tables is written, nothing after the second-level
 * table. */
static void test_every_entry_written(void)
{
    uint32_t i;
    for (i = 0u; i < MMU_SECTION_COUNT; i++) {
        TEST_ASSERT_NOT_EQUAL_HEX32(FILL, ttb[i]);
    }
    for (i = 0u; i < MMU_PAGES_PER_SECTION; i++) {
        TEST_ASSERT_NOT_EQUAL_HEX32(FILL, l2[i]);
    }
    for (i = MMU_PAGES_PER_SECTION; i < (MMU_PAGES_PER_SECTION + L2_SENTINELS); i++) {
        TEST_ASSERT_EQUAL_HEX32(FILL, l2[i]);
    }
}

/* LLR-BSP-063: the DMA section is Normal non-cacheable memory. */
static void test_dma_section_is_uncached(void)
{
    TEST_ASSERT_EQUAL_HEX32(MMU_DMA_BASE | MMU_ATTR_NORMAL_NC, entry(MMU_DMA_BASE));
    TEST_ASSERT_BITS_LOW(0x0000000Cu, entry(MMU_DMA_BASE));  /* C, B */
}

/* LLR-BSP-223: the first and last sections of the RX DMA region are Normal non-cacheable memory
 * (TEX 001, C 0, B 0), execute-never, read/write at PL1; the section below it is write-back DDR,
 * the section after it the DMA region. */
static void test_rxdma_region(void)
{
    const uint32_t last = MMU_RXDMA_BASE + MMU_RXDMA_SIZE - MMU_SECTION_BYTES;

    TEST_ASSERT_EQUAL_HEX32(MMU_RXDMA_BASE | MMU_ATTR_NORMAL_NC, entry(MMU_RXDMA_BASE));
    TEST_ASSERT_EQUAL_HEX32(last | MMU_ATTR_NORMAL_NC, entry(last));
    TEST_ASSERT_BITS(T_SECT_TEX_C_B, 0x00001000u, entry(MMU_RXDMA_BASE));
    TEST_ASSERT_BITS(T_SECT_TEX_C_B, 0x00001000u, entry(last));
    TEST_ASSERT_BITS_HIGH(T_SECT_XN, entry(MMU_RXDMA_BASE));
    TEST_ASSERT_BITS_HIGH(T_SECT_XN, entry(last));
    TEST_ASSERT_BITS(T_SECT_AP_MASK, T_SECT_AP_RW, entry(MMU_RXDMA_BASE));
    TEST_ASSERT_BITS(T_SECT_AP_MASK, T_SECT_AP_RW, entry(last));
    TEST_ASSERT_EQUAL_HEX32((MMU_RXDMA_BASE - MMU_SECTION_BYTES) | MMU_ATTR_NORMAL_WB_XN,
                            entry(MMU_RXDMA_BASE - MMU_SECTION_BYTES));
    TEST_ASSERT_EQUAL_HEX32(MMU_DMA_BASE, MMU_RXDMA_BASE + MMU_RXDMA_SIZE);
    TEST_ASSERT_EQUAL_HEX32(MMU_DMA_BASE | MMU_ATTR_NORMAL_NC,
                            entry(MMU_RXDMA_BASE + MMU_RXDMA_SIZE));
}

/* LLR-BSP-236, LLR-BSP-062: the core memory region starts at the end of the configuration region,
 * 4 MB, below the RX DMA region; every section of it is write-back, read/write, execute-never. */
static void test_core_region(void)
{
    uint32_t s;

    TEST_ASSERT_EQUAL_HEX32(0x11100000u, MMU_CORE_BASE);
    TEST_ASSERT_EQUAL_HEX32(0x00400000u, MMU_CORE_SIZE);
    TEST_ASSERT_EQUAL_HEX32(MMU_CFG_BASE + MMU_CFG_SIZE, MMU_CORE_BASE);
    TEST_ASSERT_TRUE((MMU_CORE_BASE + MMU_CORE_SIZE) <= MMU_RXDMA_BASE);
    for (s = MMU_CORE_BASE; s < (MMU_CORE_BASE + MMU_CORE_SIZE); s += MMU_SECTION_BYTES) {
        TEST_ASSERT_EQUAL_HEX32(s | MMU_ATTR_NORMAL_WB_XN, entry(s));
        TEST_ASSERT_BITS(T_SECT_TEX_C_B, T_SECT_WB, entry(s));
        TEST_ASSERT_BITS(T_SECT_AP_MASK, T_SECT_AP_RW, entry(s));
        TEST_ASSERT_BITS_HIGH(T_SECT_XN, entry(s));
    }
}

/* LLR-BSP-060: sections above DDR are not mapped. */
static void test_above_ddr_faults(void)
{
    TEST_ASSERT_EQUAL_HEX32(MMU_ATTR_FAULT, entry(0x50000000u));
    TEST_ASSERT_EQUAL_HEX32(MMU_ATTR_FAULT, entry(0xFFF00000u));
}

/* LLR-BSP-053, 054: the named bases and sizes have the values of the map. */
static void test_named_region_values(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00100000u, MMU_DEV_BASE);
    TEST_ASSERT_EQUAL_HEX32(0x0FF00000u, MMU_DEV_SIZE);
    TEST_ASSERT_EQUAL_HEX32(0x10000000u, MMU_DDR_WB_BASE);
    TEST_ASSERT_EQUAL_HEX32(0x3FE00000u, MMU_DDR_WB_SIZE);
    TEST_ASSERT_EQUAL_HEX32(0x4FF00000u, MMU_DMA_BASE);
    TEST_ASSERT_EQUAL_HEX32(0x00100000u, MMU_DMA_SIZE);
    TEST_ASSERT_EQUAL_HEX32(4096u, MMU_PAGE_BYTES);
    TEST_ASSERT_EQUAL_HEX32(256u, MMU_PAGES_PER_SECTION);
    TEST_ASSERT_EQUAL_UINT32(11u, MMU_LAYOUT_WORDS);
}

/* LLR-BSP-222: the RX DMA region of the default build (RX_DMA_BYTES not set): 1 MB directly below
 * the DMA region. */
static void test_rxdma_region_values(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00100000u, MMU_RXDMA_SIZE);
    TEST_ASSERT_EQUAL_HEX32(0x4FE00000u, MMU_RXDMA_BASE);
    TEST_ASSERT_EQUAL_HEX32(MMU_DMA_BASE - MMU_RXDMA_SIZE, MMU_RXDMA_BASE);
}

/* LLR-BSP-060, 061: the last section below the device region faults; its first and last sections
 * are device sections. */
static void test_device_region_boundaries(void)
{
    const uint32_t last = MMU_DEV_BASE + MMU_DEV_SIZE - MMU_SECTION_BYTES;

    TEST_ASSERT_EQUAL_HEX32(MMU_ATTR_FAULT, entry(MMU_DEV_BASE - MMU_SECTION_BYTES));
    TEST_ASSERT_EQUAL_HEX32(MMU_DEV_BASE | MMU_ATTR_DEVICE, entry(MMU_DEV_BASE));
    TEST_ASSERT_EQUAL_HEX32(last | MMU_ATTR_DEVICE, entry(last));
    TEST_ASSERT_EQUAL_HEX32(0x0FF00000u, last);
}

/* LLR-BSP-062: the write-back DDR region starts right after the device region and ends right
 * below the RX DMA region. */
static void test_ddr_region_boundaries(void)
{
    const uint32_t last = MMU_DDR_WB_BASE + MMU_DDR_WB_SIZE - MMU_SECTION_BYTES;

    TEST_ASSERT_EQUAL_HEX32(MMU_DEV_BASE + MMU_DEV_SIZE, MMU_DDR_WB_BASE);
    TEST_ASSERT_EQUAL_HEX32(MMU_DDR_WB_BASE | MMU_ATTR_NORMAL_WB_XN, entry(MMU_DDR_WB_BASE));
    TEST_ASSERT_EQUAL_HEX32(last | MMU_ATTR_NORMAL_WB_XN, entry(last));
    TEST_ASSERT_EQUAL_HEX32(0x4FD00000u, last);
    TEST_ASSERT_EQUAL_HEX32(MMU_RXDMA_BASE, MMU_DDR_WB_BASE + MMU_DDR_WB_SIZE);
}

/* LLR-BSP-063, 060: the DMA region's first and last sections are non-cacheable; the section after
 * it faults. */
static void test_dma_region_boundaries(void)
{
    const uint32_t last = MMU_DMA_BASE + MMU_DMA_SIZE - MMU_SECTION_BYTES;
    const uint32_t after = MMU_DMA_BASE + MMU_DMA_SIZE;

    TEST_ASSERT_EQUAL_HEX32(MMU_DMA_BASE | MMU_ATTR_NORMAL_NC, entry(MMU_DMA_BASE));
    TEST_ASSERT_EQUAL_HEX32(last | MMU_ATTR_NORMAL_NC, entry(last));
    TEST_ASSERT_EQUAL_HEX32(MMU_ATTR_FAULT, entry(after));
    TEST_ASSERT_EQUAL_HEX32(0x50000000u, after);
}

/* LLR-BSP-060..064, 066, 223: the whole first-level table against a hand-written expectation
 * (literal values: device 0x001..0x0FF 0xC16, DDR 0x100..0x4FD 0x1C1E (XN) except the image section
 * 0x108 (coarse, the table address | 1) and the configuration region 0x110 0x941E (read-only, XN),
 * RX DMA 0x4FE and DMA 0x4FF 0x1C12, every other section a fault). */
static void test_whole_first_level_table(void)
{
    uint32_t i;

    for (i = 0u; i < MMU_SECTION_COUNT; i++) {
        uint32_t expected;
        if ((i >= 0x001u) && (i <= 0x0FFu)) {
            expected = (i << 20) | 0x00000C16u;
        } else if (i == 0x108u) {
            expected = 0x10812C01u;
        } else if (i == 0x110u) {
            expected = (i << 20) | 0x0000941Eu;
        } else if ((i >= 0x100u) && (i <= 0x4FDu)) {
            expected = (i << 20) | 0x00001C1Eu;
        } else if ((i == 0x4FEu) || (i == 0x4FFu)) {
            expected = (i << 20) | 0x00001C12u;
        } else {
            expected = 0u;
        }
        TEST_ASSERT_EQUAL_HEX32(expected, ttb[i]);
    }
}

/* LLR-BSP-065: the whole second-level table of the test layout against a hand-written expectation
 * (literal values: code 0x25E (AP[2:0] 101, TEX 001 C B), read-only data 0x25F (and XN), data
 * 0x05F (AP[2:0] 001, XN), guard pages and the pages from the image end a fault). */
static void test_whole_second_level_table(void)
{
    uint32_t i;

    for (i = 0u; i < MMU_PAGES_PER_SECTION; i++) {
        uint32_t expected;
        if (i <= 0x04u) {
            expected = 0x10800000u + (i << 12) + 0x25Eu;
        } else if (i <= 0x06u) {
            expected = 0x10800000u + (i << 12) + 0x25Fu;
        } else if ((i == 0x10u) || (i == 0x12u) || (i == 0x14u) || (i == 0x16u) ||
                   (i == 0x18u) || (i == 0x1Eu)) {
            expected = 0u;
        } else if (i <= 0x23u) {
            expected = 0x10800000u + (i << 12) + 0x05Fu;
        } else {
            expected = 0u;
        }
        TEST_ASSERT_EQUAL_HEX32(expected, l2[i]);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_null_section_faults);
    RUN_TEST(test_peripherals_are_device_xn);
    RUN_TEST(test_ddr_is_cacheable_and_xn);
    RUN_TEST(test_cfg_region_read_only);
    RUN_TEST(test_image_section_coarse);
    RUN_TEST(test_image_section_table_base_bits);
    RUN_TEST(test_code_pages);
    RUN_TEST(test_rodata_pages);
    RUN_TEST(test_data_pages);
    RUN_TEST(test_guard_pages_fault);
    RUN_TEST(test_pages_above_image_end_fault);
    RUN_TEST(test_valid_pages_normal_wb);
    RUN_TEST(test_one_page_per_range);
    RUN_TEST(test_pages_below_image_base_fault);
    RUN_TEST(test_image_up_to_section_end);
    RUN_TEST(test_layout_past_section_writes_only_table);
    RUN_TEST(test_every_entry_written);
    RUN_TEST(test_dma_section_is_uncached);
    RUN_TEST(test_above_ddr_faults);
    RUN_TEST(test_named_region_values);
    RUN_TEST(test_rxdma_region_values);
    RUN_TEST(test_rxdma_region);
    RUN_TEST(test_core_region);
    RUN_TEST(test_device_region_boundaries);
    RUN_TEST(test_ddr_region_boundaries);
    RUN_TEST(test_dma_region_boundaries);
    RUN_TEST(test_whole_first_level_table);
    RUN_TEST(test_whole_second_level_table);
    return UNITY_END();
}
