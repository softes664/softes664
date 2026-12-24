/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * GIC register values and dispatch decisions (pure C, host-testable): word offsets, bits and values
 * of the distributor registers used by irq.c, the actions of its IRQ and FIQ dispatch, and its line
 * count and attach checks. ARM Generic Interrupt Controller Architecture v1 (register layout,
 * GICD_TYPER, GICC_IAR) and Cortex-A9 MPCore TRM (GICD_SGIR with the Security Extensions).
 * Requirements: LLR-BSP-150..156, 219, 220.
 */
#ifndef BSP_GIC_CALC_H
#define BSP_GIC_CALC_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Returns the byte offset, from the register base, of the 32-bit word that holds the bit of
 * interrupt id in a register with one bit per ID (GICD_ISENABLER, GICD_ICENABLER, GICD_IGROUPR):
 * (id / 32) * 4. Preconditions: none. Pure function.
 */
uint32_t gic_calc_word_offset(uint32_t id);

/*
 * Returns the bit of interrupt id in its word (gic_calc_word_offset()): 1 << (id % 32).
 * Preconditions: none. Pure function.
 */
uint32_t gic_calc_bit(uint32_t id);

/*
 * Returns the byte offset, from GICD_IPRIORITYR, of the 32-bit word that holds the priority byte
 * of interrupt id: (id / 4) * 4. Preconditions: none. Pure function.
 */
uint32_t gic_calc_prio_offset(uint32_t id);

/*
 * Returns word with the priority byte of interrupt id (byte id % 4) replaced by the low 8 bits of
 * prio, the other bytes unchanged. Preconditions: none. Pure function.
 */
uint32_t gic_calc_prio_word(uint32_t word, uint32_t id, uint32_t prio);

/*
 * Returns the GICD_SGIR value that raises software interrupt (id & 0xF) on core 0 as a group 1
 * interrupt: TargetListFilter 0, CPUTargetList 0x01 (bits 23:16), SATT 1 (bit 15), SGIINTID
 * (bits 3:0). Preconditions: none. Pure function.
 */
uint32_t gic_calc_sgir(uint32_t id);

/*
 * Returns the GICD_SGIR value that raises software interrupt (id & 0xF) on core 0 as a group 0
 * interrupt: (1 << 16) | (id & 0xF), i.e. TargetListFilter 0, CPUTargetList 0x01 (bits 23:16),
 * SATT 0 (bit 15 clear: forwarded only when the interrupt is in group 0), SGIINTID (bits 3:0).
 * Preconditions: none. Pure function.
 */
uint32_t gic_calc_sgir_fiq(uint32_t id);

/* Number of software-generated interrupts (SGI): IDs 0 .. GIC_SGI_COUNT - 1. */
#define GIC_SGI_COUNT       16u

/*
 * Returns true when the GIC implements id_count interrupt IDs: 32 * ((typer & 0x1F) + 1) equals
 * id_count (GICD_TYPER ITLinesNumber, bits 4:0; the other bits have no effect). Preconditions:
 * none. Pure function.
 */
bool gic_calc_lines_ok(uint32_t typer, uint32_t id_count);

/* Results of gic_calc_attach_check(). */
#define GIC_ATTACH_OK           0u  /* id and handler can be attached */
#define GIC_ATTACH_BAD_ID       1u  /* id is a PPI (16..31) or not lower than id_count */
#define GIC_ATTACH_NO_HANDLER   2u  /* id can be attached, but there is no handler */

/*
 * Returns the attach decision of irq_attach() and irq_fiq_attach() (id_count IRQ_COUNT) and of
 * irq_fiq_sgi_attach() (id_count GIC_SGI_COUNT: software interrupts only), id first, then the
 * handler: GIC_ATTACH_BAD_ID when id is from 16 to 31 (a private peripheral interrupt, PPI) or not
 * lower than id_count; else GIC_ATTACH_NO_HANDLER when has_handler is false; else GIC_ATTACH_OK (a
 * software interrupt 0..15 or a shared interrupt 32..id_count - 1 with a handler).
 * Preconditions: none. Pure function.
 */
uint32_t gic_calc_attach_check(uint32_t id, bool has_handler, uint32_t id_count);

/* GICC_IAR interrupt ID read when no interrupt is pending (spurious): no end of interrupt. */
#define GIC_ID_SPURIOUS     1023u

/* Actions of the interrupt dispatch: bit set returned by gic_calc_irq_action(),
 * gic_calc_fiq_action() and gic_calc_sgi_fiq_action(), performed by irq.c in this order: call,
 * count, disable, EOI, raise. */
#define GIC_ACT_NONE            0x00u   /* nothing (spurious ID 1023: no end of interrupt) */
#define GIC_ACT_CALL            0x01u   /* call the handler recorded for the ID */
#define GIC_ACT_COUNT           0x02u   /* count the interrupt as unhandled */
#define GIC_ACT_DISABLE         0x04u   /* disable the ID in the distributor */
#define GIC_ACT_EOI             0x08u   /* write the acknowledged IAR value to GICC_EOIR */
#define GIC_ACT_RERAISE         0x10u   /* raise the software interrupt ID again (after the EOI) */
#define GIC_ACT_RERAISE_FIQ     0x20u   /* raise the SGI ID again as group 0 (after the EOI) */

/*
 * Returns the actions of the IRQ dispatch for the interrupt ID id read from GICC_IAR (0..1023):
 * ID 1023 (spurious): GIC_ACT_NONE. The FIQ source (id == fiq_id, fiq_id lower than id_count;
 * acknowledged at the IRQ level when it became pending after the IRQ entry): GIC_ACT_EOI only.
 * Else an ID lower than id_count with a handler (has_handler): GIC_ACT_CALL | GIC_ACT_EOI. Else
 * GIC_ACT_COUNT | GIC_ACT_EOI, with GIC_ACT_DISABLE for an ID lower than id_count.
 * fiq_id not lower than id_count means no FIQ source. Preconditions: none. Pure function.
 */
uint32_t gic_calc_irq_action(uint32_t id, uint32_t fiq_id, bool has_handler, uint32_t id_count);

/*
 * Returns the actions of the FIQ dispatch for the interrupt ID id read from GICC_IAR (0..1023):
 * ID 1023: GIC_ACT_NONE. The FIQ source (id == fiq_id, fiq_id lower than id_count) with its
 * handler (has_handler): GIC_ACT_CALL | GIC_ACT_EOI. Any other ID (the FIQ source withdrawn after
 * the FIQ entry; no IRQ handler runs at the FIQ level): GIC_ACT_COUNT | GIC_ACT_EOI, with
 * GIC_ACT_RERAISE for a software interrupt (ID lower than GIC_SGI_COUNT). Preconditions: none.
 * Pure function.
 */
uint32_t gic_calc_fiq_action(uint32_t id, uint32_t fiq_id, bool has_handler, uint32_t id_count);

/*
 * Returns the actions of a dispatch for the FIQ software interrupt (irq_fiq_sgi_attach()), taken
 * by both dispatches before gic_calc_irq_action() and gic_calc_fiq_action(), which apply only when
 * it returns GIC_ACT_NONE. id is the interrupt ID read from GICC_IAR, sgi_id the recorded FIQ
 * software interrupt (GIC_SGI_COUNT or more: none attached), at_fiq true for the FIQ dispatch:
 * GIC_ACT_NONE when sgi_id is not lower than GIC_SGI_COUNT or id differs from sgi_id; else
 * GIC_ACT_CALL | GIC_ACT_EOI when at_fiq is true; else GIC_ACT_EOI | GIC_ACT_RERAISE_FIQ
 * (acknowledged at the IRQ dispatch: ended, then raised again as group 0, so it is taken as FIQ).
 * Preconditions: none. Pure function.
 */
uint32_t gic_calc_sgi_fiq_action(uint32_t id, uint32_t sgi_id, bool at_fiq);

#endif /* BSP_GIC_CALC_H */
