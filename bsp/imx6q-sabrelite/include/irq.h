/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Cortex-A9 MPCore GIC (PL390-compatible, GIC v1 with Security Extensions), core 0, secure state.
 * Every interrupt is an IRQ (group 1, priority 0xA0) except one FIQ source (group 0, priority
 * 0x80, irq_fiq_attach()): the schedule compare (IRQ_ID_GPT), and one FIQ software interrupt
 * (group 0, priority 0x80, irq_fiq_sgi_attach(), raised by irq_sgi_raise_fiq()): the schedule
 * pend of the board binding. The RX level is a software interrupt (SGI, ID 0..15 chosen by the
 * board binding; group 1: IRQ, below the FIQ), attached with irq_attach() and raised by
 * irq_sgi_raise().
 * Requirements: LLR-BSP-040..047, 049, 140..149, 214..218, 234, 235.
 */
#ifndef BSP_IRQ_H
#define BSP_IRQ_H

#include <stdint.h>

#define IRQ_COUNT      160u          /* i.MX6Q: 32 private + 128 shared */
#define IRQ_SPI(n)     ((n) + 32u)   /* RM interrupt number -> GIC ID */
#define IRQ_ID_GPT     IRQ_SPI(55u)

typedef void (*irq_handler_t)(void);

/* Results of irq_init(), irq_attach(), irq_fiq_attach() and irq_fiq_sgi_attach(). */
#define IRQ_RC_OK           ((int32_t)0)
#define IRQ_RC_BAD_BASE     ((int32_t)-1) /* GIC base does not match CBAR: no GIC access made */
#define IRQ_RC_SGI_PENDING  ((int32_t)-2) /* an SGI still pending after the drain bound */
#define IRQ_RC_ACTIVE       ((int32_t)-3) /* an interrupt left active: no SGI drain made */
#define IRQ_RC_BAD_LINES    ((int32_t)-4) /* GICD_TYPER line count not IRQ_COUNT: no GIC write */
#define IRQ_RC_BAD_ID       ((int32_t)-5) /* attach: id not an SGI (0..15) or SPI (32..159) */
#define IRQ_RC_NO_HANDLER   ((int32_t)-6) /* attach: handler is NULL */

/*
 * Check the GIC (base address against CBAR, then the line count of GICD_TYPER, 32 * (ITLinesNumber
 * + 1), against IRQ_COUNT; both before any GIC write) and set it up for core 0: every interrupt
 * (IRQ_COUNT IDs) disabled, not pending, group 1 (IRQ) and at priority 0xA0, shared interrupts
 * level-sensitive and targeted to core 0, handlers, FIQ source and FIQ software interrupt cleared,
 * unhandled count 0; distributor (both groups) and CPU interface enabled (group 0 as FIQ, group 1
 * as IRQ acknowledged by GICC_IAR) with priority mask 0xF0; then a check that no interrupt is
 * active (one acknowledged and never ended by the loader blocks its own and every lower priority;
 * it cannot be ended here); then every pending SGI (one left by the loader: SGIs cannot be disabled
 * and are not cleared through GICD_ICPENDR0) acknowledged and ended, at most 256 GICC_IAR reads, so
 * that no handler attached later is called for it.
 * Preconditions: core 0, secure state, IRQs and FIQs masked (CPSR I, F).
 * Returns IRQ_RC_OK on success; IRQ_RC_BAD_BASE when the GIC base does not match CBAR (then no GIC
 * access is made); IRQ_RC_BAD_LINES when the GIC has a line count other than IRQ_COUNT (a GIC with
 * more lines would leave the higher IDs as the loader set them; then GICD_TYPER is the only GIC
 * access); IRQ_RC_ACTIVE when an interrupt is active (GICD_ISACTIVERn or the running
 * priority; then no SGI is drained); IRQ_RC_SGI_PENDING when an SGI is still pending after the
 * drain bound.
 * Side effects: GIC distributor and CPU interface state; handler table and unhandled count reset.
 */
int32_t irq_init(void);

/*
 * Attach checks (irq_attach(), irq_fiq_attach()): only software interrupts (SGI, ID 0..15) and
 * shared interrupts (SPI, ID 32..IRQ_COUNT - 1) can be attached. A private peripheral interrupt
 * (PPI, ID 16..31) is refused: an edge-triggered PPI acknowledged by the FIQ dispatch would be
 * lost (only an SGI is raised again); none is used. A NULL handler is refused: the source would
 * stay asserted with nothing to clear it (a level FIQ source keeps the core at the FIQ level). The
 * check comes first, in this order: id, then handler; a refused call accesses no register and
 * changes no record.
 */

/*
 * For an id and handler that pass the attach checks: record handler for id and enable interrupt
 * id in the distributor (level, priority 0xA0, core 0, from irq_init()).
 * Preconditions: irq_init() returned IRQ_RC_OK; handler is a valid function (it runs in IRQ mode
 * from irq_dispatch()); called at start-up, before irq_cpu_enable().
 * Returns IRQ_RC_OK, IRQ_RC_BAD_ID or IRQ_RC_NO_HANDLER (then nothing is done).
 * Side effects: handler table entry and GIC enable bit of id.
 */
int32_t irq_attach(uint32_t id, irq_handler_t handler);

/*
 * For an id and handler that pass the attach checks: record id and handler as the one FIQ source,
 * move interrupt id to group 0 (FIQ) at priority 0x80 and enable it.
 * Preconditions: irq_init() returned IRQ_RC_OK; handler is a valid function (it runs in FIQ mode
 * from irq_fiq_dispatch()); called at start-up, before irq_fiq_enable(), at most once after each
 * irq_init(): no replacement of the FIQ source (an earlier source would stay enabled in group 0).
 * Returns IRQ_RC_OK, IRQ_RC_BAD_ID or IRQ_RC_NO_HANDLER (then nothing is done).
 * Side effects: FIQ source record; GIC group, priority and enable bit of id.
 */
int32_t irq_fiq_attach(uint32_t id, irq_handler_t handler);

/*
 * For id < GIC_SGI_COUNT (16, gic_calc.h) and a handler that is not NULL: record id and handler as
 * the one FIQ software interrupt and move interrupt id to group 0 (FIQ, GICD_IGROUPR0 bit cleared)
 * at priority 0x80, the priority of the FIQ source; no enable write (an SGI is always enabled on
 * the Cortex-A9 MPCore GIC). Checks first, in this order: id (from 16: IRQ_RC_BAD_ID), then the
 * handler (NULL: IRQ_RC_NO_HANDLER); a refused call accesses no register and changes no record.
 * Preconditions: irq_init() returned IRQ_RC_OK; handler is a valid function (it runs in FIQ mode
 * from irq_fiq_dispatch()); called at start-up, before irq_fiq_enable(), at most once after each
 * irq_init() (no replacement: an earlier id would stay in group 0).
 * Returns IRQ_RC_OK, IRQ_RC_BAD_ID or IRQ_RC_NO_HANDLER (then nothing is done).
 * Side effects: FIQ software interrupt record; GIC group and priority of id.
 */
int32_t irq_fiq_sgi_attach(uint32_t id, irq_handler_t handler);

/*
 * For id < GIC_SGI_COUNT: raise software interrupt id on core 0 as a group 0 interrupt (one
 * GICD_SGIR write of gic_calc_sgir_fiq(id), SATT 0: forwarded only while id is in group 0; raises
 * while it is pending are merged). Other ids: nothing is done.
 * Preconditions: irq_init() done; id attached with irq_fiq_sgi_attach(). Callable at any level,
 * also from the FIQ handler of id itself (pending again after its end of interrupt). No wait.
 * Side effects: one GIC register write.
 */
void irq_sgi_raise_fiq(uint32_t id);

/*
 * For id < GIC_SGI_COUNT (16, gic_calc.h): raise software interrupt id on core 0 as a group 1
 * interrupt (one GICD_SGIR write; raises while it is pending are merged). Other ids: nothing is
 * done.
 * Preconditions: irq_init() done; the handler of id attached with irq_attach(). No wait.
 * Side effects: one GIC register write.
 */
void irq_sgi_raise(uint32_t id);

/*
 * Unmask FIQs on this core (clear CPSR F).
 * Preconditions: irq_init() done and the FIQ source attached (or none enabled).
 * Side effects: a pending FIQ is taken (irq_fiq_dispatch()); compiler memory barrier.
 */
void irq_fiq_enable(void);

/*
 * Mask FIQs on this core (set CPSR F). Preconditions: none. Not used by the fatal, exit and idle
 * paths (they use irq_mask_all()); start-up runs with FIQ masked by the CPSR from reset, not by
 * this function.
 * Side effects: no FIQ is taken; compiler memory barrier.
 */
void irq_fiq_disable(void);

/*
 * Unmask IRQs on this core (clear CPSR I).
 * Preconditions: irq_init() done and the handlers of the enabled interrupts attached.
 * Side effects: pending and later interrupts are taken (irq_dispatch()); compiler memory barrier.
 */
void irq_cpu_enable(void);

/*
 * Mask IRQs on this core (set CPSR I). Preconditions: none.
 * Side effects: no IRQ is taken until irq_cpu_enable(); interrupts stay pending in the GIC;
 * compiler memory barrier.
 */
void irq_cpu_disable(void);

/*
 * Mask asynchronous aborts, IRQs and FIQs on this core (set CPSR A, I and F with one instruction,
 * cpsid aif). Used by the fatal stop step (bsp_fatal_stop(), bsp.h), the image exit and the safe
 * idle state (board_idle()), which do not return: no schedule or RX call, and no asynchronous
 * abort (a bus error of a buffered write, e.g. a console write) is taken after it.
 * Preconditions: none. Side effects: as stated; compiler memory barrier.
 */
void irq_mask_all(void);

/*
 * Mask IRQs and FIQs on this core for a short access that must not be interleaved with the same
 * access at another level (set CPSR I and F with one instruction, cpsid if) and return the I and F
 * bits of the CPSR as they were before (the value for irq_mask_restore(); other bits 0).
 * Preconditions: none. Constant time. Side effects: no IRQ or FIQ is taken until
 * irq_mask_restore(); interrupts stay pending in the GIC; compiler memory barrier.
 */
uint32_t irq_mask_save(void);

/*
 * Undo irq_mask_save(): clear CPSR F when it was clear at the irq_mask_save() call that returned
 * saved, then CPSR I when it was clear; a bit that was set stays set.
 * Preconditions: saved is the value of the matching irq_mask_save() call at the same level.
 * Constant time. Side effects: a pending interrupt that is unmasked is taken; compiler memory
 * barrier.
 */
void irq_mask_restore(uint32_t saved);

/*
 * Returns the number of interrupts taken with no handler since the last successful irq_init() (IDs
 * 16 to IRQ_COUNT - 1 are also disabled when seen; SGIs cannot be disabled on this GIC; spurious ID
 * 1023 is not counted), plus the interrupts other than the FIQ source and the FIQ software
 * interrupt taken by irq_fiq_dispatch() (two counts, one written by each dispatch level, added).
 * The FIQ software interrupt is not counted by either dispatch.
 * Preconditions: none. Side effects: none.
 */
uint32_t irq_unhandled_count(void);

/*
 * Acknowledge the pending interrupt (GICC_IAR). The FIQ software interrupt (irq_fiq_sgi_attach(),
 * acknowledged here when it became pending after the IRQ entry; gic_calc_sgi_fiq_action()): signal
 * the end of interrupt with the read value, then raise it again as group 0 (irq_sgi_raise_fiq()),
 * so it is taken as FIQ; no handler, not counted. Any other ID: the actions of
 * gic_calc_irq_action(): a spurious interrupt (ID 1023) ends there (no end of interrupt is
 * signalled). The FIQ source (acknowledged here when it became pending after the IRQ entry) only
 * gets the end of interrupt: it is pending again and taken as FIQ. Otherwise call its handler or,
 * with no handler, count it as unhandled and, for an ID below IRQ_COUNT, write its distributor
 * disable bit (GICD_ICENABLERn): IDs 16 and up are then disabled, an SGI (0..15) stays enabled
 * (SGIs cannot be disabled on the Cortex-A9 GIC, the write has no effect); IDs IRQ_COUNT..1022 are
 * only counted; then signal the end of interrupt (GICC_EOIR).
 * Preconditions: called only from the IRQ entry of startup.S (IRQ mode), after irq_init().
 * Side effects: the handler's effects; unhandled count and GIC enable bit for an unhandled ID
 * below IRQ_COUNT.
 */
void irq_dispatch(void);

/*
 * Acknowledge the pending interrupt (GICC_IAR) at FIQ. The FIQ software interrupt
 * (irq_fiq_sgi_attach(); gic_calc_sgi_fiq_action()): call its handler, then signal the end of
 * interrupt with the read value (source core bits included); not counted. Any other ID: the
 * actions of gic_calc_fiq_action(): a spurious interrupt (ID 1023) ends there.
 * The FIQ source: call its handler, then signal the end of interrupt (GICC_EOIR). Any other ID
 * (the FIQ source withdrawn after the FIQ entry): count it as unhandled, signal the end of
 * interrupt and, for an SGI, raise it again (no IRQ handler runs at FIQ).
 * Preconditions: called only from the FIQ entry of startup.S (FIQ mode), after irq_init().
 * Side effects: the handler's effects; unhandled count; an SGI raised again.
 */
void irq_fiq_dispatch(void);

#endif /* BSP_IRQ_H */
