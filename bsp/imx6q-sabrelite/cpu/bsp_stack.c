/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Stack guard words (bsp_stack.h): write and check of the six guard slots that link.ld reserves at
 * the low end of the stack areas. No assembly and no register access: the slots are objects of the
 * linker script, so the host test fakes them by link-time symbols (tests/bsp/test_bsp_stack.c).
 */
#include <stdint.h>
#include "bsp_stack.h"

#define STACK_COUNT 6u

/* The guard slots in mask bit order: bit 0 FIQ, 1 IRQ, 2 abort, 3 undefined, 4 system, 5 SVC. */
/* Implements: LLR-BSP-200, LLR-BSP-201 */
static volatile uint32_t *const guard_slots[STACK_COUNT] = {
    bsp_stack_guard_fiq, bsp_stack_guard_irq, bsp_stack_guard_abt,
    bsp_stack_guard_und, bsp_stack_guard_sys, bsp_stack_guard_svc
};

/* Implements: LLR-BSP-200 */
void bsp_stack_guard_write(void)
{
    uint32_t s;
    uint32_t w;

    for (s = 0u; s < STACK_COUNT; s++) {
        for (w = 0u; w < BSP_STACK_GUARD_WORDS; w++) {
            guard_slots[s][w] = BSP_STACK_GUARD_WORD;
        }
    }
}

/* Every word is read on every call (fixed loop bounds, no early exit): constant time. */
/* Implements: LLR-BSP-201 */
uint32_t bsp_stack_guard_check(void)
{
    /* The mask bit of each guard slot, in the order of guard_slots (BSP_STACK_MASK_*). */
    static const uint32_t guard_masks[STACK_COUNT] = {
        BSP_STACK_MASK_FIQ, BSP_STACK_MASK_IRQ, BSP_STACK_MASK_ABT,
        BSP_STACK_MASK_UND, BSP_STACK_MASK_SYS, BSP_STACK_MASK_SVC
    };
    uint32_t mask = 0u;
    uint32_t s;
    uint32_t w;

    for (s = 0u; s < STACK_COUNT; s++) {
        for (w = 0u; w < BSP_STACK_GUARD_WORDS; w++) {
            if (guard_slots[s][w] != BSP_STACK_GUARD_WORD) {
                mask |= guard_masks[s];
            }
        }
    }
    return mask;
}
