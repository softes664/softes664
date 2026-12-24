/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Register access of the SABRE Lite BSP: i.MX6Q peripheral base addresses and the 32-bit and 16-bit
 * read and write functions, the only accesses of the C code of the BSP to memory-mapped registers
 * (startup.S, assembly, reaches the L2 cache controller itself). Module regs.
 */
#ifndef BSP_REGS_H
#define BSP_REGS_H

#include <stdint.h>

/* i.MX6Q peripheral base addresses (Reference Manual, memory map). */
#define CCM_BASE        0x020C4000u
#define CCM_ANALOG_BASE 0x020C8000u
#define IOMUXC_BASE     0x020E0000u
#define UART2_BASE      0x021E8000u
#define WDOG1_BASE      0x020BC000u
#define WDOG2_BASE      0x020C0000u   /* TZ watchdog (WCR: wdog_init(), WSR: wdog_tz_kick()) */
#define GPT_BASE        0x02098000u
#define SRC_BASE        0x020D8000u
#define A9_PERIPH_BASE  0x00A00000u   /* Cortex-A9 MPCore private region (SCU, GIC, L2) */

/*
 * Memory-mapped register access. MISRA C:2012 Rule 11.4 (advisory) advises against a conversion
 * between an integer and a pointer to object. A peripheral register lies at a fixed physical
 * address and C has no other way to reach it, so the conversion is made, in these four functions
 * only: every register access of the C code goes through them, with an address constant of the
 * reference manual, volatile, naturally aligned and in the width of the register.
 */
/* Read the 32-bit register at addr (one volatile access). Preconditions: addr is a mapped,
 * 4-byte aligned register address. Side effects: those of the register read, if any. */
/* Implements: LLR-BSP-090 */
static inline uint32_t reg_read(uint32_t addr)
{
    /* cppcheck-suppress misra-c2012-11.4 ; a register lies at a fixed physical address */
    return *(volatile const uint32_t *)addr;
}

/* Write value to the 32-bit register at addr (one volatile access). Preconditions: addr is a
 * mapped, 4-byte aligned register address. Side effects: the register write. */
/* Implements: LLR-BSP-091 */
static inline void reg_write(uint32_t addr, uint32_t value)
{
    /* cppcheck-suppress misra-c2012-11.4 ; a register lies at a fixed physical address */
    *(volatile uint32_t *)addr = value;
}

/* Write value to the 16-bit register at addr (one volatile access). Preconditions: addr is a
 * mapped, 2-byte aligned register address. Side effects: the register write. */
/* Implements: LLR-BSP-092 */
static inline void reg_write16(uint32_t addr, uint16_t value)
{
    /* cppcheck-suppress misra-c2012-11.4 ; a register lies at a fixed physical address */
    *(volatile uint16_t *)addr = value;
}

/* Read the 16-bit register at addr (one volatile access). Preconditions: addr is a mapped,
 * 2-byte aligned register address. Side effects: those of the register read, if any. */
/* Implements: LLR-BSP-093 */
static inline uint16_t reg_read16(uint32_t addr)
{
    /* cppcheck-suppress misra-c2012-11.4 ; a register lies at a fixed physical address */
    return *(volatile const uint16_t *)addr;
}

#endif /* BSP_REGS_H */
