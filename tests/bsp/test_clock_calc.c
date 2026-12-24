/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host unit tests: clock tree frequencies from CCM register values. Two builds of this file:
 * test_clock_calc links the real udiv_u32() of lib/; test_clock_calc_refused
 * (-DCLOCK_CALC_TEST_REFUSED) replaces it by the fake below (link-time symbol, not lib/udiv.c), so
 * the refusal branch of clock_div() is executed although every divisor of clock_calc() is a
 * register field + 1. */
#include <stdbool.h>
#include <stdint.h>
#include "unity.h"
#include "clock_calc.h"
#ifdef CLOCK_CALC_TEST_REFUSED
#include "udiv.h"
#endif

/* Values read from the SABRE Lite after U-Boot 2009.08: every PLL running, the supported clock
 * selections, so each derived clock goes through a division. */
static const struct clock_regs board = {
    .pll_arm  = 0x80002042u,
    .pll_sys  = 0x80002001u,
    .pll_usb1 = 0x80003000u,
    .ccsr     = 0x00000100u,
    .cacrr    = 0x00000000u,
    .cbcdr    = 0x00018d00u,
    .cbcmr    = 0x00020324u,
    .cscmr1   = 0x00900000u,
    .cscdr1   = 0x00490b00u,
};

static struct clock_freqs f;

#ifdef CLOCK_CALC_TEST_REFUSED

static uint32_t fake_calls;
static bool fake_writes;        /* the fake writes a non-zero quotient before refusing */

/* Fake of lib/ udiv_u32(): refuses every division (UDIV_RC_DIV_ZERO); writes nothing unless
 * fake_writes (a refusal that leaves a value behind, against the udiv.h contract). */
int32_t udiv_u32(uint32_t n, uint32_t d, uint32_t *q, uint32_t *r)
{
    (void)d;
    fake_calls++;
    if (fake_writes) {
        *q = n | 1u;
        *r = 1u;
    }
    return UDIV_RC_DIV_ZERO;
}

void setUp(void)
{
    fake_calls = 0u;
    fake_writes = false;
    f = (struct clock_freqs){ 0u };
}

void tearDown(void)
{
}

static void assert_divided_clocks_unknown(void)
{
    TEST_ASSERT_EQUAL_UINT32(0u, f.arm);
    TEST_ASSERT_EQUAL_UINT32(0u, f.ahb);
    TEST_ASSERT_EQUAL_UINT32(0u, f.ipg);
    TEST_ASSERT_EQUAL_UINT32(0u, f.per);
    TEST_ASSERT_EQUAL_UINT32(0u, f.uart);
}

/* LLR-BSP-031, LLR-BSP-032, LLR-BSP-033, LLR-BSP-034: a refused division gives 0 (clock unknown);
 * the PLL and periph values need no division and stay as computed. */
static void test_refused_division_gives_zero(void)
{
    clock_calc(&board, &f);
    TEST_ASSERT_EQUAL_UINT32(5u, fake_calls);
    assert_divided_clocks_unknown();
    TEST_ASSERT_EQUAL_UINT32(792000000u, f.pll1);
    TEST_ASSERT_EQUAL_UINT32(528000000u, f.pll2);
    TEST_ASSERT_EQUAL_UINT32(480000000u, f.pll3);
    TEST_ASSERT_EQUAL_UINT32(528000000u, f.periph);
}

/* LLR-BSP-031, LLR-BSP-032, LLR-BSP-033, LLR-BSP-034: 0 also when the refusal left a quotient
 * behind (the status is checked, the output of a refused call is not used). */
static void test_refused_division_ignores_written_quotient(void)
{
    fake_writes = true;
    clock_calc(&board, &f);
    TEST_ASSERT_EQUAL_UINT32(5u, fake_calls);
    assert_divided_clocks_unknown();
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_refused_division_gives_zero);
    RUN_TEST(test_refused_division_ignores_written_quotient);
    return UNITY_END();
}

#else /* CLOCK_CALC_TEST_REFUSED: real udiv_u32() of lib/ */

static struct clock_regs r;

void setUp(void)
{
    r = board;
}

void tearDown(void)
{
}

/* LLR-BSP-030, LLR-BSP-031, LLR-BSP-032, LLR-BSP-033, LLR-BSP-034: board register values. */
static void test_board_values_match_uboot_banner(void)
{
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(792000000u, f.pll1);
    TEST_ASSERT_EQUAL_UINT32(528000000u, f.pll2);
    TEST_ASSERT_EQUAL_UINT32(480000000u, f.pll3);
    TEST_ASSERT_EQUAL_UINT32(792000000u, f.arm);
    TEST_ASSERT_EQUAL_UINT32(132000000u, f.ahb);
    TEST_ASSERT_EQUAL_UINT32(66000000u, f.ipg);
    TEST_ASSERT_EQUAL_UINT32(66000000u, f.per);
    TEST_ASSERT_EQUAL_UINT32(80000000u, f.uart);
}

/* LLR-BSP-031, LLR-BSP-033, LLR-BSP-034: ARM, PERCLK and UART dividers. */
static void test_dividers(void)
{
    r.cacrr = 1u;                               /* ARM_PODF /2 */
    r.cscdr1 = (r.cscdr1 & ~0x3Fu) | 1u;        /* UART_PODF /2 */
    r.cscmr1 = 0x00900000u | 2u;                /* PERCLK_PODF /3 */
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(396000000u, f.arm);
    TEST_ASSERT_EQUAL_UINT32(40000000u, f.uart);
    TEST_ASSERT_EQUAL_UINT32(22000000u, f.per);
}

/* LLR-BSP-033: CSCMR1 bit 6 is reserved on the i.MX6DQ; PERCLK is always derived from IPG, a set
 * bit 6 has no effect. */
static void test_perclk_reserved_bit6_not_read(void)
{
    r.cscmr1 = 0x00900040u | 2u;                /* reserved bit 6 set, PERCLK_PODF /3 */
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(22000000u, f.per);
}

/* PLLs of the tests below: 0 PLL1 (PLL_ARM), 1 PLL2 (PLL_SYS), 2 PLL3 (PLL_USB1). */
#define PLL_COUNT           3u
#define PLL_BYPASS          (1u << 16)
#define PLL_ENABLE          (1u << 13)
#define PLL_POWER           (1u << 12)  /* PLL1, PLL2: 1 = down; PLL3: 1 = powered */
#define PLL_LOCK            (1u << 31)
#define PLL_BYPASS_SRC(s)   ((uint32_t)(s) << 14)

/* Clock tree of the board values with PLL `pll` register set to `value`; returns that PLL's
 * output frequency. */
static uint32_t pll_hz(uint32_t pll, uint32_t value)
{
    uint32_t hz = 0xDEADBEEFu;

    r = board;
    if (pll == 0u) {
        r.pll_arm = value;
    } else if (pll == 1u) {
        r.pll_sys = value;
    } else {
        r.pll_usb1 = value;
    }
    clock_calc(&r, &f);
    if (pll == 0u) {
        hz = f.pll1;
    } else if (pll == 1u) {
        hz = f.pll2;
    } else {
        hz = f.pll3;
    }
    return hz;
}

/* Board register value of PLL `pll`. */
static uint32_t pll_board(uint32_t pll)
{
    uint32_t value;

    if (pll == 0u) {
        value = board.pll_arm;
    } else if (pll == 1u) {
        value = board.pll_sys;
    } else {
        value = board.pll_usb1;
    }
    return value;
}

/* LLR-BSP-030: PLL_USB1 DIV_SELECT is bit 1; the reserved bit 0 is not read. */
static void test_pll3_reserved_bit0_not_read(void)
{
    r.pll_usb1 = board.pll_usb1 | 1u;
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(480000000u, f.pll3);
    TEST_ASSERT_EQUAL_UINT32(80000000u, f.uart);
}

/* LLR-BSP-030: PLL_USB1 DIV_SELECT (bit 1) set gives 528 MHz. */
static void test_pll3_div_select_bit1(void)
{
    r.pll_usb1 = board.pll_usb1 | 2u;
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(528000000u, f.pll3);
}

/* LLR-BSP-030: a bypassed PLL gives the 24 MHz oscillator only with ENABLE set, else 0; for PLL1,
 * PLL2 and PLL3. */
static void test_bypass_needs_enable(void)
{
    uint32_t pll;

    for (pll = 0u; pll < PLL_COUNT; pll++) {
        TEST_ASSERT_EQUAL_UINT32(24000000u, pll_hz(pll, pll_board(pll) | PLL_BYPASS | PLL_ENABLE));
        TEST_ASSERT_EQUAL_UINT32(0u, pll_hz(pll, (pll_board(pll) | PLL_BYPASS) & ~PLL_ENABLE));
    }
}

/* LLR-BSP-030 (BYPASS_CLK_SRC): a bypass source other than the oscillator (1, 2, 3) gives 0 with
 * BYPASS set and with BYPASS clear (the field also selects the PLL reference); for PLL1, PLL2 and
 * PLL3. Source 0 keeps the board values (control). */
static void test_bypass_clk_src_not_osc_gives_zero(void)
{
    uint32_t pll;
    uint32_t src;

    for (pll = 0u; pll < PLL_COUNT; pll++) {
        TEST_ASSERT_NOT_EQUAL(0u, pll_hz(pll, pll_board(pll) | PLL_BYPASS_SRC(0u)));
        for (src = 1u; src <= 3u; src++) {
            TEST_ASSERT_EQUAL_UINT32(0u, pll_hz(pll, pll_board(pll) | PLL_BYPASS_SRC(src)));
            TEST_ASSERT_EQUAL_UINT32(0u, pll_hz(pll, pll_board(pll) | PLL_BYPASS_SRC(src) |
                                                     PLL_BYPASS));
        }
    }
}

/* LLR-BSP-030, LLR-BSP-035: from the board value of each PLL one condition of a running PLL taken
 * away: not powered (bit 12 inverted), ENABLE clear, LOCK clear: the output is 0, and such a
 * PLL3 is not usable. */
static void test_pll_one_condition_missing_gives_zero(void)
{
    static const uint32_t change[] = { PLL_POWER, PLL_ENABLE, PLL_LOCK };
    uint32_t pll;
    uint32_t i;

    for (pll = 0u; pll < PLL_COUNT; pll++) {
        TEST_ASSERT_NOT_EQUAL(0u, pll_hz(pll, pll_board(pll)));     /* control */
        for (i = 0u; i < (uint32_t)(sizeof(change) / sizeof(change[0])); i++) {
            TEST_ASSERT_EQUAL_UINT32(0u, pll_hz(pll, pll_board(pll) ^ change[i]));
        }
    }
    for (i = 0u; i < (uint32_t)(sizeof(change) / sizeof(change[0])); i++) {
        TEST_ASSERT_FALSE(clock_pll3_ok(board.pll_usb1 ^ change[i]));
    }
}

/* LLR-BSP-030, LLR-BSP-032: PLL2 with DIV_SELECT (bit 0) clear gives 480 MHz, and the bus clocks of
 * the board dividers (AHB /4, IPG /2) follow it. */
static void test_pll2_div_select_clear(void)
{
    r.pll_sys = board.pll_sys & ~1u;
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(480000000u, f.pll2);
    TEST_ASSERT_EQUAL_UINT32(480000000u, f.periph);
    TEST_ASSERT_EQUAL_UINT32(120000000u, f.ahb);
    TEST_ASSERT_EQUAL_UINT32(60000000u, f.ipg);
}

/* LLR-BSP-030, LLR-BSP-034, LLR-BSP-035: PLL3 not running gives 0 and is not usable. */
static void test_pll3_off_gives_no_uart_clock(void)
{
    r.pll_usb1 = 0x00001000u;                   /* powered, not enabled, not locked */
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(0u, f.pll3);
    TEST_ASSERT_EQUAL_UINT32(0u, f.uart);
    TEST_ASSERT_FALSE(clock_pll3_ok(r.pll_usb1));
    TEST_ASSERT_TRUE(clock_pll3_ok(board.pll_usb1));
}

/* LLR-BSP-030, LLR-BSP-035: a bypassed PLL gives the oscillator and is not usable. */
static void test_bypassed_pll_runs_from_osc(void)
{
    r.pll_usb1 |= (1u << 16);
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(24000000u, f.pll3);
    TEST_ASSERT_FALSE(clock_pll3_ok(r.pll_usb1));
}

/* LLR-BSP-035: the PLL3 state is a truth value of type bool. The signature is checked at compile
 * time: the pointer initialisation is an incompatible pointer type (error with -Werror) unless
 * clock_pll3_ok() returns bool; the size check alone would also pass for a one-byte integer
 * type. */
static void test_pll3_ok_is_bool(void)
{
    bool (*const pll3_ok)(uint32_t pll_usb1) = &clock_pll3_ok;

    TEST_ASSERT_EQUAL_UINT32((uint32_t)sizeof(bool),
                             (uint32_t)sizeof(clock_pll3_ok(board.pll_usb1)));
    TEST_ASSERT_TRUE(pll3_ok(board.pll_usb1));
}

/* LLR-BSP-032: unsupported periph_clk sources give 0. */
static void test_unsupported_periph_source_is_unknown(void)
{
    r.cbcmr |= (1u << 18);                      /* pre_periph = PLL2 PFD2 */
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(0u, f.periph);
    TEST_ASSERT_EQUAL_UINT32(0u, f.ipg);

    r = board;
    r.cbcdr |= (1u << 25);                      /* periph_clk2 */
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(0u, f.ahb);
}

/* LLR-BSP-031: ARM on the step clock gives 0. */
static void test_arm_on_step_clock_is_unknown(void)
{
    r.ccsr |= (1u << 2);
    clock_calc(&r, &f);
    TEST_ASSERT_EQUAL_UINT32(0u, f.arm);
}

/* Every value of a divider field: the board clock tree with the field set to podf; the quotient
 * of the reference frequency by podf + 1 (host C operator) is the expected result. */
#define ARM_PODF_MAX        7u          /* CACRR bits 2:0 */
#define AHB_PODF_MAX        7u          /* CBCDR bits 12:10 */
#define IPG_PODF_MAX        3u          /* CBCDR bits 9:8 */
#define PERCLK_PODF_MAX     63u         /* CSCMR1 bits 5:0 */
#define UART_PODF_MAX       63u         /* CSCDR1 bits 5:0 */
#define BOARD_PLL1_HZ       792000000u
#define BOARD_PLL2_HZ       528000000u
#define BOARD_AHB_HZ        132000000u
#define BOARD_IPG_HZ        66000000u
#define BOARD_UART_ROOT_HZ  80000000u   /* pll3_80m: PLL3 480 MHz / 6 */

/* LLR-BSP-031: every ARM_PODF value (quotient through udiv_u32()). */
static void test_every_arm_podf(void)
{
    uint32_t podf;

    for (podf = 0u; podf <= ARM_PODF_MAX; podf++) {
        r = board;
        r.cacrr = podf;
        clock_calc(&r, &f);
        TEST_ASSERT_EQUAL_UINT32(BOARD_PLL1_HZ / (podf + 1u), f.arm);
    }
}

/* LLR-BSP-032: every AHB_PODF value (IPG_PODF of the board, /2) and every IPG_PODF value (AHB_PODF
 * of the board, /4). */
static void test_every_ahb_and_ipg_podf(void)
{
    uint32_t podf;
    uint32_t ahb;

    for (podf = 0u; podf <= AHB_PODF_MAX; podf++) {
        r = board;
        r.cbcdr = (board.cbcdr & ~(0x7u << 10)) | (podf << 10);
        clock_calc(&r, &f);
        ahb = BOARD_PLL2_HZ / (podf + 1u);
        TEST_ASSERT_EQUAL_UINT32(ahb, f.ahb);
        TEST_ASSERT_EQUAL_UINT32(ahb / 2u, f.ipg);
    }
    for (podf = 0u; podf <= IPG_PODF_MAX; podf++) {
        r = board;
        r.cbcdr = (board.cbcdr & ~(0x3u << 8)) | (podf << 8);
        clock_calc(&r, &f);
        TEST_ASSERT_EQUAL_UINT32(BOARD_AHB_HZ, f.ahb);
        TEST_ASSERT_EQUAL_UINT32(BOARD_AHB_HZ / (podf + 1u), f.ipg);
    }
}

/* LLR-BSP-033: every PERCLK_PODF value. */
static void test_every_perclk_podf(void)
{
    uint32_t podf;

    for (podf = 0u; podf <= PERCLK_PODF_MAX; podf++) {
        r = board;
        r.cscmr1 = (board.cscmr1 & ~0x3Fu) | podf;
        clock_calc(&r, &f);
        TEST_ASSERT_EQUAL_UINT32(BOARD_IPG_HZ / (podf + 1u), f.per);
    }
}

/* LLR-BSP-034: every UART_CLK_PODF value, with PLL3 at 480 MHz and at 528 MHz (DIV_SELECT set). */
static void test_every_uart_podf(void)
{
    uint32_t podf;

    for (podf = 0u; podf <= UART_PODF_MAX; podf++) {
        r = board;
        r.cscdr1 = (board.cscdr1 & ~0x3Fu) | podf;
        clock_calc(&r, &f);
        TEST_ASSERT_EQUAL_UINT32(BOARD_UART_ROOT_HZ / (podf + 1u), f.uart);
        r.pll_usb1 = board.pll_usb1 | 2u;
        clock_calc(&r, &f);
        TEST_ASSERT_EQUAL_UINT32((528000000u / 6u) / (podf + 1u), f.uart);
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_board_values_match_uboot_banner);
    RUN_TEST(test_dividers);
    RUN_TEST(test_pll_one_condition_missing_gives_zero);
    RUN_TEST(test_pll2_div_select_clear);
    RUN_TEST(test_pll3_off_gives_no_uart_clock);
    RUN_TEST(test_bypassed_pll_runs_from_osc);
    RUN_TEST(test_pll3_ok_is_bool);
    RUN_TEST(test_unsupported_periph_source_is_unknown);
    RUN_TEST(test_arm_on_step_clock_is_unknown);
    RUN_TEST(test_perclk_reserved_bit6_not_read);
    RUN_TEST(test_pll3_reserved_bit0_not_read);
    RUN_TEST(test_pll3_div_select_bit1);
    RUN_TEST(test_bypass_needs_enable);
    RUN_TEST(test_bypass_clk_src_not_osc_gives_zero);
    RUN_TEST(test_every_arm_podf);
    RUN_TEST(test_every_ahb_and_ipg_podf);
    RUN_TEST(test_every_perclk_podf);
    RUN_TEST(test_every_uart_podf);
    return UNITY_END();
}

#endif /* CLOCK_CALC_TEST_REFUSED */
