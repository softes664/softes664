/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host assembler macros for the inline assembly of BSP files under host test
 * (tests/bsp/test_irq.c): pre-included by the test build (-include tests/bsp/fake/cp15_host.h, with
 * -fno-toplevel-reorder so that the macros precede every function in the assembler input). The
 * ARMv7-A instructions of the file under test are not x86-64 mnemonics, so the host assembler
 * expands them by these macros instead:
 * - "mrc ..." (irq.c: CBAR read) loads fake_cbar (a variable of the test) into the destination
 *   register; every operand but the destination is ignored;
 * - "mrs rd, cpsr" loads fake_cpsr (a variable of the test) into rd;
 * - "cpsid <flags>" sets and "cpsie <flags>" clears the bits of fake_cpsr named by the flags
 *   i, f, if or aif (a 0x100, i 0x80, f 0x40), as the CPSR mask changes do on the target.
 * Host test code, not airborne; Linux x86-64 host. The file under test is unchanged.
 */
#ifndef FAKE_CP15_HOST_H
#define FAKE_CP15_HOST_H

#include <stdint.h>

/* Value of the CBAR read (mrc p15, 4, rd, c15, c0, 0); defined by the test. */
extern uint32_t fake_cbar;
/* Model of the CPSR A, I and F bits (mrs, cpsid, cpsie); defined by the test. */
extern uint32_t fake_cpsr;

__asm__(".macro mrc cp, op1, rd, crn, crm, op2\n"
        "movl fake_cbar(%rip), \\rd\n"
        ".endm\n"
        ".macro mrs rd, reg\n"
        "movl fake_cpsr(%rip), \\rd\n"
        ".endm\n"
        ".macro cpsie flags\n"
        ".ifc \\flags, i\n andl $0xFFFFFF7F, fake_cpsr(%rip)\n .endif\n"
        ".ifc \\flags, f\n andl $0xFFFFFFBF, fake_cpsr(%rip)\n .endif\n"
        ".ifc \\flags, if\n andl $0xFFFFFF3F, fake_cpsr(%rip)\n .endif\n"
        ".ifc \\flags, aif\n andl $0xFFFFFE3F, fake_cpsr(%rip)\n .endif\n"
        ".endm\n"
        ".macro cpsid flags\n"
        ".ifc \\flags, i\n orl $0x80, fake_cpsr(%rip)\n .endif\n"
        ".ifc \\flags, f\n orl $0x40, fake_cpsr(%rip)\n .endif\n"
        ".ifc \\flags, if\n orl $0xC0, fake_cpsr(%rip)\n .endif\n"
        ".ifc \\flags, aif\n orl $0x1C0, fake_cpsr(%rip)\n .endif\n"
        ".endm\n");

#endif /* FAKE_CP15_HOST_H */
