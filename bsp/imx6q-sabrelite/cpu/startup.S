/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Reset entry and exception vectors, Cortex-A9 core 0.
 *
 * Assumes nothing from the loader. Entered by U-Boot `go` (or by the boot ROM) in any privileged
 * mode:
 *   - mask IRQ/FIQ/async aborts, park secondary cores
 *   - clean+invalidate L1 D-cache, flush and disable L2 if the loader had it on (bounded wait;
 *     on a time-out L2 stays enabled and board_init() stops the start-up), disable MMU and caches,
 *     invalidate I-cache, branch predictor and TLB
 *   - clear .bss, then install the vector table (VBAR): an exception taken through these vectors
 *     finds .bss cleared (the stop step's entry count, bsp_stop.c), never a value of the previous
 *     run; set a stack per mode, then clear the storage of core/ (.core_bss)
 *   - IRQs stay masked until irq_cpu_enable(), FIQs until irq_fiq_enable()
 *   - unmask asynchronous aborts, call main(), pass its result to bsp_exit()
 * MMU and caches are enabled by mmu_init() and l2c_init() after bsp_init() (board_init()).
 */
    .syntax unified
    .arm

    .equ MODE_FIQ, 0x11
    .equ MODE_IRQ, 0x12
    .equ MODE_SVC, 0x13
    .equ MODE_ABT, 0x17
    .equ MODE_UND, 0x1B
    .equ MODE_SYS, 0x1F

    .equ SCTLR_M,  (1 << 0)     /* MMU */
    .equ SCTLR_A,  (1 << 1)     /* alignment check */
    .equ SCTLR_C,  (1 << 2)     /* D-cache */
    .equ SCTLR_Z,  (1 << 11)    /* branch prediction */
    .equ SCTLR_I,  (1 << 12)    /* I-cache */
    .equ SCTLR_V,  (1 << 13)    /* high vectors */
    .equ SCTLR_TE, (1 << 30)    /* Thumb exceptions */

    .equ EXC_UNDEF,  1
    .equ EXC_SVC,    2
    .equ EXC_PABT,   3
    .equ EXC_DABT,   4
    .equ EXC_UNUSED, 5

/* ---------------------------------------------------------------- vectors */
/* Reset entry. */
/* Implements: LLR-BSP-100 */
    .section .text.start, "ax"
    .global _start
    .type   _start, %function
_start:
    b       reset

/* Vector table, installed in VBAR by reset. */
/* Implements: LLR-BSP-105 */
    .balign 32
    .global _vectors
_vectors:
    b       reset
    b       exc_undef
    b       exc_svc
    b       exc_pabt
    b       exc_dabt
    b       exc_unused
    b       exc_irq
    b       exc_fiq

/* ------------------------------------------------------------------ reset */
/* Implements: LLR-BSP-100, LLR-BSP-101, LLR-BSP-102, LLR-BSP-103, LLR-BSP-104, LLR-BSP-105,
 * LLR-BSP-106, LLR-BSP-107, LLR-BSP-108 */
reset:
    cpsid   aif

    /* Park every core except core 0. */
    mrc     p15, 0, r0, c0, c0, 5       /* MPIDR */
    ands    r0, r0, #0x3
    bne     park

    /* Switch to SVC mode (entry mode is not assumed). */
    cps     #MODE_SVC

    /* Clean and invalidate L1 D-cache before turning it off. */
    bl      l1_dcache_clean_inv_all

    /* L2 on (loader)? Clean+invalidate all ways, sync, disable (bounded; left on at a time-out). */
    bl      l2c_flush_disable

    /* MMU, caches, alignment check, branch prediction off; low vectors via VBAR. */
    mrc     p15, 0, r0, c1, c0, 0
    ldr     r1, =(SCTLR_M | SCTLR_A | SCTLR_C | SCTLR_Z | SCTLR_I | SCTLR_V | SCTLR_TE)
    bic     r0, r0, r1
    mcr     p15, 0, r0, c1, c0, 0
    isb

    mov     r0, #0
    mcr     p15, 0, r0, c7, c5, 0       /* ICIALLU: invalidate I-cache */
    mcr     p15, 0, r0, c7, c5, 6       /* BPIALL: invalidate branch predictor */
    mcr     p15, 0, r0, c8, c7, 0       /* TLBIALL */
    dsb
    isb

    /* Clear .bss (bounds are 4-byte aligned by the linker script), before the vectors: an
     * exception after VBAR finds the stop step's entry count 0. */
    ldr     r0, =__bss_start
    ldr     r1, =__bss_end
    mov     r2, #0
1:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b

    ldr     r0, =_vectors
    mcr     p15, 0, r0, c12, c0, 0      /* VBAR */
    isb

    /* One stack per mode; SYS shares the USR stack. */
    cps     #MODE_FIQ
    ldr     sp, =__stack_fiq_top
    cps     #MODE_IRQ
    ldr     sp, =__stack_irq_top
    cps     #MODE_ABT
    ldr     sp, =__stack_abt_top
    cps     #MODE_UND
    ldr     sp, =__stack_und_top
    cps     #MODE_SYS
    ldr     sp, =__stack_sys_top
    cps     #MODE_SVC
    ldr     sp, =__stack_svc_top

    /* Clear the storage of core/ (bounds 4-byte aligned, equal in an image without it). Caches and
     * MMU are off here as for .bss: each store goes to DDR, so the cache invalidates of mmu_init()
     * and l2c_init() lose nothing. */
    ldr     r0, =__core_bss_start
    ldr     r1, =__core_bss_end
    mov     r2, #0
1:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b

    /* Asynchronous aborts unmasked only now: an abort left pending by the loader is taken here and
     * reported with .bss already cleared. IRQ and FIQ stay masked. */
    cpsie   a
    bl      main
    b       bsp_exit                    /* r0 = main() result, no return */
    .size   _start, . - _start

/* Secondary cores wait here for ever. */
/* Implements: LLR-BSP-101 */
park:
    wfe
    b       park

/* ---------------------------------------------------- L1 D-cache by set/way */
/* Clean and invalidate the L1 data cache (Cortex-A9: one data cache level). */
/* Implements: LLR-BSP-102 */
    .type   l1_dcache_clean_inv_all, %function
l1_dcache_clean_inv_all:
    mov     r0, #0
    mcr     p15, 2, r0, c0, c0, 0       /* CSSELR: level 1, data */
    isb
    mrc     p15, 1, r0, c0, c0, 0       /* CCSIDR */
    and     r1, r0, #0x7
    add     r1, r1, #4                  /* r1 = log2(line bytes) */
    ubfx    r2, r0, #3, #10             /* r2 = ways - 1 */
    ubfx    r3, r0, #13, #15            /* r3 = sets - 1 */
    clz     r4, r2                      /* r4 = way field shift */
2:  mov     r5, r3                      /* set loop */
3:  lsl     r6, r2, r4                  /* way << shift */
    orr     r6, r6, r5, lsl r1          /* | set << line shift */
    mcr     p15, 0, r6, c7, c14, 2      /* DCCISW */
    subs    r5, r5, #1
    bge     3b
    subs    r2, r2, #1
    bge     2b
    dsb
    bx      lr
    .size   l1_dcache_clean_inv_all, . - l1_dcache_clean_inv_all

/* ------------------------------------------------ L2 (PL310) flush, disable */
    .equ L2C_BASE,         0x00A02000
    .equ L2C_CTRL,         0x100
    .equ L2C_SYNC,         0x730
    .equ L2C_CLEAN_INV_WAY, 0x7FC
/* Bound of the clean-and-invalidate wait in polls (no timer yet). Worst case clean: 1 MB, every
 * line dirty, at 100 MB/s or more: 10.5 ms. One poll (PL310 register read, test, count, branch)
 * measured on the board: 22.94..23.15 ns with I-cache and MMU on, 144.50..144.55 ns with caches and
 * MMU off. 2000000 polls at the shortest poll last 45.9 ms: margin 4.37 over the worst-case clean,
 * at least 2 required (LLR-BSP-103); with a PL310 that never ends the wait lasts at most about
 * 289 ms (longest poll). */
    .equ L2_FLUSH_POLLS_MAX, 2000000

/* Clean and invalidate all 16 ways and disable the L2 cache when the loader left it on. On a
 * time-out the cache stays enabled with no further PL310 write: a CTRL clear while the L1 data
 * cache may still be on could lose dirty data; the board binding then finds the cache enabled
 * before mmu_init() (l2c_enabled()) and stops the start-up with the console up and the MMU and
 * caches off. */
/* Implements: LLR-BSP-103 */
    .type   l2c_flush_disable, %function
l2c_flush_disable:
    ldr     r0, =L2C_BASE
    ldr     r1, [r0, #L2C_CTRL]
    tst     r1, #1
    bxeq    lr                          /* already off */
    ldr     r1, =0xFFFF                 /* all 16 ways */
    ldr     r2, =L2C_CLEAN_INV_WAY
    str     r1, [r0, r2]
    ldr     r3, =L2_FLUSH_POLLS_MAX     /* polls left */
4:  ldr     r4, [r0, r2]                /* ways still in progress */
    tst     r4, r1
    beq     5f                          /* all ways done */
    subs    r3, r3, #1
    bne     4b
    bx      lr                          /* time-out: L2 left enabled, no further PL310 write */
5:  mov     r1, #0
    ldr     r2, =L2C_SYNC
    str     r1, [r0, r2]
    str     r1, [r0, #L2C_CTRL]
    dsb
    bx      lr
    .size   l2c_flush_disable, . - l2c_flush_disable

/* ------------------------------------------------------ exception handlers */
/* Each handler reports via bsp_exception(id, lr), lr as the processor set it (not adjusted). The
 * entry sets the I bit but not F (and A only on an abort entry), and FIQ and asynchronous aborts
 * are unmasked at run time: mask all three first, so an asynchronous abort cannot replace the
 * report of an undefined instruction or SVC. A schedule FIQ pending at the exception entry, or
 * becoming pending before the masking instruction, can still be taken in that window (vector slot
 * branch); after the masking the schedule level does not run again.
 * Then sp is loaded with the top of the stack of the mode the entry runs in: an overflow of that
 * stack into its guard page (a data abort taken in abort mode with sp in the guard page) would
 * otherwise fault again at the first push of bsp_exception(), endlessly, without stop step or
 * report. Safe because no exception returns: the frames below the old sp are never used again. A
 * later entry (re-entry guard of bsp_exception()) starts on a fresh stack too. The unused vector
 * (offset 0x14, not used on this processor: no Virtualization Extensions) is never taken and its
 * mode is not defined: it takes the SVC stack, the largest. */
    .macro EXC_ENTRY id, top
    cpsid   aif                         /* asynchronous aborts, FIQ, IRQ masked until the reset */
    ldr     sp, =\top                   /* fresh stack of this mode (literal pool: a code page) */
    mov     r0, #\id
    mov     r1, lr
    b       bsp_exception
    .endm

/* Implements: LLR-BSP-109 */
exc_undef:  EXC_ENTRY EXC_UNDEF, __stack_und_top
/* Implements: LLR-BSP-109 */
exc_svc:    EXC_ENTRY EXC_SVC, __stack_svc_top
/* Implements: LLR-BSP-109 */
exc_pabt:   EXC_ENTRY EXC_PABT, __stack_abt_top
/* Implements: LLR-BSP-109 */
exc_dabt:   EXC_ENTRY EXC_DABT, __stack_abt_top
/* Implements: LLR-BSP-109 */
exc_unused: EXC_ENTRY EXC_UNUSED, __stack_svc_top
/* IRQ: handled in IRQ mode on the IRQ stack, no nesting. */
/* Implements: LLR-BSP-110 */
exc_irq:
    sub     lr, lr, #4
    push    {r0-r3, r12, lr}            /* 24 bytes: keeps 8-byte alignment */
    bl      irq_dispatch
    pop     {r0-r3, r12, lr}
    movs    pc, lr                      /* return, CPSR <- SPSR_irq */
/* FIQ (schedule level): handled in FIQ mode on the FIQ stack, no nesting. r8-r12 are banked in
 * FIQ mode; r12 is saved all the same (same frame as the IRQ entry, 8-byte aligned). */
/* Implements: LLR-BSP-111 */
exc_fiq:
    push    {r0-r3, r12, lr}            /* 24 bytes: keeps 8-byte alignment */
    bl      irq_fiq_dispatch
    pop     {r0-r3, r12, lr}
    subs    pc, lr, #4                  /* return, CPSR <- SPSR_fiq */
