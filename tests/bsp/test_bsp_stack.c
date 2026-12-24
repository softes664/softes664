/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: stack guard words (bsp/imx6q-sabrelite/cpu/bsp_stack.c, LLR-BSP-200, LLR-BSP-201).
 * The six guard slots, link-time symbols of link.ld on the board, are defined here as objects of
 * the test (link-time fakes, as mmu_cfg_region in test_board_binding.c). Each test starts from
 * slots filled with a value that is not the guard pattern.
 */
#include <stdbool.h>
#include <stdint.h>
#include "unity.h"
#include "bsp_stack.h"

/* ------------------------------------------------------------------ guard slots (link.ld) */

volatile uint32_t bsp_stack_guard_fiq[BSP_STACK_GUARD_WORDS];
volatile uint32_t bsp_stack_guard_irq[BSP_STACK_GUARD_WORDS];
volatile uint32_t bsp_stack_guard_abt[BSP_STACK_GUARD_WORDS];
volatile uint32_t bsp_stack_guard_und[BSP_STACK_GUARD_WORDS];
volatile uint32_t bsp_stack_guard_sys[BSP_STACK_GUARD_WORDS];
volatile uint32_t bsp_stack_guard_svc[BSP_STACK_GUARD_WORDS];

#define SLOTS 6u
#define OTHER 0xA5A5A5A5u   /* a value that is not the guard pattern */

/* Slots in mask bit order (bit 0 FIQ .. bit 5 SVC). */
static volatile uint32_t *const slots[SLOTS] = {
    bsp_stack_guard_fiq, bsp_stack_guard_irq, bsp_stack_guard_abt,
    bsp_stack_guard_und, bsp_stack_guard_sys, bsp_stack_guard_svc
};

static void fill_all(uint32_t value)
{
    uint32_t s;
    uint32_t w;

    for (s = 0u; s < SLOTS; s++) {
        for (w = 0u; w < BSP_STACK_GUARD_WORDS; w++) {
            slots[s][w] = value;
        }
    }
}

static bool all_equal(uint32_t value)
{
    uint32_t s;
    uint32_t w;
    bool same = true;

    for (s = 0u; s < SLOTS; s++) {
        for (w = 0u; w < BSP_STACK_GUARD_WORDS; w++) {
            same = same && (slots[s][w] == value);
        }
    }
    return same;
}

void setUp(void)
{
    fill_all(OTHER);
}

void tearDown(void)
{
}

/* LLR-BSP-200: the pattern 0x5EC7A9D3 (named constant), 8-byte slots of two words. */
static void test_pattern_and_slot_size(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x5EC7A9D3u, BSP_STACK_GUARD_WORD);
    TEST_ASSERT_EQUAL_UINT32(2u, BSP_STACK_GUARD_WORDS);
    TEST_ASSERT_EQUAL_UINT32(8u, BSP_STACK_GUARD_BYTES);
    TEST_ASSERT_EQUAL_UINT32(BSP_STACK_GUARD_BYTES, BSP_STACK_GUARD_WORDS * sizeof(uint32_t));
}

/* LLR-BSP-200: both words of every slot written with the pattern. */
static void test_write_fills_every_word(void)
{
    bsp_stack_guard_write();
    TEST_ASSERT_TRUE(all_equal(BSP_STACK_GUARD_WORD));
}

/* LLR-BSP-200, LLR-BSP-201: write then check gives 0, also on a repeated check (no word changed by
 * the check). */
static void test_write_then_check_intact(void)
{
    bsp_stack_guard_write();
    TEST_ASSERT_EQUAL_HEX32(0u, bsp_stack_guard_check());
    TEST_ASSERT_EQUAL_HEX32(0u, bsp_stack_guard_check());
    TEST_ASSERT_TRUE(all_equal(BSP_STACK_GUARD_WORD));
}

/* LLR-BSP-201: one slot broken (each of the six, each word, two values): its bit only (bit 0 FIQ,
 * 1 IRQ, 2 abort, 3 undefined, 4 system, 5 SVC); the broken word is left as it is (no repair). */
static void test_one_slot_broken(void)
{
    static const uint32_t bits[SLOTS] = {
        BSP_STACK_MASK_FIQ, BSP_STACK_MASK_IRQ, BSP_STACK_MASK_ABT,
        BSP_STACK_MASK_UND, BSP_STACK_MASK_SYS, BSP_STACK_MASK_SVC
    };
    static const uint32_t values[2] = { ~BSP_STACK_GUARD_WORD, BSP_STACK_GUARD_WORD ^ 1u };
    uint32_t s;
    uint32_t w;
    uint32_t v;

    TEST_ASSERT_EQUAL_HEX32(0x01u, BSP_STACK_MASK_FIQ);
    TEST_ASSERT_EQUAL_HEX32(0x02u, BSP_STACK_MASK_IRQ);
    TEST_ASSERT_EQUAL_HEX32(0x04u, BSP_STACK_MASK_ABT);
    TEST_ASSERT_EQUAL_HEX32(0x08u, BSP_STACK_MASK_UND);
    TEST_ASSERT_EQUAL_HEX32(0x10u, BSP_STACK_MASK_SYS);
    TEST_ASSERT_EQUAL_HEX32(0x20u, BSP_STACK_MASK_SVC);
    for (s = 0u; s < SLOTS; s++) {
        for (w = 0u; w < BSP_STACK_GUARD_WORDS; w++) {
            for (v = 0u; v < 2u; v++) {
                bsp_stack_guard_write();
                slots[s][w] = values[v];
                TEST_ASSERT_EQUAL_HEX32(bits[s], bsp_stack_guard_check());
                TEST_ASSERT_EQUAL_HEX32(values[v], slots[s][w]);
            }
        }
    }
}

/* LLR-BSP-201: only the first or only the second word of a slot broken is seen (IRQ: first word,
 * SVC: second word; both together mask 0x22). */
static void test_single_word_of_slot(void)
{
    bsp_stack_guard_write();
    bsp_stack_guard_irq[0] = ~BSP_STACK_GUARD_WORD;
    TEST_ASSERT_EQUAL_HEX32(BSP_STACK_MASK_IRQ, bsp_stack_guard_check());
    bsp_stack_guard_svc[1] = ~BSP_STACK_GUARD_WORD;
    TEST_ASSERT_EQUAL_HEX32(0x22u, bsp_stack_guard_check());
    bsp_stack_guard_irq[0] = BSP_STACK_GUARD_WORD;
    TEST_ASSERT_EQUAL_HEX32(BSP_STACK_MASK_SVC, bsp_stack_guard_check());
    bsp_stack_guard_svc[1] = BSP_STACK_GUARD_WORD;
    TEST_ASSERT_EQUAL_HEX32(0u, bsp_stack_guard_check());
}

/* LLR-BSP-201: every slot broken (never written, both words of other values, or 0): mask 0x3F. */
static void test_all_broken(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x3Fu, bsp_stack_guard_check());
    TEST_ASSERT_TRUE(all_equal(OTHER));
    fill_all(0u);
    TEST_ASSERT_EQUAL_HEX32(0x3Fu, bsp_stack_guard_check());
    fill_all(0xFFFFFFFFu);
    TEST_ASSERT_EQUAL_HEX32(0x3Fu, bsp_stack_guard_check());
    TEST_ASSERT_TRUE(all_equal(0xFFFFFFFFu));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_pattern_and_slot_size);
    RUN_TEST(test_write_fills_every_word);
    RUN_TEST(test_write_then_check_intact);
    RUN_TEST(test_one_slot_broken);
    RUN_TEST(test_single_word_of_slot);
    RUN_TEST(test_all_broken);
    return UNITY_END();
}
