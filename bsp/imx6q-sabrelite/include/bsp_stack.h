/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Stack guard words (pure C, host-testable). link.ld reserves one guard slot of
 * BSP_STACK_GUARD_BYTES (two 32-bit words) at the low end of each of the six stack areas (FIQ,
 * IRQ, abort, undefined, system, SVC mode), directly below its usable area. bsp_init() writes the
 * guard words first (bsp_stack_guard_write()); the board binding checks them at every watchdog
 * service (bsp_stack_guard_check(), board.h board_wdog_kick()). A guard word catches only an
 * overflow that writes it: a frame opened by one `sub sp` larger than the slot can skip it. Below
 * each guard slot link.ld places a guard page (4 KB, mmu.h MMU_PAGE_BYTES) that mmu_init() maps
 * as a fault, so an overflow that skips the slot, or runs on past it, aborts in the guard page
 * (data abort, bsp_exception()) instead of writing the memory below (scope: one frame of at most
 * the page less the slot and one store block; several frames in a row that leave the page untouched
 * are not caught, only stacks of sufficient size exclude them). The guard words are a run-time
 * check on top.
 * Requirements: LLR-BSP-200, 201.
 */
#ifndef BSP_BSP_STACK_H
#define BSP_BSP_STACK_H

#include <stdint.h>

/* Guard pattern: not 0 or all ones (a cleared or erased area), odd and in the fault region of the
 * memory map as an address (a guard taken for a pointer or a return address faults). */
/* Implements: LLR-BSP-200, LLR-BSP-201 */
#define BSP_STACK_GUARD_WORD    0x5EC7A9D3u
/* Bytes and 32-bit words of one guard slot (8 bytes keep the 8-byte stack alignment, AAPCS). The
 * Makefile reads BSP_STACK_GUARD_BYTES with sed and link.ld stops the link when its
 * STACK_GUARD_BYTES differs: keep the line in the form '#define BSP_STACK_GUARD_BYTES <n>u'. The
 * words are derived from the bytes (constant expression, no division at run time), so every user
 * of the words uses the bytes too. */
#define BSP_STACK_GUARD_BYTES   8u
#define BSP_STACK_GUARD_WORDS   (BSP_STACK_GUARD_BYTES / 4u)

/* Bits of the mask returned by bsp_stack_guard_check(), one per stack. */
/* Implements: LLR-BSP-201 */
#define BSP_STACK_MASK_FIQ      0x01u
#define BSP_STACK_MASK_IRQ      0x02u
#define BSP_STACK_MASK_ABT      0x04u
#define BSP_STACK_MASK_UND      0x08u
#define BSP_STACK_MASK_SYS      0x10u
#define BSP_STACK_MASK_SVC      0x20u

/* The six guard slots: objects defined by link.ld (symbols at the low end of each stack area,
 * like mmu_cfg_region of mmu.h), not by a C file. Volatile: the stack writes of an overflow are
 * not C writes of these objects, so every check reads the memory. */
/* Implements: LLR-BSP-200, LLR-BSP-201 */
extern volatile uint32_t bsp_stack_guard_fiq[BSP_STACK_GUARD_WORDS];
extern volatile uint32_t bsp_stack_guard_irq[BSP_STACK_GUARD_WORDS];
extern volatile uint32_t bsp_stack_guard_abt[BSP_STACK_GUARD_WORDS];
extern volatile uint32_t bsp_stack_guard_und[BSP_STACK_GUARD_WORDS];
extern volatile uint32_t bsp_stack_guard_sys[BSP_STACK_GUARD_WORDS];
extern volatile uint32_t bsp_stack_guard_svc[BSP_STACK_GUARD_WORDS];

/*
 * Write BSP_STACK_GUARD_WORD to both words of each of the six guard slots.
 * Preconditions: none (called by bsp_init() as its first step, before any stack but the SVC stack
 * of the start-up has been used). Side effects: the twelve guard words; nothing else.
 */
void bsp_stack_guard_write(void);

/*
 * Read both words of each of the six guard slots and return the mask of the slots of which a word
 * differs from BSP_STACK_GUARD_WORD (BSP_STACK_MASK_FIQ .. BSP_STACK_MASK_SVC, bits 0 to 5), 0
 * when every word is intact. All twelve words are read on every call, whatever the result
 * (constant time, no wait); no slot is written (a broken guard is reported, not repaired).
 * Preconditions: none; callable at any level. Side effects: none.
 */
uint32_t bsp_stack_guard_check(void);

#endif /* BSP_BSP_STACK_H */
