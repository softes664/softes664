/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * GIC register values, dispatch actions (the FIQ software interrupt's too), line count and attach
 * checks (pure C, host-tested: tests/bsp/test_gic_calc.c). ARM Generic Interrupt Controller
 * Architecture v1 (distributor register layout, GICD_TYPER, GICC_IAR), Cortex-A9 MPCore TRM
 * (GICD_SGIR).
 */
#include <stdbool.h>
#include <stdint.h>
#include "gic_calc.h"

#define IDS_PER_WORD        32u     /* one-bit-per-ID registers */
#define PRIOS_PER_WORD      4u      /* GICD_IPRIORITYR: one byte per ID */
#define WORD_BYTES          4u
#define PRIO_BITS           8u
#define PRIO_MASK           0xFFu
#define SGIR_TARGET_CPU0    ((uint32_t)1u << 16)    /* CPUTargetList bit of core 0 */
#define SGIR_SATT           ((uint32_t)1u << 15)    /* forward only as group 1 (clear: group 0) */
#define SGIR_ID_MASK        0xFu
#define TYPER_LINES_MASK    0x1Fu   /* GICD_TYPER ITLinesNumber, bits 4:0 */
#define SPI_FIRST_ID        32u     /* IDs GIC_SGI_COUNT .. SPI_FIRST_ID - 1 are PPIs */

/* Implements: LLR-BSP-150 */
uint32_t gic_calc_word_offset(uint32_t id)
{
    return (id / IDS_PER_WORD) * WORD_BYTES;
}

/* Implements: LLR-BSP-150 */
uint32_t gic_calc_bit(uint32_t id)
{
    return (uint32_t)1u << (id % IDS_PER_WORD);
}

/* Implements: LLR-BSP-151 */
uint32_t gic_calc_prio_offset(uint32_t id)
{
    return (id / PRIOS_PER_WORD) * WORD_BYTES;
}

/* Implements: LLR-BSP-151 */
uint32_t gic_calc_prio_word(uint32_t word, uint32_t id, uint32_t prio)
{
    const uint32_t shift = (id % PRIOS_PER_WORD) * PRIO_BITS;

    return (word & ~(PRIO_MASK << shift)) | ((prio & PRIO_MASK) << shift);
}

/* Implements: LLR-BSP-152 */
uint32_t gic_calc_sgir(uint32_t id)
{
    return SGIR_TARGET_CPU0 | SGIR_SATT | (id & SGIR_ID_MASK);
}

/* Implements: LLR-BSP-219 */
uint32_t gic_calc_sgir_fiq(uint32_t id)
{
    return SGIR_TARGET_CPU0 | (id & SGIR_ID_MASK);
}

/* Implements: LLR-BSP-153 */
uint32_t gic_calc_irq_action(uint32_t id, uint32_t fiq_id, bool has_handler, uint32_t id_count)
{
    uint32_t act;

    if (id == GIC_ID_SPURIOUS) {
        act = GIC_ACT_NONE;
    } else if ((fiq_id < id_count) && (id == fiq_id)) {
        act = GIC_ACT_EOI;                      /* pending again after the EOI, taken as FIQ */
    } else if ((id < id_count) && has_handler) {
        act = GIC_ACT_CALL | GIC_ACT_EOI;
    } else if (id < id_count) {
        act = GIC_ACT_COUNT | GIC_ACT_DISABLE | GIC_ACT_EOI;
    } else {
        act = GIC_ACT_COUNT | GIC_ACT_EOI;
    }
    return act;
}

/* Implements: LLR-BSP-154 */
uint32_t gic_calc_fiq_action(uint32_t id, uint32_t fiq_id, bool has_handler, uint32_t id_count)
{
    uint32_t act;

    if (id == GIC_ID_SPURIOUS) {
        act = GIC_ACT_NONE;
    } else if ((fiq_id < id_count) && (id == fiq_id) && has_handler) {
        act = GIC_ACT_CALL | GIC_ACT_EOI;
    } else if (id < GIC_SGI_COUNT) {
        act = GIC_ACT_COUNT | GIC_ACT_EOI | GIC_ACT_RERAISE;
    } else {
        act = GIC_ACT_COUNT | GIC_ACT_EOI;
    }
    return act;
}

/* Implements: LLR-BSP-220 */
uint32_t gic_calc_sgi_fiq_action(uint32_t id, uint32_t sgi_id, bool at_fiq)
{
    uint32_t act;

    if ((sgi_id >= GIC_SGI_COUNT) || (id != sgi_id)) {
        act = GIC_ACT_NONE;
    } else if (at_fiq) {
        act = GIC_ACT_CALL | GIC_ACT_EOI;
    } else {
        act = GIC_ACT_EOI | GIC_ACT_RERAISE_FIQ;  /* taken as FIQ after the EOI */
    }
    return act;
}

/* Implements: LLR-BSP-155 */
bool gic_calc_lines_ok(uint32_t typer, uint32_t id_count)
{
    return (IDS_PER_WORD * ((typer & TYPER_LINES_MASK) + 1u)) == id_count;
}

/* Implements: LLR-BSP-156 */
uint32_t gic_calc_attach_check(uint32_t id, bool has_handler, uint32_t id_count)
{
    uint32_t chk;

    if (((id >= GIC_SGI_COUNT) && (id < SPI_FIRST_ID)) || (id >= id_count)) {
        chk = GIC_ATTACH_BAD_ID;
    } else if (!has_handler) {
        chk = GIC_ATTACH_NO_HANDLER;
    } else {
        chk = GIC_ATTACH_OK;
    }
    return chk;
}
