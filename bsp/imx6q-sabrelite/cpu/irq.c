/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * GIC driver of core 0 (irq.h): distributor and CPU interface set-up, the one FIQ source and the
 * FIQ software interrupt, IRQ/FIQ dispatch and the mask helpers; the register values and dispatch
 * decisions are in gic_calc.c. Module irq. Details: irq.h.
 */
#include <stdbool.h>
#include <stdint.h>
#include "irq.h"
#include "gic_calc.h"
#include "regs.h"

/*
 * GIC registers: ARM Generic Interrupt Controller Architecture v1 (with the Security Extensions)
 * and Cortex-A9 MPCore TRM (private memory region). PERIPHBASE on i.MX6Q is 0x00A00000: CPU
 * interface at +0x100, distributor at +0x1000. The core runs in the secure state: every interrupt
 * is group 1 (IRQ) except the one FIQ source and the one FIQ software interrupt (group 0, signalled
 * as FIQ: GICC_CTLR FIQEn); group 1 interrupts are acknowledged through GICC_IAR (AckCtl).
 */
#define GICC_BASE       (A9_PERIPH_BASE + 0x0100u)
#define GICD_BASE       (A9_PERIPH_BASE + 0x1000u)

#define GICC_CTLR       (GICC_BASE + 0x00u)
#define GICC_PMR        (GICC_BASE + 0x04u)
#define GICC_BPR        (GICC_BASE + 0x08u)
#define GICC_IAR        (GICC_BASE + 0x0Cu)
#define GICC_EOIR       (GICC_BASE + 0x10u)
#define GICC_RPR        (GICC_BASE + 0x14u)

#define GICD_CTLR       (GICD_BASE + 0x000u)
#define GICD_TYPER      (GICD_BASE + 0x004u)
#define GICD_IGROUPR    (GICD_BASE + 0x080u)
#define GICD_ISENABLER  (GICD_BASE + 0x100u)
#define GICD_ICENABLER  (GICD_BASE + 0x180u)
#define GICD_ISPENDR    (GICD_BASE + 0x200u)
#define GICD_ICPENDR    (GICD_BASE + 0x280u)
#define GICD_ISACTIVER  (GICD_BASE + 0x300u)    /* GIC v1 Active Bit registers: read only */
#define GICD_IPRIORITYR (GICD_BASE + 0x400u)
#define GICD_ITARGETSR  (GICD_BASE + 0x800u)
#define GICD_ICFGR      (GICD_BASE + 0xC00u)
#define GICD_SGIR       (GICD_BASE + 0xF00u)

#define GICD_CTLR_GRP0_GRP1 0x3u    /* forward group 0 and group 1 */
/* GICC_CTLR (secure view): EnableS (0), EnableNS (1), AckCtl (2), FIQEn (3). */
#define GICC_CTLR_FIQ_IRQ   0xFu

#define GIC_PRIO_DEFAULT 0xA0u      /* every IRQ, the RX SGI among them */
#define GIC_PRIO_FIQ     0x80u      /* the FIQ source: above every IRQ */
#define GIC_PMR_ALLOW    0xF0u
#define GIC_TARGET_CPU0  0x01010101u
#define GIC_ALL_GROUP1   0xFFFFFFFFu
#define GIC_IAR_ID_MASK  0x3FFu
#define GIC_RPR_MASK     0xFFu      /* priority field of GICC_RPR */
#define GIC_PRIO_IDLE    0xFFu      /* GICC_RPR with no active interrupt */
#define GIC_FIRST_SPI    32u
#define FIQ_NONE         IRQ_COUNT  /* no FIQ source recorded */
#define FIQ_SGI_NONE     GIC_SGI_COUNT  /* no FIQ software interrupt recorded */
#define GIC_SGI_MASK     (((uint32_t)1u << GIC_SGI_COUNT) - 1u) /* SGI bits of GICD_ISPENDR0 */
/* Bound of the SGI drain: 16 SGIs, each pending once per source core (GIC v1, up to 4 cores), are
 * 64 acknowledges; the rest covers GICC_IAR reads that come before the CPU interface signals a
 * pending SGI. */
#define GIC_SGI_DRAIN_MAX 256u

static irq_handler_t handlers[IRQ_COUNT];
/* Unhandled counts (one writer each, the IRQ and the FIQ dispatch; read by
 * irq_unhandled_count() at any level; set to 0 only by irq_init(), interrupts masked). */
static volatile uint32_t unhandled_irq;
static volatile uint32_t unhandled_fiq;
static uint32_t fiq_id = FIQ_NONE;
static irq_handler_t fiq_handler;
/* FIQ software interrupt (irq_fiq_sgi_attach()): written only at start-up, interrupts masked. */
static uint32_t fiq_sgi_id = FIQ_SGI_NONE;
static irq_handler_t fiq_sgi_handler;

/* Implements: LLR-BSP-040 */
static uint32_t read_cbar(void)
{
    uint32_t cbar;
    __asm__ volatile("mrc p15, 4, %0, c15, c0, 0" : "=r"(cbar));
    return cbar;
}

/* An interrupt acknowledged and never ended by the loader stays active: it blocks its own ID and
 * every interrupt of the same or lower priority on this CPU interface. GIC v1 has no active clear
 * register, and an EOI is only defined for the most recently acknowledged interrupt (an SGI also
 * needs its unknown source core), so it is reported, not ended. Reads the GICD_ISACTIVERn of the
 * IRQ_COUNT IDs (the line count checked by irq_init()) and the running priority (GICC_RPR, 0xFF
 * when idle). */
/* Implements: LLR-BSP-148 */
static bool active_found(void)
{
    bool active = (reg_read(GICC_RPR) & GIC_RPR_MASK) != GIC_PRIO_IDLE;
    uint32_t i;

    for (i = 0u; i < IRQ_COUNT; i += 32u) {
        if (reg_read(GICD_ISACTIVER + gic_calc_word_offset(i)) != 0u) {
            active = true;
        }
    }
    return active;
}

/* An SGI cannot be disabled and GICD_ICPENDR0 does not clear its pending state (Cortex-A9 MPCore
 * GIC): an SGI left pending by the loader is acknowledged and ended here, IRQs and FIQs masked,
 * so no handler attached later sees it. Reads GICD_ISPENDR0 until no SGI is pending, at most
 * GIC_SGI_DRAIN_MAX GICC_IAR reads; each acknowledged ID (not spurious) gets its EOI. */
/* Implements: LLR-BSP-147 */
static int32_t sgi_drain(void)
{
    uint32_t n = 0u;
    bool pending = (reg_read(GICD_ISPENDR) & GIC_SGI_MASK) != 0u;

    while (pending && (n < GIC_SGI_DRAIN_MAX)) {
        const uint32_t iar = reg_read(GICC_IAR);

        if ((iar & GIC_IAR_ID_MASK) != GIC_ID_SPURIOUS) {
            reg_write(GICC_EOIR, iar);
        }
        pending = (reg_read(GICD_ISPENDR) & GIC_SGI_MASK) != 0u;
        n++;
    }
    return pending ? IRQ_RC_SGI_PENDING : IRQ_RC_OK;
}

/* The set-up of the IRQ_COUNT IDs after the CBAR and line count checks of irq_init(). */
/* Implements: LLR-BSP-041, LLR-BSP-147, LLR-BSP-148, LLR-BSP-215 */
static int32_t gic_setup(void)
{
    uint32_t i;

    reg_write(GICD_CTLR, 0u);
    for (i = 0u; i < IRQ_COUNT; i += 32u) {
        reg_write(GICD_ICENABLER + gic_calc_word_offset(i), 0xFFFFFFFFu);
        reg_write(GICD_ICPENDR + gic_calc_word_offset(i), 0xFFFFFFFFu);
        reg_write(GICD_IGROUPR + gic_calc_word_offset(i), GIC_ALL_GROUP1);
    }
    for (i = 0u; i < IRQ_COUNT; i += 4u) {
        reg_write(GICD_IPRIORITYR + i, GIC_PRIO_DEFAULT * 0x01010101u);
    }
    for (i = GIC_FIRST_SPI; i < IRQ_COUNT; i += 4u) {
        reg_write(GICD_ITARGETSR + i, GIC_TARGET_CPU0);
    }
    for (i = GIC_FIRST_SPI; i < IRQ_COUNT; i += 16u) {
        reg_write(GICD_ICFGR + (i / 4u), 0u);   /* level-sensitive */
    }
    for (i = 0u; i < IRQ_COUNT; i++) {
        handlers[i] = (irq_handler_t)0;
    }
    fiq_id = FIQ_NONE;
    fiq_handler = (irq_handler_t)0;
    fiq_sgi_id = FIQ_SGI_NONE;
    fiq_sgi_handler = (irq_handler_t)0;
    unhandled_irq = 0u;
    unhandled_fiq = 0u;

    reg_write(GICD_CTLR, GICD_CTLR_GRP0_GRP1);
    reg_write(GICC_PMR, GIC_PMR_ALLOW);
    reg_write(GICC_BPR, 0u);
    reg_write(GICC_CTLR, GICC_CTLR_FIQ_IRQ);
    return active_found() ? IRQ_RC_ACTIVE : sgi_drain();
}

/* The GIC must implement exactly IRQ_COUNT lines (GICD_TYPER ITLinesNumber, gic_calc_lines_ok()):
 * with more, the higher IDs would stay as the loader set them; with fewer, the set-up would write
 * beyond them. Both checks come before any GIC write. */
/* Implements: LLR-BSP-040, LLR-BSP-041, LLR-BSP-147, LLR-BSP-148, LLR-BSP-149, LLR-BSP-215 */
int32_t irq_init(void)
{
    int32_t rc = IRQ_RC_BAD_BASE;

    if ((read_cbar() & 0xFFFF8000u) == A9_PERIPH_BASE) {
        if (gic_calc_lines_ok(reg_read(GICD_TYPER), IRQ_COUNT)) {
            rc = gic_setup();
        } else {
            rc = IRQ_RC_BAD_LINES;
        }
    }
    return rc;
}

/* Result of the attach checks (gic_calc_attach_check() over the IDs below id_count, id first,
 * then the handler) as the status of irq_attach() and irq_fiq_attach() (id_count IRQ_COUNT) and of
 * irq_fiq_sgi_attach() (id_count GIC_SGI_COUNT: software interrupts only): IRQ_RC_OK only for
 * GIC_ATTACH_OK. */
/* Implements: LLR-BSP-042, LLR-BSP-140, LLR-BSP-214 */
static int32_t attach_check(uint32_t id, irq_handler_t handler, uint32_t id_count)
{
    const uint32_t chk = gic_calc_attach_check(id, handler != (irq_handler_t)0, id_count);
    int32_t rc;

    if (chk == GIC_ATTACH_OK) {
        rc = IRQ_RC_OK;
    } else if (chk == GIC_ATTACH_NO_HANDLER) {
        rc = IRQ_RC_NO_HANDLER;
    } else {
        rc = IRQ_RC_BAD_ID;
    }
    return rc;
}

/* Implements: LLR-BSP-042 */
int32_t irq_attach(uint32_t id, irq_handler_t handler)
{
    const int32_t rc = attach_check(id, handler, IRQ_COUNT);

    if (rc == IRQ_RC_OK) {
        handlers[id] = handler;
        reg_write(GICD_ISENABLER + gic_calc_word_offset(id), gic_calc_bit(id));
    }
    return rc;
}

/* Group 0 (signalled as FIQ) and the FIQ priority for interrupt id: GICD_IGROUPR bit cleared,
 * then the GICD_IPRIORITYR byte set, each by read-modify-write. */
/* Implements: LLR-BSP-140, LLR-BSP-214 */
static void set_group0_fiq(uint32_t id)
{
    const uint32_t group = GICD_IGROUPR + gic_calc_word_offset(id);
    const uint32_t prio = GICD_IPRIORITYR + gic_calc_prio_offset(id);

    reg_write(group, reg_read(group) & ~gic_calc_bit(id));
    reg_write(prio, gic_calc_prio_word(reg_read(prio), id, GIC_PRIO_FIQ));
}

/* Implements: LLR-BSP-140 */
int32_t irq_fiq_attach(uint32_t id, irq_handler_t handler)
{
    const int32_t rc = attach_check(id, handler, IRQ_COUNT);

    if (rc == IRQ_RC_OK) {
        fiq_handler = handler;
        fiq_id = id;
        set_group0_fiq(id);
        reg_write(GICD_ISENABLER + gic_calc_word_offset(id), gic_calc_bit(id));
    }
    return rc;
}

/* Group 0, priority of the FIQ source; no enable write: an SGI is always enabled. */
/* Implements: LLR-BSP-214 */
int32_t irq_fiq_sgi_attach(uint32_t id, irq_handler_t handler)
{
    const int32_t rc = attach_check(id, handler, GIC_SGI_COUNT);

    if (rc == IRQ_RC_OK) {
        fiq_sgi_handler = handler;
        fiq_sgi_id = id;
        set_group0_fiq(id);
    }
    return rc;
}

/* Implements: LLR-BSP-218 */
void irq_sgi_raise_fiq(uint32_t id)
{
    if (id < GIC_SGI_COUNT) {
        reg_write(GICD_SGIR, gic_calc_sgir_fiq(id));
    }
}

/* Implements: LLR-BSP-142 */
void irq_sgi_raise(uint32_t id)
{
    if (id < GIC_SGI_COUNT) {
        reg_write(GICD_SGIR, gic_calc_sgir(id));
    }
}

/* CPSR mask bits: one instruction each; the "memory" clobber keeps the compiler from moving memory
 * accesses across the mask change. I and F bits of the CPSR (ARM ARM B1.3.3). */
#define CPSR_I_BIT      0x00000080u
#define CPSR_F_BIT      0x00000040u

/* Read the CPSR. */
/* Implements: LLR-BSP-234 */
static uint32_t cpsr_current(void)
{
    uint32_t cpsr;

    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr) : : "memory");
    return cpsr;
}

/* Set the CPSR I and F bits with one instruction: IRQ and FIQ masked. */
/* Implements: LLR-BSP-234 */
static void cpsr_if_mask(void)
{
    __asm__ volatile("cpsid if" ::: "memory");
}

/* Clear the CPSR I bit: IRQ unmasked. */
/* Implements: LLR-BSP-043, LLR-BSP-235 */
static void cpsr_irq_unmask(void)
{
    __asm__ volatile("cpsie i" ::: "memory");
}

/* Set the CPSR I bit: IRQ masked. */
/* Implements: LLR-BSP-044 */
static void cpsr_irq_mask(void)
{
    __asm__ volatile("cpsid i" ::: "memory");
}

/* Clear the CPSR F bit: FIQ unmasked. */
/* Implements: LLR-BSP-143, LLR-BSP-235 */
static void cpsr_fiq_unmask(void)
{
    __asm__ volatile("cpsie f" ::: "memory");
}

/* Set the CPSR F bit: FIQ masked. */
/* Implements: LLR-BSP-144 */
static void cpsr_fiq_mask(void)
{
    __asm__ volatile("cpsid f" ::: "memory");
}

/* Set the CPSR A, I and F bits with one instruction: asynchronous aborts, IRQ and FIQ masked. */
/* Implements: LLR-BSP-049 */
static void cpsr_all_mask(void)
{
    __asm__ volatile("cpsid aif" ::: "memory");
}

/* Implements: LLR-BSP-043 */
void irq_cpu_enable(void)
{
    cpsr_irq_unmask();
}

/* Implements: LLR-BSP-044 */
void irq_cpu_disable(void)
{
    cpsr_irq_mask();
}

/* Implements: LLR-BSP-143 */
void irq_fiq_enable(void)
{
    cpsr_fiq_unmask();
}

/* Implements: LLR-BSP-144 */
void irq_fiq_disable(void)
{
    cpsr_fiq_mask();
}

/* Implements: LLR-BSP-049 */
void irq_mask_all(void)
{
    cpsr_all_mask();
}

/* The CPSR is read before the mask: an interrupt taken between the two returns with the CPSR it
 * found, so the value read is the one of the caller. Constant time, no loop. */
/* Implements: LLR-BSP-234 */
uint32_t irq_mask_save(void)
{
    const uint32_t prev = cpsr_current() & (CPSR_I_BIT | CPSR_F_BIT);

    cpsr_if_mask();
    return prev;
}

/* Unmask only what was unmasked at the irq_mask_save() call: FIQ first, then IRQ. */
/* Implements: LLR-BSP-235 */
void irq_mask_restore(uint32_t saved)
{
    if ((saved & CPSR_F_BIT) == 0u) {
        cpsr_fiq_unmask();
    }
    if ((saved & CPSR_I_BIT) == 0u) {
        cpsr_irq_unmask();
    }
}

/* Implements: LLR-BSP-047 */
uint32_t irq_unhandled_count(void)
{
    return unhandled_irq + unhandled_fiq;
}

/* The actions of gic_calc_sgi_fiq_action() for the FIQ software interrupt acknowledged as iar (both
 * dispatches): call its handler, end of interrupt with the read value, raise it again as group 0;
 * never counted. */
/* Implements: LLR-BSP-216, LLR-BSP-217 */
static void sgi_fiq_perform(uint32_t iar, uint32_t act)
{
    if ((act & GIC_ACT_CALL) != 0u) {
        fiq_sgi_handler();
    }
    if ((act & GIC_ACT_EOI) != 0u) {
        reg_write(GICC_EOIR, iar);
    }
    if ((act & GIC_ACT_RERAISE_FIQ) != 0u) {
        irq_sgi_raise_fiq(iar & GIC_IAR_ID_MASK);
    }
}

/* The decisions are gic_calc_sgi_fiq_action() first, then gic_calc_irq_action() (both host-tested);
 * this function performs their actions. */
/* Implements: LLR-BSP-045, LLR-BSP-046, LLR-BSP-141, LLR-BSP-217 */
void irq_dispatch(void)
{
    const uint32_t iar = reg_read(GICC_IAR);
    const uint32_t id = iar & GIC_IAR_ID_MASK;
    const uint32_t sgi_act = gic_calc_sgi_fiq_action(id, fiq_sgi_id, false);

    if (sgi_act != GIC_ACT_NONE) {
        sgi_fiq_perform(iar, sgi_act);
    } else {
        const bool has_handler = (id < IRQ_COUNT) && (handlers[id] != (irq_handler_t)0);
        const uint32_t act = gic_calc_irq_action(id, fiq_id, has_handler, IRQ_COUNT);

        if (((act & GIC_ACT_CALL) != 0u) && (id < IRQ_COUNT)) {
            handlers[id]();
        }
        if ((act & GIC_ACT_COUNT) != 0u) {
            unhandled_irq++;
        }
        if ((act & GIC_ACT_DISABLE) != 0u) {
            reg_write(GICD_ICENABLER + gic_calc_word_offset(id), gic_calc_bit(id));
        }
        if ((act & GIC_ACT_EOI) != 0u) {
            reg_write(GICC_EOIR, iar);
        }
    }
}

/* The decisions are gic_calc_sgi_fiq_action() first, then gic_calc_fiq_action() (both
 * host-tested); this function performs their actions. An interrupt other than the FIQ source and
 * the FIQ software interrupt (withdrawn after the FIQ entry) gets no IRQ handler at FIQ: a level
 * SPI is pending again after the EOI, an SGI is raised again after it. */
/* Implements: LLR-BSP-145, LLR-BSP-146, LLR-BSP-216 */
void irq_fiq_dispatch(void)
{
    const uint32_t iar = reg_read(GICC_IAR);
    const uint32_t id = iar & GIC_IAR_ID_MASK;
    const uint32_t sgi_act = gic_calc_sgi_fiq_action(id, fiq_sgi_id, true);

    if (sgi_act != GIC_ACT_NONE) {
        sgi_fiq_perform(iar, sgi_act);
    } else {
        const uint32_t act = gic_calc_fiq_action(id, fiq_id, fiq_handler != (irq_handler_t)0,
                                                 IRQ_COUNT);

        if ((act & GIC_ACT_CALL) != 0u) {
            fiq_handler();
        }
        if ((act & GIC_ACT_COUNT) != 0u) {
            unhandled_fiq++;
        }
        if ((act & GIC_ACT_EOI) != 0u) {
            reg_write(GICC_EOIR, iar);
        }
        if ((act & GIC_ACT_RERAISE) != 0u) {
            irq_sgi_raise(id);
        }
    }
}
