/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: GIC driver (bsp/imx6q-sabrelite/cpu/irq.c): refusals and SGI drain of irq_init()
 * (LLR-BSP-147..149), refused attach (LLR-BSP-042, 140), dispatch without a handler and of ID 1023
 * (LLR-BSP-045, 046, 145), SGI raise (LLR-BSP-142); FIQ software interrupt (LLR-BSP-214..218):
 * attach, record cleared by irq_init(), FIQ and IRQ dispatch of it, group 0 raise; mask calls
 * (LLR-BSP-043, 044, 049, 143, 144) and mask save and restore (LLR-BSP-234, 235) on the CPSR model
 * fake_cpsr.
 *
 * irq.c is compiled with the fake register file (tests/bsp/fake/regs.h, pre-included: register
 * model and access log) and the host assembler macros of tests/bsp/fake/cp15_host.h (pre-included:
 * the CBAR read gives fake_cbar, the CPSR read and mask instructions act on fake_cpsr), and linked
 * with the real gic_calc.c. The handlers of the test add a FAKE_EV_CALL entry (value: handler
 * number) to the access log, so the log is the order of every register access and handler call of a
 * dispatch.
 * Every test starts from a successful irq_init() on a GIC model with 160 lines (GICD_TYPER 4), no
 * active interrupt (GICC_RPR 0xFF) and no pending SGI.
 */
/* The fake register file (regs.h of tests/bsp/fake/) and cp15_host.h come by the -include of the
 * test build, like for irq.c. */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "unity.h"
#include "irq.h"

/* GIC registers (GIC v1 layout, PERIPHBASE 0x00A00000 as in irq.c). */
#define T_GICC_IAR          0x00A0010Cu
#define T_GICC_EOIR         0x00A00110u
#define T_GICC_RPR          0x00A00114u
#define T_GICD_TYPER        0x00A01004u
#define T_GICD_IGROUPR0     0x00A01080u
#define T_GICD_ISENABLER0   0x00A01100u
#define T_GICD_ICENABLER0   0x00A01180u
#define T_GICD_ISPENDR0     0x00A01200u
#define T_GICD_ISACTIVER0   0x00A01300u
#define T_GICD_IPRIORITYR0  0x00A01400u
#define T_GICD_SGIR         0x00A01F00u

#define T_SGI               2u          /* the pend SGI of the SABRE Lite binding */
#define T_SGIR_FIQ_2        0x00010002u /* core 0, SATT 0, SGI 2 */
#define T_SGIR_IRQ_2        0x00018002u /* core 0, SATT 1, SGI 2 (group 1 raise) */
#define T_SGIR_IRQ_3        0x00018003u /* the same, SGI 3 */
#define T_IAR_1_CORE3       0x00000C01u /* SGI 1, 2, 3 with source core 3 (bits 12:10) */
#define T_IAR_2_CORE3       0x00000C02u
#define T_IAR_3_CORE3       0x00000C03u

#define H_SGI               1u          /* handler numbers in the FAKE_EV_CALL entries */
#define H_GPT               2u
#define H_OTHER             3u

uint32_t fake_cbar;                     /* CBAR read of irq_init() (cp15_host.h) */
uint32_t fake_cpsr;                     /* CPSR model of mrs, cpsid, cpsie (cp15_host.h) */

#define T_CPSR_SVC          0x00000013u /* SVC mode, A, I, F clear */
#define T_CPSR_A            0x00000100u
#define T_CPSR_I            0x00000080u
#define T_CPSR_F            0x00000040u

static uint32_t calls_sgi;
static uint32_t calls_gpt;
static uint32_t calls_other;

static void h_sgi(void)
{
    calls_sgi++;
    fake_log_add(FAKE_EV_CALL, 0u, H_SGI);
}

static void h_gpt(void)
{
    calls_gpt++;
    fake_log_add(FAKE_EV_CALL, 0u, H_GPT);
}

static void h_other(void)
{
    calls_other++;
    fake_log_add(FAKE_EV_CALL, 0u, H_OTHER);
}

/* GIC model of a successful irq_init(): 160 lines, idle (no active interrupt). */
static void gic_model(void)
{
    fake_reg_set(T_GICD_TYPER, 4u);
    fake_reg_set(T_GICC_RPR, 0xFFu);
}

/* irq_init() on that model; log cleared after it. */
static void gic_init(void)
{
    gic_model();
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_init());
    fake_log_clear();
}

void setUp(void)
{
    fake_regs_reset();
    fake_cbar = 0x00A00000u;
    calls_sgi = 0u;
    calls_gpt = 0u;
    calls_other = 0u;
    gic_init();
}

void tearDown(void)
{
}

static void expect_ev(uint32_t i, fake_ev_kind_t kind, uint32_t addr, uint32_t value)
{
    const fake_ev_t *ev;

    TEST_ASSERT_TRUE_MESSAGE(i < fake_log_count(), "log entry missing");
    ev = fake_log_at(i);
    TEST_ASSERT_EQUAL_INT(kind, ev->kind);
    TEST_ASSERT_EQUAL_HEX32(addr, ev->addr);
    TEST_ASSERT_EQUAL_HEX32(value, ev->value);
}

/* ------------------------------------------------------------------ attach (LLR-BSP-214) */

/* LLR-BSP-214: SGI 2 with a handler: IRQ_RC_OK, GICD_IGROUPR0 bit 2 cleared (the other bits of
 * irq_init(), group 1, kept), priority byte 2 of GICD_IPRIORITYR0 0x80 (the others 0xA0 of
 * irq_init()), no enable write (SGIs are always enabled); the record then gives the handler at the
 * FIQ dispatch. */
static void test_sgi_attach(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(T_SGI, h_sgi));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFBu, fake_reg_get(T_GICD_IGROUPR0));
    TEST_ASSERT_EQUAL_HEX32(0xA080A0A0u, fake_reg_get(T_GICD_IPRIORITYR0));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_GICD_ISENABLER0));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_GICD_IGROUPR0));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_GICD_IPRIORITYR0));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_GICD_SGIR));

    fake_reg_force(T_GICC_IAR, T_SGI);
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(1u, calls_sgi);
}

/* LLR-BSP-214: SGI 0 and 15 (the ends of the range): group bit and priority byte of that id. */
static void test_sgi_attach_range_ends(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(15u, h_sgi));
    TEST_ASSERT_EQUAL_HEX32(0xFFFF7FFFu, fake_reg_get(T_GICD_IGROUPR0));
    TEST_ASSERT_EQUAL_HEX32(0x80A0A0A0u, fake_reg_get(T_GICD_IPRIORITYR0 + 12u));

    setUp();
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(0u, h_sgi));
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFEu, fake_reg_get(T_GICD_IGROUPR0));
    TEST_ASSERT_EQUAL_HEX32(0xA0A0A080u, fake_reg_get(T_GICD_IPRIORITYR0));
}

/* LLR-BSP-214: id from 16 refused with IRQ_RC_BAD_ID (also without a handler: id first),
 * handler NULL with IRQ_RC_NO_HANDLER; no register access. */
static void test_sgi_attach_refused(void)
{
    static const uint32_t bad[] = { 16u, 31u, 32u, 87u, 159u, 1023u, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof(bad) / sizeof(bad[0])); i++) {
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_BAD_ID, irq_fiq_sgi_attach(bad[i], h_sgi));
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_BAD_ID, irq_fiq_sgi_attach(bad[i], NULL));
    }
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_NO_HANDLER, irq_fiq_sgi_attach(T_SGI, NULL));
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_NO_HANDLER, irq_fiq_sgi_attach(0u, NULL));
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_NO_HANDLER, irq_fiq_sgi_attach(15u, NULL));
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
}

/* LLR-BSP-214: a refused call changes no record: with none attached, SGI 2 at the FIQ dispatch is
 * still an unhandled interrupt (counted, ended, raised again as group 1, LLR-BSP-146); after an
 * attach of SGI 2, refused calls for other ids keep its record. */
static void test_sgi_attach_refused_keeps_record(void)
{
    (void)irq_fiq_sgi_attach(16u, h_other);
    (void)irq_fiq_sgi_attach(3u, NULL);
    fake_reg_force(T_GICC_IAR, T_SGI);
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(0u, calls_other);
    TEST_ASSERT_EQUAL_UINT32(1u, irq_unhandled_count());
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_GICD_SGIR));
    TEST_ASSERT_EQUAL_HEX32(T_SGIR_IRQ_2, fake_reg_get(T_GICD_SGIR));

    setUp();
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(T_SGI, h_sgi));
    (void)irq_fiq_sgi_attach(16u, h_other);
    (void)irq_fiq_sgi_attach(3u, NULL);
    (void)irq_fiq_sgi_attach(T_SGI, NULL);
    fake_reg_force(T_GICC_IAR, T_SGI);
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(1u, calls_sgi);
    TEST_ASSERT_EQUAL_UINT32(0u, calls_other);
    TEST_ASSERT_EQUAL_UINT32(0u, irq_unhandled_count());
}

/* ------------------------------------------------------------------ irq_init() (LLR-BSP-215) */

/* LLR-BSP-215: irq_init() clears the record (and puts every SGI back into group 1): SGI 2 at the
 * FIQ dispatch after it is unhandled, its old handler not called. */
static void test_init_clears_record(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(T_SGI, h_sgi));
    gic_init();
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, fake_reg_get(T_GICD_IGROUPR0));
    fake_reg_force(T_GICC_IAR, T_SGI);
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(0u, calls_sgi);
    TEST_ASSERT_EQUAL_UINT32(1u, irq_unhandled_count());

    fake_log_clear();                   /* at the IRQ dispatch too: no EOI-and-raise as group 0 */
    irq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(0u, calls_sgi);
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_WRITE, T_GICD_SGIR));
}

/* LLR-BSP-215: the record is cleared at the step of the FIQ source record: a refused irq_init()
 * (CBAR mismatch, no GIC access) keeps both. */
static void test_init_refused_keeps_record(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(T_SGI, h_sgi));
    fake_log_clear();
    fake_cbar = 0x00B00000u;
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_BAD_BASE, irq_init());
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
    fake_reg_force(T_GICC_IAR, T_SGI);
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(1u, calls_sgi);
}

/* Register file as before a start: the GIC model, nothing else set, empty log. */
static void gic_fresh(void)
{
    fake_regs_reset();
    gic_model();
}

static uint32_t count_kind(fake_ev_kind_t kind)
{
    uint32_t i;
    uint32_t n = 0u;

    for (i = 0u; i < fake_log_count(); i++) {
        n += (fake_log_at(i)->kind == kind) ? 1u : 0u;
    }
    return n;
}

/* LLR-BSP-149: GICD_TYPER with 128 and with 192 lines: IRQ_RC_BAD_LINES, no GIC write. */
static void test_init_bad_lines(void)
{
    static const uint32_t typer[] = { 3u, 5u };
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        gic_fresh();
        fake_reg_set(T_GICD_TYPER, typer[i]);
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_BAD_LINES, irq_init());
        TEST_ASSERT_EQUAL_UINT32(0u, count_kind(FAKE_EV_WRITE));
    }
}

/* LLR-BSP-148: a running priority other than 0xFF, or one bit in any of the five GICD_ISACTIVERn:
 * IRQ_RC_ACTIVE, and no drain (GICC_IAR not read) although an SGI is pending. */
static void test_init_active(void)
{
    uint32_t n;

    gic_fresh();
    fake_reg_set(T_GICD_ISPENDR0, 1u);
    fake_reg_set(T_GICC_RPR, 0xA0u);
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_ACTIVE, irq_init());
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_READ, T_GICC_IAR));
    for (n = 0u; n < 5u; n++) {
        gic_fresh();
        fake_reg_set(T_GICD_ISPENDR0, 1u);
        fake_reg_set(T_GICD_ISACTIVER0 + (4u * n), 0x80000000u);
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_ACTIVE, irq_init());
        TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count_of(FAKE_EV_READ, T_GICC_IAR));
    }
}

/* LLR-BSP-147: SGI 1 of core 3 pending at the start and gone after the end of its interrupt: one
 * GICC_IAR read, the value read written to GICC_EOIR, IRQ_RC_OK. A first run with no SGI pending
 * gives the number of accesses up to the pending read; the IAR read and the EOI follow it. */
static void test_init_drain(void)
{
    uint32_t n;

    gic_fresh();
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_init());
    n = fake_log_count();
    expect_ev(n - 1u, FAKE_EV_READ, T_GICD_ISPENDR0, 0u);

    gic_fresh();
    fake_reg_set(T_GICD_ISPENDR0, 2u);
    fake_reg_set(T_GICC_IAR, T_IAR_1_CORE3);
    fake_reg_set_later(n + 2u, T_GICD_ISPENDR0, 0u);
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_init());
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_READ, T_GICC_IAR));
    TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count_of(FAKE_EV_WRITE, T_GICC_EOIR));
    TEST_ASSERT_EQUAL_HEX32(T_IAR_1_CORE3, fake_reg_get(T_GICC_EOIR));
}

/* LLR-BSP-147: an SGI that stays pending: 256 GICC_IAR reads and IRQ_RC_SGI_PENDING; an EOI for
 * each read of an SGI ID, none for ID 1023. */
static void test_init_drain_bound(void)
{
    static const uint32_t iar[] = { 1u, 1023u };
    static const uint32_t eois[] = { 256u, 0u };
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        gic_fresh();
        fake_reg_set(T_GICD_ISPENDR0, 2u);
        fake_reg_set(T_GICC_IAR, iar[i]);
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_SGI_PENDING, irq_init());
        TEST_ASSERT_EQUAL_UINT32(256u, fake_log_count_of(FAKE_EV_READ, T_GICC_IAR));
        TEST_ASSERT_EQUAL_UINT32(eois[i], fake_log_count_of(FAKE_EV_WRITE, T_GICC_EOIR));
    }
}

/* ------------------------------------------------ attach refusals (LLR-BSP-042, LLR-BSP-140) */

/* LLR-BSP-042, LLR-BSP-140: a PPI and an ID from 160 (IRQ_RC_BAD_ID, with and without a handler), a
 * NULL handler (IRQ_RC_NO_HANDLER): no register access, and the records of ID 87 (FIQ source) and
 * SGI 1 (IRQ) still give their handlers at the dispatch. */
static void test_attach_refused(void)
{
    static const uint32_t bad[] = { 16u, 31u, 160u, 0xFFFFFFFFu };
    uint32_t i;

    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_attach(87u, h_gpt));
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_attach(1u, h_other));
    fake_log_clear();
    /* the refusals with the attached IDs first: they would put a changed ID back */
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_NO_HANDLER, irq_attach(1u, NULL));
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_NO_HANDLER, irq_fiq_attach(87u, NULL));
    for (i = 0u; i < (uint32_t)(sizeof(bad) / sizeof(bad[0])); i++) {
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_BAD_ID, irq_attach(bad[i], h_sgi));
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_BAD_ID, irq_attach(bad[i], NULL));
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_BAD_ID, irq_fiq_attach(bad[i], h_sgi));
        TEST_ASSERT_EQUAL_INT32(IRQ_RC_BAD_ID, irq_fiq_attach(bad[i], NULL));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());

    fake_reg_force(T_GICC_IAR, 1u);
    irq_dispatch();
    fake_reg_force(T_GICC_IAR, 87u);
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(1u, calls_other);
    TEST_ASSERT_EQUAL_UINT32(1u, calls_gpt);
    TEST_ASSERT_EQUAL_UINT32(0u, calls_sgi);
}

/* --------------------------------------------- dispatch without a call (LLR-BSP-045, 046, 145) */

/* LLR-BSP-045, LLR-BSP-145: ID 1023 at each dispatch: the GICC_IAR read and nothing more, not
 * counted. */
static void test_dispatch_spurious(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_attach(87u, h_gpt));
    fake_log_clear();
    fake_reg_force(T_GICC_IAR, 1023u);
    irq_dispatch();
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(2u, fake_log_count());
    expect_ev(0u, FAKE_EV_READ, T_GICC_IAR, 1023u);
    expect_ev(1u, FAKE_EV_READ, T_GICC_IAR, 1023u);
    TEST_ASSERT_EQUAL_UINT32(0u, irq_unhandled_count());
    TEST_ASSERT_EQUAL_UINT32(0u, calls_gpt);
}

/* LLR-BSP-046, LLR-BSP-045: ID 159 and SGI 3 of core 3 without a handler: counted, the bit of the
 * ID in its GICD_ICENABLERn written, then the EOI with the value read (source core included); IDs
 * 160 and 1022 (not lower than IRQ_COUNT): counted, the EOI and no other write. */
static void test_irq_dispatch_unhandled(void)
{
    static const uint32_t high[] = { 160u, 1022u };
    uint32_t i;

    fake_reg_force(T_GICC_IAR, 159u);
    irq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(1u, irq_unhandled_count());
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    expect_ev(1u, FAKE_EV_WRITE, T_GICD_ICENABLER0 + 16u, 0x80000000u);
    expect_ev(2u, FAKE_EV_WRITE, T_GICC_EOIR, 159u);

    fake_log_clear();
    fake_reg_force(T_GICC_IAR, T_IAR_3_CORE3);
    irq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(2u, irq_unhandled_count());
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    expect_ev(1u, FAKE_EV_WRITE, T_GICD_ICENABLER0, 0x00000008u);
    expect_ev(2u, FAKE_EV_WRITE, T_GICC_EOIR, T_IAR_3_CORE3);

    for (i = 0u; i < 2u; i++) {
        fake_log_clear();
        fake_reg_force(T_GICC_IAR, high[i]);
        irq_dispatch();
        TEST_ASSERT_EQUAL_UINT32(3u + i, irq_unhandled_count());
        TEST_ASSERT_EQUAL_UINT32(2u, fake_log_count());
        expect_ev(1u, FAKE_EV_WRITE, T_GICC_EOIR, high[i]);
    }
}

/* ------------------------------------------------------------------ FIQ dispatch (LLR-BSP-216) */

/* LLR-BSP-216: the FIQ software interrupt at the FIQ dispatch: IAR read, handler call, then the
 * read IAR value (source core bits 12:10 included) to GICC_EOIR; nothing else; not counted. */
static void test_fiq_dispatch_sgi(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(T_SGI, h_sgi));
    fake_log_clear();
    fake_reg_force(T_GICC_IAR, T_IAR_2_CORE3);
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    expect_ev(0u, FAKE_EV_READ, T_GICC_IAR, T_IAR_2_CORE3);
    expect_ev(1u, FAKE_EV_CALL, 0u, H_SGI);
    expect_ev(2u, FAKE_EV_WRITE, T_GICC_EOIR, T_IAR_2_CORE3);
    TEST_ASSERT_EQUAL_UINT32(1u, calls_sgi);
    TEST_ASSERT_EQUAL_UINT32(0u, irq_unhandled_count());
}

/* LLR-BSP-216: one call per dispatch (raises merged in the GIC are one acknowledge); the FIQ source
 * (GPT) next to it keeps its own handler. LLR-BSP-146: another SGI at the FIQ dispatch is counted,
 * the value read (source core included) written to GICC_EOIR, then the SGI raised again; no
 * call. */
static void test_fiq_dispatch_sgi_with_fiq_source(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_attach(87u, h_gpt));
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(T_SGI, h_sgi));

    fake_reg_force(T_GICC_IAR, T_SGI);
    irq_fiq_dispatch();
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(2u, calls_sgi);
    TEST_ASSERT_EQUAL_UINT32(0u, calls_gpt);

    fake_reg_force(T_GICC_IAR, 87u);
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(1u, calls_gpt);
    TEST_ASSERT_EQUAL_UINT32(2u, calls_sgi);
    TEST_ASSERT_EQUAL_UINT32(0u, irq_unhandled_count());

    fake_reg_force(T_GICC_IAR, T_IAR_3_CORE3);
    fake_log_clear();
    irq_fiq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    expect_ev(0u, FAKE_EV_READ, T_GICC_IAR, T_IAR_3_CORE3);
    expect_ev(1u, FAKE_EV_WRITE, T_GICC_EOIR, T_IAR_3_CORE3);
    expect_ev(2u, FAKE_EV_WRITE, T_GICD_SGIR, T_SGIR_IRQ_3);
    TEST_ASSERT_EQUAL_UINT32(2u, calls_sgi);
    TEST_ASSERT_EQUAL_UINT32(1u, irq_unhandled_count());
}

/* ------------------------------------------------------------------ IRQ dispatch (LLR-BSP-217) */

/* LLR-BSP-217: the FIQ software interrupt acknowledged at the IRQ dispatch: IAR read, the read
 * value to GICC_EOIR, then one group 0 raise of it (GICD_SGIR, SATT 0); no handler (neither the
 * FIQ one nor an IRQ handler attached for that SGI), not counted. */
static void test_irq_dispatch_sgi(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_attach(T_SGI, h_other));
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(T_SGI, h_sgi));
    fake_log_clear();
    fake_reg_force(T_GICC_IAR, T_IAR_2_CORE3);
    irq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    expect_ev(0u, FAKE_EV_READ, T_GICC_IAR, T_IAR_2_CORE3);
    expect_ev(1u, FAKE_EV_WRITE, T_GICC_EOIR, T_IAR_2_CORE3);
    expect_ev(2u, FAKE_EV_WRITE, T_GICD_SGIR, T_SGIR_FIQ_2);
    TEST_ASSERT_EQUAL_UINT32(0u, calls_sgi);
    TEST_ASSERT_EQUAL_UINT32(0u, calls_other);
    TEST_ASSERT_EQUAL_UINT32(0u, irq_unhandled_count());
}

/* LLR-BSP-217, LLR-BSP-045: another SGI at the IRQ dispatch keeps its own path (the RX SGI 1
 * handler): IAR read, handler call, then the read IAR value (source core included) to GICC_EOIR. */
static void test_irq_dispatch_other_sgi(void)
{
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_attach(1u, h_other));
    TEST_ASSERT_EQUAL_INT32(IRQ_RC_OK, irq_fiq_sgi_attach(T_SGI, h_sgi));
    fake_log_clear();
    fake_reg_force(T_GICC_IAR, T_IAR_1_CORE3);
    irq_dispatch();
    TEST_ASSERT_EQUAL_UINT32(3u, fake_log_count());
    expect_ev(0u, FAKE_EV_READ, T_GICC_IAR, T_IAR_1_CORE3);
    expect_ev(1u, FAKE_EV_CALL, 0u, H_OTHER);
    expect_ev(2u, FAKE_EV_WRITE, T_GICC_EOIR, T_IAR_1_CORE3);
    TEST_ASSERT_EQUAL_UINT32(1u, calls_other);
    TEST_ASSERT_EQUAL_UINT32(0u, calls_sgi);
}

/* ------------------------------------------------------------------ raise (LLR-BSP-218) */

/* LLR-BSP-218: irq_sgi_raise_fiq(id) for id 0..15: one GICD_SGIR write of gic_calc_sgir_fiq(id),
 * no other access. */
static void test_raise_fiq(void)
{
    uint32_t id;

    for (id = 0u; id < 16u; id++) {
        fake_log_clear();
        irq_sgi_raise_fiq(id);
        TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count());
        expect_ev(0u, FAKE_EV_WRITE, T_GICD_SGIR, 0x00010000u | id);
    }
}

/* LLR-BSP-218: an id of 16 or more: no access. */
static void test_raise_fiq_bad_id(void)
{
    irq_sgi_raise_fiq(16u);
    irq_sgi_raise_fiq(0x12u);
    irq_sgi_raise_fiq(0xFFFFFFFFu);
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
}

/* LLR-BSP-142: irq_sgi_raise(id): one GICD_SGIR write for core 0 with SATT 1 for id 0 to 15, no
 * access from 16 on. */
static void test_raise_irq(void)
{
    static const uint32_t bad[] = { 16u, 0x12u, 0xFFFFFFFFu };
    uint32_t i;

    for (i = 0u; i < 16u; i++) {
        fake_log_clear();
        irq_sgi_raise(i);
        TEST_ASSERT_EQUAL_UINT32(1u, fake_log_count());
        expect_ev(0u, FAKE_EV_WRITE, T_GICD_SGIR, 0x00018000u | i);
    }
    fake_log_clear();
    for (i = 0u; i < (uint32_t)(sizeof(bad) / sizeof(bad[0])); i++) {
        irq_sgi_raise(bad[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
}

/* One mask call from each end, A, I and F clear, then all set: it sets the bits set, clears the
 * bits clear and changes no other bit. */
static void check_mask_call(void (*call)(void), uint32_t set, uint32_t clear)
{
    static const uint32_t before[] = { T_CPSR_SVC, T_CPSR_SVC | T_CPSR_A | T_CPSR_I | T_CPSR_F };
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        fake_cpsr = before[i];
        call();
        TEST_ASSERT_EQUAL_HEX32((before[i] | set) & ~clear, fake_cpsr);
    }
}

/* LLR-BSP-043, LLR-BSP-044, LLR-BSP-143, LLR-BSP-144, LLR-BSP-049: each call changes only its own
 * CPSR bits: I, F, or A, I and F; the mode and the other mask bits stay. */
static void test_mask_calls(void)
{
    check_mask_call(irq_cpu_enable, 0u, T_CPSR_I);
    check_mask_call(irq_cpu_disable, T_CPSR_I, 0u);
    check_mask_call(irq_fiq_enable, 0u, T_CPSR_F);
    check_mask_call(irq_fiq_disable, T_CPSR_F, 0u);
    check_mask_call(irq_mask_all, T_CPSR_A | T_CPSR_I | T_CPSR_F, 0u);
}

/* Mask save from each of the four I/F states: I and F set afterwards, the other bits (mode, A)
 * unchanged, the returned value the I and F bits before; restore gives back exactly the state
 * before, and no register access is made. */
static void test_mask_save_restore(void)
{
    const uint32_t states[4] = { 0u, T_CPSR_I, T_CPSR_F, T_CPSR_I | T_CPSR_F };
    uint32_t i;

    for (i = 0u; i < 4u; i++) {
        const uint32_t before = T_CPSR_SVC | T_CPSR_A | states[i];
        uint32_t saved;

        fake_cpsr = before;
        saved = irq_mask_save();
        TEST_ASSERT_EQUAL_HEX32(states[i], saved);
        TEST_ASSERT_EQUAL_HEX32(T_CPSR_SVC | T_CPSR_A | T_CPSR_I | T_CPSR_F, fake_cpsr);
        irq_mask_restore(saved);
        TEST_ASSERT_EQUAL_HEX32(before, fake_cpsr);
    }
    TEST_ASSERT_EQUAL_UINT32(0u, fake_log_count());
}

/* Nested save and restore (a higher level inside a masked access cannot happen, but a caller that
 * already masked one bit keeps it): the inner pair leaves both masked, the outer restores. */
static void test_mask_save_restore_nested(void)
{
    uint32_t outer;
    uint32_t inner;

    fake_cpsr = T_CPSR_SVC;
    outer = irq_mask_save();
    inner = irq_mask_save();
    TEST_ASSERT_EQUAL_HEX32(T_CPSR_I | T_CPSR_F, inner);
    irq_mask_restore(inner);
    TEST_ASSERT_EQUAL_HEX32(T_CPSR_SVC | T_CPSR_I | T_CPSR_F, fake_cpsr);
    irq_mask_restore(outer);
    TEST_ASSERT_EQUAL_HEX32(T_CPSR_SVC, fake_cpsr);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sgi_attach);
    RUN_TEST(test_sgi_attach_range_ends);
    RUN_TEST(test_sgi_attach_refused);
    RUN_TEST(test_sgi_attach_refused_keeps_record);
    RUN_TEST(test_init_clears_record);
    RUN_TEST(test_init_refused_keeps_record);
    RUN_TEST(test_init_bad_lines);
    RUN_TEST(test_init_active);
    RUN_TEST(test_init_drain);
    RUN_TEST(test_init_drain_bound);
    RUN_TEST(test_attach_refused);
    RUN_TEST(test_dispatch_spurious);
    RUN_TEST(test_irq_dispatch_unhandled);
    RUN_TEST(test_fiq_dispatch_sgi);
    RUN_TEST(test_fiq_dispatch_sgi_with_fiq_source);
    RUN_TEST(test_irq_dispatch_sgi);
    RUN_TEST(test_irq_dispatch_other_sgi);
    RUN_TEST(test_raise_fiq);
    RUN_TEST(test_raise_fiq_bad_id);
    RUN_TEST(test_raise_irq);
    RUN_TEST(test_mask_calls);
    RUN_TEST(test_mask_save_restore);
    RUN_TEST(test_mask_save_restore_nested);
    return UNITY_END();
}
