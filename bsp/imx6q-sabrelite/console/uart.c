/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Polled UART2 console driver (uart.h): set-up, one byte with a bounded wait, the write without
 * waiting and the wait for the end of transmission (the text forms: console.c); the baud divisor
 * arithmetic is in uart_calc.c.
 * Module uart. Details: uart.h.
 *
 * UART2 console, i.MX 6Dual/6Quad Reference Manual (UART, CCM, IOMUXC
 * chapters). Pin mux and pad settings match U-Boot's on this board
 * (read back from the board).
 *
 * Clock: module clock from the CCM (80 MHz on this board, clock.c makes sure
 * PLL3 runs), RFDIV /2 -> reference clock; UBMR from uart_calc_ubmr(), which refuses a module
 * clock below UART_CALC_MODULE_HZ_MIN (console then left off).
 * Every wait is bounded by time through timer_wait_reg(), which also ends on its iteration bound
 * when the counter does not run. Console on = UCR1 UARTEN and UCR2 TXEN both set; while it is off
 * no UTXD write is made (it would be a transfer error, RM 64.11).
 */
#include <stdbool.h>
#include <stdint.h>
#include "uart.h"
#include "regs.h"
#include "timer.h"
#include "uart_calc.h"

/* CCM */
#define CCM_CCGR5              (CCM_BASE + 0x7Cu)
#define CCM_CCGR5_UART         ((uint32_t)0xFu << 24)            /* CG12 uart, CG13 uart_serial */

/* IOMUXC: EIM_D26 = UART2_TXD, EIM_D27 = UART2_RXD (ALT4) */
#define IOMUXC_MUX_EIM_D26     (IOMUXC_BASE + 0x0BCu)
#define IOMUXC_MUX_EIM_D27     (IOMUXC_BASE + 0x0C0u)
#define IOMUXC_PAD_EIM_D26     (IOMUXC_BASE + 0x3D0u)
#define IOMUXC_PAD_EIM_D27     (IOMUXC_BASE + 0x3D4u)
#define IOMUXC_UART2_RX_SEL    (IOMUXC_BASE + 0x928u)
#define MUX_ALT4               4u
#define PAD_UART               0x1B0B1u   /* 100k pull-up, med speed, 40 ohm, fast slew, hyst */
#define UART2_RX_SEL_EIM_D27   1u

/* UART registers */
#define UART_UTXD   0x40u
#define UART_UCR1   0x80u
#define UART_UCR2   0x84u
#define UART_UCR3   0x88u
#define UART_UCR4   0x8Cu
#define UART_UFCR   0x90u
#define UART_UBIR   0xA4u
#define UART_UBMR   0xA8u
#define UART_USR2   0x98u
#define UART_ONEMS  0xB0u
#define UART_UTS    0xB4u

#define UCR1_UARTEN     ((uint32_t)1u << 0)
#define UCR2_SRST       ((uint32_t)1u << 0)     /* 0 = reset */
#define UCR2_RXEN       ((uint32_t)1u << 1)
#define UCR2_TXEN       ((uint32_t)1u << 2)
#define UCR2_WS         ((uint32_t)1u << 5)     /* 8 data bits */
#define UCR2_IRTS       ((uint32_t)1u << 14)    /* ignore RTS */
#define UCR3_RXDMUXSEL  ((uint32_t)1u << 2)     /* required on i.MX6 */
#define UCR3_RESET      0x0700u                 /* reset value; with RXDMUXSEL: 0x0704 */
#define UCR4_CTSTL_32   ((uint32_t)32u << 10)   /* 0x8000, the reset value */
#define UFCR_RXTL_1     ((uint32_t)1u << 0)
#define UFCR_RFDIV_2    ((uint32_t)4u << 7)
#define UFCR_TXTL_2     ((uint32_t)2u << 10)
#define USR2_TXDC       ((uint32_t)1u << 3)     /* transmit complete */
#define UTS_SOFTRST     ((uint32_t)1u << 0)
#define UTS_TXFULL      ((uint32_t)1u << 4)

#define UART_RFDIV      2u      /* UFCR_RFDIV_2; uart_calc_ubmr() assumes the same divider */
#define UART_UBIR_VAL   15u
#define UART_ONEMS_DIV  1000u   /* reference clock cycles per ms: ref_hz / 1000 */

/* Soft reset: a few module clock cycles (RM 64.10.2); 1000 us is far above it at every accepted
 * module clock. */
#define UART_RESET_TIMEOUT_US   1000u
/* One character at 115200 baud: 10 bits = 86.8 us; 200 us is a margin of 2.3 over the longest wait
 * of a draining TX FIFO for room. */
#define UART_PUTC_TIMEOUT_US    200u
/* 32-character TX FIFO and the shift register at 115200 baud: 33 x 86.8 us = 2.86 ms;
 * margin 2.1. */
#define UART_FLUSH_TIMEOUT_US   6000u
/* Idle time after (re)init so the remote receiver resyncs (> 10 bit times). */
#define UART_IDLE_US    1000u

/* Read a UART2 register. */
/* Implements: LLR-BSP-070, LLR-BSP-075, LLR-BSP-078 */
static uint32_t uart_rd(uint32_t offset)
{
    return reg_read(UART2_BASE + offset);
}

/* Write a UART2 register. */
/* Implements: LLR-BSP-072, LLR-BSP-073, LLR-BSP-075 */
static void uart_wr(uint32_t offset, uint32_t value)
{
    reg_write(UART2_BASE + offset, value);
}

/* Console on: UCR1 UARTEN and UCR2 TXEN both set (uart.h). */
/* Implements: LLR-BSP-075, LLR-BSP-078, LLR-BSP-240 */
static bool console_on(void)
{
    const bool uarten = (uart_rd(UART_UCR1) & UCR1_UARTEN) != 0u;
    const bool txen = (uart_rd(UART_UCR2) & UCR2_TXEN) != 0u;

    return uarten && txen;
}

/* Implements: LLR-BSP-078 */
void uart_flush(void)
{
    if (console_on()) {
        /* time-out not reported: both callers go on (exit wait, UART reset) */
        (void)timer_wait_reg(UART2_BASE + UART_USR2, USR2_TXDC, USR2_TXDC, UART_FLUSH_TIMEOUT_US);
    }
}

/* Implements: LLR-BSP-070, LLR-BSP-071, LLR-BSP-072, LLR-BSP-073, LLR-BSP-074, LLR-BSP-079 */
int32_t uart_init(uint32_t module_hz)
{
    int32_t rc = UART_RC_OK;
    uint32_t ubmr = 0u;
    const uint32_t ref_hz = module_hz / UART_RFDIV;

    /* Let a previous user (loader) finish its output if the UART is on. */
    if ((uart_rd(UART_UCR1) & UCR1_UARTEN) != 0u) {
        uart_flush();
    }

    /* Clock gate on (root clock set up by the boot stage / clock.c). */
    reg_write(CCM_CCGR5, reg_read(CCM_CCGR5) | CCM_CCGR5_UART);

    /* Pins. */
    reg_write(IOMUXC_MUX_EIM_D26, MUX_ALT4);
    reg_write(IOMUXC_MUX_EIM_D27, MUX_ALT4);
    reg_write(IOMUXC_PAD_EIM_D26, PAD_UART);
    reg_write(IOMUXC_PAD_EIM_D27, PAD_UART);
    reg_write(IOMUXC_UART2_RX_SEL, UART2_RX_SEL_EIM_D27);

    /* Disable and soft-reset the UART: the console is off from here until UARTEN below. */
    uart_wr(UART_UCR1, 0u);
    uart_wr(UART_UCR2, 0u);
    if (!uart_calc_ubmr(module_hz, &ubmr)) {
        rc = UART_RC_BAD_CLOCK;
    } else if (timer_wait_reg(UART2_BASE + UART_UTS, UTS_SOFTRST, 0u, UART_RESET_TIMEOUT_US)
               != TIMER_RC_OK) {
        rc = UART_RC_RESET_TIMEOUT;
    } else {
        uart_wr(UART_UCR2, UCR2_SRST | UCR2_RXEN | UCR2_TXEN | UCR2_WS | UCR2_IRTS);
        uart_wr(UART_UCR3, UCR3_RESET | UCR3_RXDMUXSEL);
        uart_wr(UART_UCR4, UCR4_CTSTL_32);
        uart_wr(UART_UFCR, UFCR_TXTL_2 | UFCR_RFDIV_2 | UFCR_RXTL_1);
        uart_wr(UART_UBIR, UART_UBIR_VAL);   /* UBIR before UBMR */
        uart_wr(UART_UBMR, ubmr);
        uart_wr(UART_ONEMS, ref_hz / UART_ONEMS_DIV);
        uart_wr(UART_UCR1, UCR1_UARTEN);

        /* Keep TXD idle for a while. Needs timer_init() first. */
        timer_delay_us(UART_IDLE_US);
    }
    return rc;
}

/* Implements: LLR-BSP-075 */
void uart_putc(char c)
{
    /* Console off: nothing written. Else at most 200 us for room in the TX FIFO; a character that
     * still finds it full is dropped (no console-failed state, uart.h). */
    if (console_on()) {
        /* separate statement: the wait reads registers (MISRA C:2012 rule 13.5) */
        const int32_t room = timer_wait_reg(UART2_BASE + UART_UTS, UTS_TXFULL, 0u,
                                            UART_PUTC_TIMEOUT_US);
        if (room == TIMER_RC_OK) {
            uart_wr(UART_UTXD, (uint32_t)(uint8_t)c);
        }
    }
}

/* Implements: LLR-BSP-240 */
uint32_t uart_write(const uint8_t *p, uint32_t n)
{
    bool room = console_on();
    uint32_t i = 0u;

    while (room && (i < n)) {
        room = (uart_rd(UART_UTS) & UTS_TXFULL) == 0u;
        if (room) {
            uart_wr(UART_UTXD, p[i]);
            i++;
        }
    }
    return i;
}
