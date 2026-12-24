/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests of gic_calc: GIC register values, dispatch actions, line count check
 * (gic_calc_lines_ok()), attach check (gic_calc_attach_check()) and the group 0 software interrupt
 * value and action (gic_calc_sgir_fiq(), gic_calc_sgi_fiq_action()). */
#include <stdbool.h>
#include <stdint.h>
#include "unity.h"
#include "gic_calc.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* LLR-BSP-150: word offset (id / 32) * 4 of a one-bit-per-ID register. */
static void test_word_offset(void)
{
    TEST_ASSERT_EQUAL_UINT32(0u, gic_calc_word_offset(0u));
    TEST_ASSERT_EQUAL_UINT32(0u, gic_calc_word_offset(31u));
    TEST_ASSERT_EQUAL_UINT32(4u, gic_calc_word_offset(32u));
    TEST_ASSERT_EQUAL_UINT32(8u, gic_calc_word_offset(87u));        /* GPT: SPI 55 */
    TEST_ASSERT_EQUAL_UINT32(16u, gic_calc_word_offset(159u));
    TEST_ASSERT_EQUAL_UINT32(20u, gic_calc_word_offset(160u));
}

/* LLR-BSP-150: bit 1 << (id % 32). */
static void test_bit(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00000001u, gic_calc_bit(0u));
    TEST_ASSERT_EQUAL_HEX32(0x00000002u, gic_calc_bit(1u));
    TEST_ASSERT_EQUAL_HEX32(0x80000000u, gic_calc_bit(31u));
    TEST_ASSERT_EQUAL_HEX32(0x00000001u, gic_calc_bit(32u));
    TEST_ASSERT_EQUAL_HEX32(0x00800000u, gic_calc_bit(87u));
}

/* LLR-BSP-151: priority word offset (id / 4) * 4. */
static void test_prio_offset(void)
{
    TEST_ASSERT_EQUAL_UINT32(0u, gic_calc_prio_offset(0u));
    TEST_ASSERT_EQUAL_UINT32(0u, gic_calc_prio_offset(3u));
    TEST_ASSERT_EQUAL_UINT32(4u, gic_calc_prio_offset(4u));
    TEST_ASSERT_EQUAL_UINT32(84u, gic_calc_prio_offset(87u));
    TEST_ASSERT_EQUAL_UINT32(156u, gic_calc_prio_offset(159u));
}

/* LLR-BSP-151: only the byte of id is replaced. */
static void test_prio_word_replaces_one_byte(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xA0A0A080u, gic_calc_prio_word(0xA0A0A0A0u, 0u, 0x80u));
    TEST_ASSERT_EQUAL_HEX32(0xA0A080A0u, gic_calc_prio_word(0xA0A0A0A0u, 1u, 0x80u));
    TEST_ASSERT_EQUAL_HEX32(0xA080A0A0u, gic_calc_prio_word(0xA0A0A0A0u, 2u, 0x80u));
    TEST_ASSERT_EQUAL_HEX32(0x80A0A0A0u, gic_calc_prio_word(0xA0A0A0A0u, 87u, 0x80u));
    TEST_ASSERT_EQUAL_HEX32(0x12345600u, gic_calc_prio_word(0x12345678u, 4u, 0x00u));
}

/* LLR-BSP-151: only the low 8 bits of prio are used. */
static void test_prio_word_masks_prio(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00008000u, gic_calc_prio_word(0x00000000u, 1u, 0xFFFFFF80u));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, gic_calc_prio_word(0x00FFFFFFu, 3u, 0x1FFu));
}

/* LLR-BSP-152: core 0 target list, SATT 1, SGIINTID. */
static void test_sgir_value(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00018000u, gic_calc_sgir(0u));
    TEST_ASSERT_EQUAL_HEX32(0x00018001u, gic_calc_sgir(1u));
    TEST_ASSERT_EQUAL_HEX32(0x0001800Fu, gic_calc_sgir(15u));
}

/* LLR-BSP-152: only the low 4 bits of id reach SGIINTID. */
static void test_sgir_id_masked(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00018000u, gic_calc_sgir(16u));
    TEST_ASSERT_EQUAL_HEX32(0x0001800Fu, gic_calc_sgir(0xFFFFFFFFu));
}

/* Dispatch actions: the i.MX6Q values of irq.c (IRQ_COUNT 160, FIQ source GPT 87). */
#define IDS         160u
#define GPT         87u
#define NO_FIQ      IDS         /* irq.c FIQ_NONE: no FIQ source recorded */
#define SPURIOUS    1023u
#define CALL_EOI    (GIC_ACT_CALL | GIC_ACT_EOI)
#define COUNT_EOI   (GIC_ACT_COUNT | GIC_ACT_EOI)
#define UNHANDLED   (GIC_ACT_COUNT | GIC_ACT_DISABLE | GIC_ACT_EOI)

/* LLR-BSP-153: spurious ID 1023: nothing, also when it equals no other value or has a "handler". */
static void test_irq_action_spurious(void)
{
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_irq_action(SPURIOUS, GPT, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_irq_action(SPURIOUS, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_irq_action(SPURIOUS, SPURIOUS, true, 1024u));
}

/* LLR-BSP-153: the FIQ source at the IRQ dispatch: EOI only (no call, count or disable), whatever
 * the handler table says. */
static void test_irq_action_fiq_source(void)
{
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_EOI, gic_calc_irq_action(GPT, GPT, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_EOI, gic_calc_irq_action(GPT, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_EOI, gic_calc_irq_action(0u, 0u, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_EOI, gic_calc_irq_action(159u, 159u, true, IDS));
}

/* LLR-BSP-153: an ID with a handler (SGI, PPI, SPI) is called, then ended. */
static void test_irq_action_handler(void)
{
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_irq_action(1u, GPT, true, IDS));       /* RX SGI */
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_irq_action(15u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_irq_action(16u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_irq_action(88u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_irq_action(159u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_irq_action(GPT, NO_FIQ, true, IDS));   /* no FIQ */
}

/* LLR-BSP-153: an ID below id_count without a handler is counted, disabled and ended; an ID of
 * id_count or more is counted and ended only (never called, also with has_handler true). */
static void test_irq_action_unhandled(void)
{
    TEST_ASSERT_EQUAL_HEX32(UNHANDLED, gic_calc_irq_action(0u, GPT, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(UNHANDLED, gic_calc_irq_action(GPT, NO_FIQ, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(UNHANDLED, gic_calc_irq_action(159u, GPT, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_irq_action(160u, GPT, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_irq_action(160u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_irq_action(1022u, GPT, true, IDS));
}

/* LLR-BSP-153: fiq_id not lower than id_count is no FIQ source: an ID equal to it (IRQ_COUNT
 * itself) is counted, not taken for the FIQ source. */
static void test_irq_action_no_fiq_source(void)
{
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_irq_action(NO_FIQ, NO_FIQ, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_irq_action(500u, 500u, false, IDS));
}

/* LLR-BSP-154: spurious ID 1023 at the FIQ dispatch: nothing. */
static void test_fiq_action_spurious(void)
{
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_fiq_action(SPURIOUS, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_fiq_action(SPURIOUS, SPURIOUS, true, 1024u));
}

/* LLR-BSP-154: the FIQ source with its handler: called, then ended. */
static void test_fiq_action_source(void)
{
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_fiq_action(GPT, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_fiq_action(0u, 0u, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_fiq_action(159u, 159u, true, IDS));
}

/* LLR-BSP-154: any other ID: counted and ended, never called; a software interrupt (0..15) is
 * raised again, a PPI or SPI (16 and more) is not. */
static void test_fiq_action_other(void)
{
    const uint32_t reraise = COUNT_EOI | GIC_ACT_RERAISE;

    TEST_ASSERT_EQUAL_HEX32(reraise, gic_calc_fiq_action(0u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(reraise, gic_calc_fiq_action(1u, GPT, true, IDS));        /* RX SGI */
    TEST_ASSERT_EQUAL_HEX32(reraise, gic_calc_fiq_action(15u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_fiq_action(16u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_fiq_action(88u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_fiq_action(160u, GPT, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_fiq_action(1022u, GPT, true, IDS));
}

/* LLR-BSP-154: the FIQ source without a handler, or no FIQ source recorded: as any other ID. */
static void test_fiq_action_no_source(void)
{
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_fiq_action(GPT, GPT, false, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI, gic_calc_fiq_action(NO_FIQ, NO_FIQ, true, IDS));
    TEST_ASSERT_EQUAL_HEX32(COUNT_EOI | GIC_ACT_RERAISE,
                            gic_calc_fiq_action(1u, NO_FIQ, true, IDS));
}

/* LLR-BSP-219: group 0 SGIR value for SGI 2 and the ends of the id range: target list filter 0,
 * CPU target list core 0 (bit 16), SATT 0 (bit 15 clear), SGIINTID. */
static void test_sgir_fiq_value(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00010002u, gic_calc_sgir_fiq(2u));
    TEST_ASSERT_EQUAL_HEX32(0x00010000u, gic_calc_sgir_fiq(0u));
    TEST_ASSERT_EQUAL_HEX32(0x0001000Fu, gic_calc_sgir_fiq(15u));
    TEST_ASSERT_EQUAL_HEX32(0u, gic_calc_sgir_fiq(2u) & 0x00008000u);  /* SATT 0 */
}

/* LLR-BSP-219: only the low 4 bits of id go into SGIINTID; no other field changes. */
static void test_sgir_fiq_id_masked(void)
{
    TEST_ASSERT_EQUAL_HEX32(0x00010002u, gic_calc_sgir_fiq(0x12u));
    TEST_ASSERT_EQUAL_HEX32(0x00010000u, gic_calc_sgir_fiq(16u));
    TEST_ASSERT_EQUAL_HEX32(0x0001000Fu, gic_calc_sgir_fiq(0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_HEX32(0x00010002u, gic_calc_sgir_fiq(0x00018002u));
}

/* LLR-BSP-220: the FIQ software interrupt at the FIQ dispatch: call, then EOI. */
static void test_sgi_fiq_action_at_fiq(void)
{
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_sgi_fiq_action(2u, 2u, true));
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_sgi_fiq_action(0u, 0u, true));
    TEST_ASSERT_EQUAL_HEX32(CALL_EOI, gic_calc_sgi_fiq_action(15u, 15u, true));
}

/* LLR-BSP-220: the FIQ software interrupt at the IRQ dispatch: EOI and raise again as group 0, no
 * call. */
static void test_sgi_fiq_action_at_irq(void)
{
    const uint32_t eoi_raise = GIC_ACT_EOI | GIC_ACT_RERAISE_FIQ;

    TEST_ASSERT_EQUAL_HEX32(eoi_raise, gic_calc_sgi_fiq_action(2u, 2u, false));
    TEST_ASSERT_EQUAL_HEX32(eoi_raise, gic_calc_sgi_fiq_action(0u, 0u, false));
    TEST_ASSERT_EQUAL_HEX32(eoi_raise, gic_calc_sgi_fiq_action(15u, 15u, false));
}

/* LLR-BSP-220: an id other than the recorded SGI: no action, at both dispatches (the RX SGI 1, the
 * GPT 87, another SGI, spurious 1023, an ID beyond the field). */
static void test_sgi_fiq_action_other_id(void)
{
    static const uint32_t ids[] = { 0u, 1u, 3u, 15u, 16u, GPT, SPURIOUS, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(ids) / sizeof(ids[0])); i++) {
        TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_sgi_fiq_action(ids[i], 2u, true));
        TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_sgi_fiq_action(ids[i], 2u, false));
    }
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_sgi_fiq_action(2u, 0u, true));
    TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_sgi_fiq_action(14u, 15u, false));
}

/* LLR-BSP-220: sgi_id 16 or more is no FIQ software interrupt: no action for every id 0..15 (and
 * for an id equal to sgi_id), at both dispatches. */
static void test_sgi_fiq_action_none_attached(void)
{
    static const uint32_t none[] = { 16u, 17u, GPT, SPURIOUS, 0xFFFFFFFFu };
    uint32_t id;
    uint32_t k;

    for (id = 0u; id < 16u; id++) {
        TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_sgi_fiq_action(id, 16u, true));
        TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_sgi_fiq_action(id, 16u, false));
    }
    for (k = 0u; k < (uint32_t)(sizeof(none) / sizeof(none[0])); k++) {
        TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_sgi_fiq_action(none[k], none[k], true));
        TEST_ASSERT_EQUAL_HEX32(GIC_ACT_NONE, gic_calc_sgi_fiq_action(none[k], none[k], false));
    }
}

/* The raise as group 0 is its own action bit, distinct from the group 1 raise of LLR-BSP-154 and
 * from every other action (LLR-BSP-220). */
static void test_sgi_fiq_action_bit_distinct(void)
{
    TEST_ASSERT_EQUAL_HEX32(0u, GIC_ACT_RERAISE_FIQ & (GIC_ACT_CALL | GIC_ACT_COUNT |
                                                       GIC_ACT_DISABLE | GIC_ACT_EOI |
                                                       GIC_ACT_RERAISE));
    TEST_ASSERT_NOT_EQUAL(0u, GIC_ACT_RERAISE_FIQ);
}

/* LLR-BSP-155: ITLinesNumber 4 (160 IDs) accepted with id_count 160; 3 (128), 5 (192) refused. */
static void test_lines_ok_count(void)
{
    TEST_ASSERT_TRUE(gic_calc_lines_ok(0x00000004u, 160u));
    TEST_ASSERT_FALSE(gic_calc_lines_ok(0x00000003u, 160u));
    TEST_ASSERT_FALSE(gic_calc_lines_ok(0x00000005u, 160u));
    TEST_ASSERT_FALSE(gic_calc_lines_ok(0x00000000u, 160u));
    TEST_ASSERT_FALSE(gic_calc_lines_ok(0x0000001Fu, 160u));
    TEST_ASSERT_TRUE(gic_calc_lines_ok(0x00000000u, 32u));
    TEST_ASSERT_TRUE(gic_calc_lines_ok(0x0000001Fu, 1024u));
}

/* LLR-BSP-155: only bits 4:0 count; the upper bits of GICD_TYPER (CPUNumber 7:5, SecurityExtn 10,
 * LSPI 15:11) have no effect. */
static void test_lines_ok_upper_bits(void)
{
    TEST_ASSERT_TRUE(gic_calc_lines_ok(0x00000464u, 160u));     /* 4 cores, SecurityExtn */
    TEST_ASSERT_TRUE(gic_calc_lines_ok(0xFFFFFFE4u, 160u));
    TEST_ASSERT_FALSE(gic_calc_lines_ok(0xFFFFFFE3u, 160u));
    TEST_ASSERT_FALSE(gic_calc_lines_ok(0x00000020u, 160u));    /* bit 5 is not ITLinesNumber */
}

/* LLR-BSP-156: SGI 0 and 15, SPI 32, 87 and id_count - 1 with a handler accepted. */
static void test_attach_check_accepted(void)
{
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_OK, gic_calc_attach_check(0u, true, 160u));
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_OK, gic_calc_attach_check(1u, true, 160u));
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_OK, gic_calc_attach_check(15u, true, 160u));
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_OK, gic_calc_attach_check(32u, true, 160u));
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_OK, gic_calc_attach_check(87u, true, 160u));
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_OK, gic_calc_attach_check(159u, true, 160u));
}

/* LLR-BSP-156: PPI 16 and 31, id_count, 191, 1023 and UINT32_MAX refused as bad id, with and
 * without a handler (id checked first). */
static void test_attach_check_bad_id(void)
{
    static const uint32_t ids[] = { 16u, 17u, 29u, 31u, 160u, 191u, 1023u, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(ids) / sizeof(ids[0])); i++) {
        TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_BAD_ID, gic_calc_attach_check(ids[i], true, 160u));
        TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_BAD_ID, gic_calc_attach_check(ids[i], false, 160u));
    }
}

/* LLR-BSP-156: an accepted id without a handler refused as no handler. */
static void test_attach_check_no_handler(void)
{
    static const uint32_t ids[] = { 0u, 1u, 15u, 32u, 87u, 159u };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(ids) / sizeof(ids[0])); i++) {
        TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_NO_HANDLER,
                                 gic_calc_attach_check(ids[i], false, 160u));
    }
}

/* LLR-BSP-156: the id bound is id_count, not a built-in 160. */
static void test_attach_check_id_count(void)
{
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_OK, gic_calc_attach_check(63u, true, 64u));
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_BAD_ID, gic_calc_attach_check(64u, true, 64u));
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_BAD_ID, gic_calc_attach_check(32u, true, 32u));
    TEST_ASSERT_EQUAL_UINT32(GIC_ATTACH_OK, gic_calc_attach_check(15u, true, 16u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_word_offset);
    RUN_TEST(test_bit);
    RUN_TEST(test_prio_offset);
    RUN_TEST(test_prio_word_replaces_one_byte);
    RUN_TEST(test_prio_word_masks_prio);
    RUN_TEST(test_sgir_value);
    RUN_TEST(test_sgir_id_masked);
    RUN_TEST(test_irq_action_spurious);
    RUN_TEST(test_irq_action_fiq_source);
    RUN_TEST(test_irq_action_handler);
    RUN_TEST(test_irq_action_unhandled);
    RUN_TEST(test_irq_action_no_fiq_source);
    RUN_TEST(test_fiq_action_spurious);
    RUN_TEST(test_fiq_action_source);
    RUN_TEST(test_fiq_action_other);
    RUN_TEST(test_fiq_action_no_source);
    RUN_TEST(test_sgir_fiq_value);
    RUN_TEST(test_sgir_fiq_id_masked);
    RUN_TEST(test_sgi_fiq_action_at_fiq);
    RUN_TEST(test_sgi_fiq_action_at_irq);
    RUN_TEST(test_sgi_fiq_action_other_id);
    RUN_TEST(test_sgi_fiq_action_none_attached);
    RUN_TEST(test_sgi_fiq_action_bit_distinct);
    RUN_TEST(test_lines_ok_count);
    RUN_TEST(test_lines_ok_upper_bits);
    RUN_TEST(test_attach_check_accepted);
    RUN_TEST(test_attach_check_bad_id);
    RUN_TEST(test_attach_check_no_handler);
    RUN_TEST(test_attach_check_id_count);
    return UNITY_END();
}
