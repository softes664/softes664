/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Image linked and loaded at the U-Boot `loadaddr` in DDR (0x10800000). */
/* Implements: LLR-BSP-120 */
OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(_start)

MEMORY
{
    DDR (rwx) : ORIGIN = 0x10800000, LENGTH = 8M
    /* Non-cacheable DMA region of mmu.h (MMU_DMA_BASE / MMU_DMA_SIZE, checked below). */
    /* Implements: LLR-BSP-123 */
    DMA (rw)  : ORIGIN = 0x4FF00000, LENGTH = 1M
    /* Configuration region of mmu.h (MMU_CFG_BASE / MMU_CFG_SIZE, checked below): the configuration
     * table is loaded there before the image; nothing of the image is placed in it. */
    /* Implements: LLR-BSP-126 */
    CFG (r)   : ORIGIN = 0x11000000, LENGTH = 1M
    /* RX DMA region of mmu.h (MMU_RXDMA_BASE / MMU_RXDMA_SIZE: RX_DMA_BYTES directly below the DMA
     * region, checked below): the RX DMA area kept by the BSP for its receive driver, not
     * implemented yet; nothing of the image is placed in it, not loaded, not cleared by startup.
     * Literal values as the DMA and CFG regions: a build with another RX_DMA_BYTES stops at the
     * check below until these values are changed too. */
    /* Implements: LLR-BSP-224 */
    RXDMA (rw) : ORIGIN = 0x4FE00000, LENGTH = 1M
    /* Core memory region of mmu.h (MMU_CORE_BASE / MMU_CORE_SIZE: CORE_MEM_BYTES directly above the
     * configuration region, checked below): the storage the board gives to core/, the output
     * section .core_bss below and nothing else. Literal values as the other regions: a build with
     * another CORE_MEM_BYTES stops at the check below until these values are changed too. */
    /* Implements: LLR-BSP-237 */
    CORE (rw) : ORIGIN = 0x11100000, LENGTH = 4M
}

/* Start of the configuration region: the object mmu_cfg_region of mmu.h (read by the board
 * binding, board_config_area()). */
/* Implements: LLR-BSP-126 */
mmu_cfg_region = ABSOLUTE(ORIGIN(CFG));

/* Start of the RX DMA region: the object mmu_rxdma_region of mmu.h (for the receive driver of the
 * BSP, not implemented yet). */
/* Implements: LLR-BSP-224 */
mmu_rxdma_region = ABSOLUTE(ORIGIN(RXDMA));

/* TX pool: the object mmu_tx_pool of mmu.h (laid out by the netif binding, netif_tx_layout()) at
 * the origin of the DMA region plus MMU_TX_POOL_OFFSET (__mmu_tx_pool_offset, passed by the
 * Makefile), outside every output section: no input section placed in it, not loaded, not cleared
 * by startup (core/ initialises what it uses). Checked below. */
/* Implements: LLR-BSP-230 */
mmu_tx_pool = ABSOLUTE(ORIGIN(DMA) + __mmu_tx_pool_offset);

/* Page layout of the image: bytes of one small page and of the image section, the
 * 1 MB section at the origin of DDR that holds the whole image (mmu.h MMU_PAGE_BYTES,
 * MMU_SECTION_BYTES, MMU_IMAGE_SECTION_BASE, checked below). */
/* Implements: LLR-BSP-210 */
PAGE_BYTES = 4K;
IMAGE_SECTION_BYTES = 1M;
/* Bytes and alignment of the second-level table mmu_l2_table (mmu.h: MMU_PAGES_PER_SECTION words
 * of 4 bytes, 1 KB), reserved in .bss below. */
/* Implements: LLR-BSP-211 */
L2_TABLE_BYTES = (IMAGE_SECTION_BYTES / PAGE_BYTES) * 4;

/* Bytes of one stack guard slot (two 32-bit words; bsp_stack.h BSP_STACK_GUARD_BYTES, checked
 * below) and of each usable stack area. */
/* Implements: LLR-BSP-121 */
STACK_GUARD_BYTES = 8;
STACK_FIQ_BYTES = 1K;
STACK_IRQ_BYTES = 1K;
STACK_ABT_BYTES = 1K;
STACK_UND_BYTES = 1K;
STACK_SYS_BYTES = 4K;
STACK_SVC_BYTES = 16K;

/* enet_dma.c: ENET_TX_RING_SIZE (32) enhanced descriptors of 32 bytes + 32 buffers of 1536
 * bytes (50176). */
/* Implements: LLR-BSP-125 */
ENET_DMA_BYTES = 32 * 32 + 32 * 1536;

SECTIONS
{
    .text : ALIGN(32)
    {
        KEEP(*(.text.start))
        *(.text .text.*)
        /* ARM linker stubs (ARM/Thumb interworking glue, VFP11 erratum veneers, ARMv4 BX
         * veneers), created by the linker itself; empty in every image (BL to Thumb code becomes
         * BLX on ARMv7, no VFP code). Placed at the end of .text as in the default GNU ld
         * script, so a stub the linker ever needs stays inside the image code. */
        /* Implements: LLR-BSP-129 */
        *(.glue_7t) *(.glue_7) *(.vfp11_veneer) *(.v4_bx)
    } > DDR

    /* Read-only data from a page boundary (the code pages below it stay executable, the pages from
     * here on are execute-never). */
    /* Implements: LLR-BSP-210 */
    .rodata : ALIGN(PAGE_BYTES)
    {
        __rodata_start = .;
        *(.rodata .rodata.*)
        /* Page layout of the image for mmu_init(): the object mmu_image_layout of mmu.h, words in
         * the order of the MMU_LAYOUT_* indices (image base, .rodata start, .data start, image
         * end, address of mmu_l2_table (.bss below), guard pages of the FIQ, IRQ, abort, undefined,
         * system and SVC stacks), checked below. */
        /* Implements: LLR-BSP-211 */
        . = ALIGN(4);
        mmu_image_layout = .;
        LONG(ORIGIN(DDR))
        LONG(__rodata_start)
        LONG(__data_start)
        LONG(__image_end)
        LONG(mmu_l2_table)
        LONG(__stack_fiq_guard_page)
        LONG(__stack_irq_guard_page)
        LONG(__stack_abt_guard_page)
        LONG(__stack_und_guard_page)
        LONG(__stack_sys_guard_page)
        LONG(__stack_svc_guard_page)
        __mmu_image_layout_end = .;
    } > DDR

    /* Data from a page boundary: .data, .bss and .stacks are read/write and execute-never. */
    /* Implements: LLR-BSP-210 */
    .data : ALIGN(PAGE_BYTES)
    {
        __data_start = .;
        *(.data .data.*)
    } > DDR

    /*
     * DMA memory: the only object of enet_dma.c at the start of the DMA region, up to
     * __enet_dma_end, nothing else (the TX pool mmu_tx_pool follows outside every output section,
     * above). Listed before .bss so that its .bss is not taken by the .bss wildcard. Not cleared by
     * startup (enet_init() initialises it). Bus addresses in enet_dma.c rely on the start address
     * checked below.
     */
    /* Implements: LLR-BSP-123 */
    .dma (NOLOAD) :
    {
        __enet_dma_start = .;
        KEEP(*enet_dma.c.o(.bss .bss.* COMMON))
        __enet_dma_end = .;
    } > DMA
    /* __mmu_dma_base / __mmu_dma_size: the mmu.h values, passed by the Makefile (--defsym). */
    /* Implements: LLR-BSP-124 */
    ASSERT(ORIGIN(DMA) == __mmu_dma_base, "link.ld: DMA region origin differs from MMU_DMA_BASE")
    ASSERT(LENGTH(DMA) == __mmu_dma_size, "link.ld: DMA region length differs from MMU_DMA_SIZE")
    /* .dma start, alignment, enet_dma.c content and size. */
    /* Implements: LLR-BSP-125 */
    ASSERT(__enet_dma_start == ORIGIN(DMA), "enet_dma: .dma not at the start of the DMA region")
    ASSERT(__enet_dma_start % 16 == 0, "enet_dma: .dma not 16-byte aligned")
    ASSERT(__enet_dma_end - __enet_dma_start == ENET_DMA_BYTES, "enet_dma: unexpected .dma content")
    ASSERT(SIZEOF(.dma) <= LENGTH(DMA), "enet_dma: .dma larger than the DMA region")
    /* TX pool: at MMU_TX_POOL_BASE (__mmu_tx_pool_base), above the end of .dma, and its
     * TX_POOL_BYTES (__tx_pool_bytes) within the DMA region; the mmu.h values passed by the
     * Makefile (--defsym). */
    /* Implements: LLR-BSP-231 */
    ASSERT(mmu_tx_pool == __mmu_tx_pool_base, "link.ld: mmu_tx_pool differs from MMU_TX_POOL_BASE")
    ASSERT(__enet_dma_end <= mmu_tx_pool, "link.ld: .dma ends above mmu_tx_pool")
    ASSERT(mmu_tx_pool + __tx_pool_bytes <= ORIGIN(DMA) + LENGTH(DMA),
           "link.ld: TX pool ends above the DMA region")

    /* __mmu_cfg_base / __mmu_cfg_size: the mmu.h values, passed by the Makefile (--defsym); the
     * CFG region lies wholly outside the image region DDR. */
    /* Implements: LLR-BSP-127 */
    ASSERT(ORIGIN(CFG) == __mmu_cfg_base, "link.ld: CFG region origin differs from MMU_CFG_BASE")
    ASSERT(LENGTH(CFG) == __mmu_cfg_size, "link.ld: CFG region length differs from MMU_CFG_SIZE")
    ASSERT((ORIGIN(CFG) >= ORIGIN(DDR) + LENGTH(DDR)) || (ORIGIN(CFG) + LENGTH(CFG) <= ORIGIN(DDR)),
           "link.ld: CFG region overlaps the image region")

    /* __mmu_rxdma_base / __mmu_rxdma_size: the mmu.h values, passed by the Makefile (--defsym); the
     * RXDMA region lies wholly outside the DMA, CFG and image regions. */
    /* Implements: LLR-BSP-225 */
    ASSERT(ORIGIN(RXDMA) == __mmu_rxdma_base,
           "link.ld: RXDMA region origin differs from MMU_RXDMA_BASE")
    ASSERT(LENGTH(RXDMA) == __mmu_rxdma_size,
           "link.ld: RXDMA region length differs from MMU_RXDMA_SIZE")
    ASSERT((ORIGIN(RXDMA) >= ORIGIN(DMA) + LENGTH(DMA))
           || (ORIGIN(RXDMA) + LENGTH(RXDMA) <= ORIGIN(DMA)),
           "link.ld: RXDMA region overlaps the DMA region")
    ASSERT((ORIGIN(RXDMA) >= ORIGIN(CFG) + LENGTH(CFG))
           || (ORIGIN(RXDMA) + LENGTH(RXDMA) <= ORIGIN(CFG)),
           "link.ld: RXDMA region overlaps the CFG region")
    ASSERT((ORIGIN(RXDMA) >= ORIGIN(DDR) + LENGTH(DDR))
           || (ORIGIN(RXDMA) + LENGTH(RXDMA) <= ORIGIN(DDR)),
           "link.ld: RXDMA region overlaps the image region")

    /* __mmu_core_base / __mmu_core_size: the mmu.h values, passed by the Makefile (--defsym); the
     * CORE region lies wholly outside the image, CFG, RXDMA and DMA regions. */
    /* Implements: LLR-BSP-238 */
    ASSERT(ORIGIN(CORE) == __mmu_core_base,
           "link.ld: CORE region origin differs from MMU_CORE_BASE")
    ASSERT(LENGTH(CORE) == __mmu_core_size,
           "link.ld: CORE region length differs from MMU_CORE_SIZE")
    ASSERT((ORIGIN(CORE) >= ORIGIN(DDR) + LENGTH(DDR))
           || (ORIGIN(CORE) + LENGTH(CORE) <= ORIGIN(DDR)),
           "link.ld: CORE region overlaps the image region")
    ASSERT((ORIGIN(CORE) >= ORIGIN(CFG) + LENGTH(CFG))
           || (ORIGIN(CORE) + LENGTH(CORE) <= ORIGIN(CFG)),
           "link.ld: CORE region overlaps the CFG region")
    ASSERT((ORIGIN(CORE) >= ORIGIN(RXDMA) + LENGTH(RXDMA))
           || (ORIGIN(CORE) + LENGTH(CORE) <= ORIGIN(RXDMA)),
           "link.ld: CORE region overlaps the RXDMA region")
    ASSERT((ORIGIN(CORE) >= ORIGIN(DMA) + LENGTH(DMA))
           || (ORIGIN(CORE) + LENGTH(CORE) <= ORIGIN(DMA)),
           "link.ld: CORE region overlaps the DMA region")

    /* Storage of core/: the zero-initialised data of board_storage.c at the start of the CORE
     * region, not loaded, cleared by startup from __core_bss_start to __core_bss_end. Listed
     * before .bss as .dma. No KEEP: an image that does not call board_storage() holds nothing here
     * (equal bounds). */
    /* Implements: LLR-BSP-237 */
    .core_bss (NOLOAD) : ALIGN(4)
    {
        __core_bss_start = .;
        *board_storage.c.o(.bss .bss.* COMMON)
        . = ALIGN(4);
        __core_bss_end = .;
    } > CORE
    /* Implements: LLR-BSP-238 */
    ASSERT(__core_bss_end <= ORIGIN(CORE) + LENGTH(CORE),
           "link.ld: the storage of core/ ends above the CORE region")

    /* Zero-initialised data, cleared by startup. */
    /* Implements: LLR-BSP-122 */
    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        /* Second-level translation table of the image section: the object mmu_l2_table of mmu.h
         * (written by mmu_init() only), defined here, not in a C file, so that its address is a
         * word of mmu_image_layout without a pointer-to-integer conversion; cleared with .bss. */
        /* Implements: LLR-BSP-211 */
        . = ALIGN(L2_TABLE_BYTES);
        mmu_l2_table = .;
        . += L2_TABLE_BYTES;
        . = ALIGN(4);
        __bss_end = .;
    } > DDR

    /* One stack per processor mode, from a page boundary: each a guard page of PAGE_BYTES (mapped
     * as a fault by mmu_init(): an access aborts), directly followed by a guard slot of
     * STACK_GUARD_BYTES (two words, bsp_stack.h BSP_STACK_GUARD_BYTES; the guard words written by
     * bsp_init() and checked at every watchdog service) and the usable area, which ends at the top
     * address (stacks grow down: an overflow that writes word by word reaches the guard slot
     * first; a frame opened by one `sub sp` larger than the slot can skip it and then aborts in
     * the guard page). The rest of the last page of an area stays unused (read/write); the next
     * guard page starts at the next page boundary. The guard slot symbols are the objects
     * bsp_stack_guard_* of bsp_stack.h. The image ends at the page boundary after the SVC area.
     * Not cleared by startup. */
    /* Implements: LLR-BSP-121, LLR-BSP-210 */
    .stacks (NOLOAD) : ALIGN(PAGE_BYTES)
    {
        __stack_fiq_guard_page = .; . += PAGE_BYTES;
        bsp_stack_guard_fiq = .; . += STACK_GUARD_BYTES; . += STACK_FIQ_BYTES; __stack_fiq_top = .;
        . = ALIGN(PAGE_BYTES);
        __stack_irq_guard_page = .; . += PAGE_BYTES;
        bsp_stack_guard_irq = .; . += STACK_GUARD_BYTES; . += STACK_IRQ_BYTES; __stack_irq_top = .;
        . = ALIGN(PAGE_BYTES);
        __stack_abt_guard_page = .; . += PAGE_BYTES;
        bsp_stack_guard_abt = .; . += STACK_GUARD_BYTES; . += STACK_ABT_BYTES; __stack_abt_top = .;
        . = ALIGN(PAGE_BYTES);
        __stack_und_guard_page = .; . += PAGE_BYTES;
        bsp_stack_guard_und = .; . += STACK_GUARD_BYTES; . += STACK_UND_BYTES; __stack_und_top = .;
        . = ALIGN(PAGE_BYTES);
        __stack_sys_guard_page = .; . += PAGE_BYTES;
        bsp_stack_guard_sys = .; . += STACK_GUARD_BYTES; . += STACK_SYS_BYTES; __stack_sys_top = .;
        . = ALIGN(PAGE_BYTES);
        __stack_svc_guard_page = .; . += PAGE_BYTES;
        bsp_stack_guard_svc = .; . += STACK_GUARD_BYTES; . += STACK_SVC_BYTES; __stack_svc_top = .;
        . = ALIGN(PAGE_BYTES);
        __image_end = .;
    } > DDR
    /* Guard slot size equal to bsp_stack.h (__bsp_stack_guard_bytes: BSP_STACK_GUARD_BYTES, passed
     * by the Makefile with --defsym), so the C write and check cover exactly the slot; guard pages
     * page aligned, each ending where its guard slot starts; guard slots and top addresses 8-byte
     * aligned; each guard slot ends where its usable area (top minus usable size) starts. */
    /* Implements: LLR-BSP-213 */
    ASSERT(STACK_GUARD_BYTES == __bsp_stack_guard_bytes,
           "link.ld: STACK_GUARD_BYTES differs from bsp_stack.h BSP_STACK_GUARD_BYTES")
    ASSERT(__stack_fiq_guard_page % PAGE_BYTES == 0 && __stack_irq_guard_page % PAGE_BYTES == 0
           && __stack_abt_guard_page % PAGE_BYTES == 0 && __stack_und_guard_page % PAGE_BYTES == 0
           && __stack_sys_guard_page % PAGE_BYTES == 0 && __stack_svc_guard_page % PAGE_BYTES == 0,
           "link.ld: stack guard page not page aligned")
    ASSERT(__stack_fiq_guard_page + PAGE_BYTES == bsp_stack_guard_fiq
           && __stack_irq_guard_page + PAGE_BYTES == bsp_stack_guard_irq
           && __stack_abt_guard_page + PAGE_BYTES == bsp_stack_guard_abt
           && __stack_und_guard_page + PAGE_BYTES == bsp_stack_guard_und
           && __stack_sys_guard_page + PAGE_BYTES == bsp_stack_guard_sys
           && __stack_svc_guard_page + PAGE_BYTES == bsp_stack_guard_svc,
           "link.ld: stack guard page does not end where its guard slot starts")
    ASSERT(bsp_stack_guard_fiq % 8 == 0 && __stack_fiq_top % 8 == 0
           && bsp_stack_guard_irq % 8 == 0 && __stack_irq_top % 8 == 0
           && bsp_stack_guard_abt % 8 == 0 && __stack_abt_top % 8 == 0
           && bsp_stack_guard_und % 8 == 0 && __stack_und_top % 8 == 0
           && bsp_stack_guard_sys % 8 == 0 && __stack_sys_top % 8 == 0
           && bsp_stack_guard_svc % 8 == 0 && __stack_svc_top % 8 == 0,
           "link.ld: stack guard slot or stack top not 8-byte aligned")
    ASSERT(bsp_stack_guard_fiq + STACK_GUARD_BYTES == __stack_fiq_top - STACK_FIQ_BYTES
           && bsp_stack_guard_irq + STACK_GUARD_BYTES == __stack_irq_top - STACK_IRQ_BYTES
           && bsp_stack_guard_abt + STACK_GUARD_BYTES == __stack_abt_top - STACK_ABT_BYTES
           && bsp_stack_guard_und + STACK_GUARD_BYTES == __stack_und_top - STACK_UND_BYTES
           && bsp_stack_guard_sys + STACK_GUARD_BYTES == __stack_sys_top - STACK_SYS_BYTES
           && bsp_stack_guard_svc + STACK_GUARD_BYTES == __stack_svc_top - STACK_SVC_BYTES,
           "link.ld: stack guard slot does not end where its usable stack area starts")

    /* Page layout: the mmu.h values (__mmu_image_section_base, __mmu_page_bytes,
     * __mmu_section_bytes, passed by the Makefile with --defsym); .rodata, .data and the image end
     * page aligned; the whole image, from the origin of DDR (equal to the section base, first
     * check) to the end of .stacks, inside the image section. */
    /* Implements: LLR-BSP-210 */
    ASSERT(ORIGIN(DDR) == __mmu_image_section_base,
           "link.ld: DDR region origin differs from MMU_IMAGE_SECTION_BASE")
    ASSERT(PAGE_BYTES == __mmu_page_bytes, "link.ld: PAGE_BYTES differs from MMU_PAGE_BYTES")
    ASSERT(IMAGE_SECTION_BYTES == __mmu_section_bytes,
           "link.ld: IMAGE_SECTION_BYTES differs from MMU_SECTION_BYTES")
    ASSERT(__rodata_start % PAGE_BYTES == 0 && __data_start % PAGE_BYTES == 0
           && __image_end % PAGE_BYTES == 0,
           "link.ld: .rodata, .data or the image end not page aligned")
    ASSERT(__image_end <= __mmu_image_section_base + IMAGE_SECTION_BYTES,
           "link.ld: image not inside the image section")
    /* Layout object: word count equal to mmu.h (__mmu_layout_words: MMU_LAYOUT_WORDS, --defsym);
     * mmu_l2_table 1 KB aligned inside .bss; the addresses in ascending order (the preconditions
     * of mmu_table_build()). */
    /* Implements: LLR-BSP-211 */
    ASSERT(__mmu_image_layout_end - mmu_image_layout == __mmu_layout_words * 4,
           "link.ld: mmu_image_layout word count differs from MMU_LAYOUT_WORDS")
    ASSERT(mmu_l2_table % L2_TABLE_BYTES == 0 && mmu_l2_table >= __bss_start
           && mmu_l2_table + L2_TABLE_BYTES <= __bss_end,
           "link.ld: mmu_l2_table not 1 KB aligned inside .bss")
    ASSERT(ORIGIN(DDR) <= __rodata_start && __rodata_start <= __data_start
           && __data_start <= __stack_fiq_guard_page
           && __stack_fiq_guard_page < __stack_irq_guard_page
           && __stack_irq_guard_page < __stack_abt_guard_page
           && __stack_abt_guard_page < __stack_und_guard_page
           && __stack_und_guard_page < __stack_sys_guard_page
           && __stack_sys_guard_page < __stack_svc_guard_page
           && __stack_svc_guard_page < __image_end,
           "link.ld: image layout addresses not in ascending order")

    /* Not loaded (address 0, not allocated), kept in the ELF file as in the default GNU ld script:
     * the build attributes and the DWARF debug information of the -g objects; the .bin holds none
     * of them. */
    /* Implements: LLR-BSP-129 */
    .ARM.attributes 0 : { KEEP(*(.ARM.attributes)) }
    .debug_aranges  0 : { *(.debug_aranges) }
    .debug_info     0 : { *(.debug_info) }
    .debug_abbrev   0 : { *(.debug_abbrev) }
    .debug_line     0 : { *(.debug_line) }
    .debug_frame    0 : { *(.debug_frame) }
    .debug_str      0 : { *(.debug_str) }
    .debug_line_str 0 : { *(.debug_line_str) }
    .debug_loclists 0 : { *(.debug_loclists) }
    .debug_rnglists 0 : { *(.debug_rnglists) }

    /* Discarded: unwind tables (no C++ exceptions, no unwinding), compiler version strings, and
     * the GNU indirect function sections that the linker creates in the first input object
     * (.iplt, .rel.iplt, .igot.plt): empty in every image, the code has no indirect function
     * (no attributes in core/ and lib/, none used in bsp/) and no start-up code would apply
     * their relocations. */
    /* Implements: LLR-BSP-129 */
    /DISCARD/ : { *(.ARM.exidx*) *(.comment) *(.iplt) *(.rel.iplt) *(.igot.plt) }
}
