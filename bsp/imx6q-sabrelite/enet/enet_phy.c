/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET driver, module enet, PHY board wiring of the SABRE Lite (enet_priv.h): clock gate, pin
 * multiplexing, PHY straps and reset GPIO, MDIO transport for ksz9021.c and the MDC set-up.
 * i.MX6DQ RM Rev. 6 ch. 18, 23.5, 28, 36; KSZ9021RN data sheet. The board values (pads, straps, PHY
 * address, reset GPIO) are those of the board's own U-Boot, read back from the registers.
 */
#include <stdint.h>
#include <stddef.h>
#include "enet.h"
#include "enet_priv.h"
#include "clock.h"
#include "ksz9021.h"
#include "mdio_frame.h"
#include "regs.h"
#include "timer.h"

/* ENET event bits of the MDIO transport (RM 23.5.1). */
#define EIR_MII             ((uint32_t)1u << 23)    /* MII management frame done (W1C) */
#define EIR_ALL             0xFFFFFFFFu

/* Clock gate (RM 18.6.25): CCGR1 CG5 enet_clk_enable. */
#define CCM_CCGR1           (CCM_BASE + 0x06Cu)
#define CCGR1_ENET          0x00000C00u

/* IOMUXC (RM 36.4): GPR1 ENET_CLK_SEL (bit 21) = 0, TX reference clock from the pad (PHY). */
#define IOMUXC_GPR1         (IOMUXC_BASE + 0x004u)
#define GPR1_ENET_CLK_SEL   ((uint32_t)1u << 21)
#define MUX_ALT1            0x1u
#define MUX_ALT5_GPIO       0x5u
#define PAD_RGMII_VAL       0x0001B030u     /* HYS, 100k pull-up, PKE, DSE 37 ohm; bit 17 = 0 */
#define PAD_MDIO_CLK_VAL    0x0001B0B0u     /* MDIO, MDC, REF_CLK: reset value */
#define GRP_DDR_TYPE_RGMII_VAL 0x00080000u  /* DDR_SEL 10 (reset value, readback) */
#define GRP_RGMII_TERM_VAL  0x00000000u     /* on-die termination off */
#define SELECT_INPUT_ALT1   0x0u            /* daisy chain: the ALT1 pads */

/* IOMUXC pad mux registers IOMUXC_SW_MUX_CTL_PAD_<pad> (RM 36.4.18..29, 36.4.112, 113, 121). */
#define MUX_RGMII_TXC       (IOMUXC_BASE + 0x058u)
#define MUX_RGMII_TD0       (IOMUXC_BASE + 0x05Cu)
#define MUX_RGMII_TD1       (IOMUXC_BASE + 0x060u)
#define MUX_RGMII_TD2       (IOMUXC_BASE + 0x064u)
#define MUX_RGMII_TD3       (IOMUXC_BASE + 0x068u)
#define MUX_RGMII_RX_CTL    (IOMUXC_BASE + 0x06Cu)
#define MUX_RGMII_RD0       (IOMUXC_BASE + 0x070u)
#define MUX_RGMII_TX_CTL    (IOMUXC_BASE + 0x074u)
#define MUX_RGMII_RD1       (IOMUXC_BASE + 0x078u)
#define MUX_RGMII_RD2       (IOMUXC_BASE + 0x07Cu)
#define MUX_RGMII_RD3       (IOMUXC_BASE + 0x080u)
#define MUX_RGMII_RXC       (IOMUXC_BASE + 0x084u)
#define MUX_ENET_MDIO       (IOMUXC_BASE + 0x1D0u)
#define MUX_ENET_REF_CLK    (IOMUXC_BASE + 0x1D4u)
#define MUX_ENET_MDC        (IOMUXC_BASE + 0x1F4u)

/* IOMUXC pad control registers IOMUXC_SW_PAD_CTL_PAD_<pad> (RM 36.4.215..226, 309, 310, 318). */
#define PAD_RGMII_TXC       (IOMUXC_BASE + 0x36Cu)
#define PAD_RGMII_TD0       (IOMUXC_BASE + 0x370u)
#define PAD_RGMII_TD1       (IOMUXC_BASE + 0x374u)
#define PAD_RGMII_TD2       (IOMUXC_BASE + 0x378u)
#define PAD_RGMII_TD3       (IOMUXC_BASE + 0x37Cu)
#define PAD_RGMII_RX_CTL    (IOMUXC_BASE + 0x380u)
#define PAD_RGMII_RD0       (IOMUXC_BASE + 0x384u)
#define PAD_RGMII_TX_CTL    (IOMUXC_BASE + 0x388u)
#define PAD_RGMII_RD1       (IOMUXC_BASE + 0x38Cu)
#define PAD_RGMII_RD2       (IOMUXC_BASE + 0x390u)
#define PAD_RGMII_RD3       (IOMUXC_BASE + 0x394u)
#define PAD_RGMII_RXC       (IOMUXC_BASE + 0x398u)
#define PAD_ENET_MDIO       (IOMUXC_BASE + 0x4E4u)
#define PAD_ENET_REF_CLK    (IOMUXC_BASE + 0x4E8u)
#define PAD_ENET_MDC        (IOMUXC_BASE + 0x508u)

/* IOMUXC pad group registers IOMUXC_SW_PAD_CTL_GRP_<group> (RM 36.4.480, 36.4.487). */
#define GRP_DDR_TYPE_RGMII  (IOMUXC_BASE + 0x790u)
#define GRP_RGMII_TERM      (IOMUXC_BASE + 0x7ACu)

/* IOMUXC daisy chain registers IOMUXC_ENET_MAC0_<input>_SELECT_INPUT (RM 36.4.523..529). */
#define SEL_MAC0_MDIO       (IOMUXC_BASE + 0x840u)
#define SEL_MAC0_RX_CLK     (IOMUXC_BASE + 0x844u)
#define SEL_MAC0_RX_DATA0   (IOMUXC_BASE + 0x848u)
#define SEL_MAC0_RX_DATA1   (IOMUXC_BASE + 0x84Cu)
#define SEL_MAC0_RX_DATA2   (IOMUXC_BASE + 0x850u)
#define SEL_MAC0_RX_DATA3   (IOMUXC_BASE + 0x854u)
#define SEL_MAC0_RX_EN      (IOMUXC_BASE + 0x858u)

/* PHY reset: pad EIM_DATA23 (ALT5) = GPIO3_IO23, active low (schematic sheets 6, 13). */
#define MUX_EIM_DATA23      (IOMUXC_BASE + 0x0ACu)
#define PAD_EIM_DATA23      (IOMUXC_BASE + 0x3C0u)
#define PAD_EIM_DATA23_VAL  0x00000048u
#define GPIO3_BASE          0x020A4000u
#define GPIO6_BASE          0x020B0000u
#define GPIO_DR             0x00u
#define GPIO_GDIR           0x04u
#define PHY_RESET_BIT       ((uint32_t)1u << 23)

/* PHY strap pads in GPIO mode (ALT5): RGMII_RX_CTL = GPIO6_IO24 (CLK125_EN), RD0..RD3 =
 * GPIO6_IO25, 27, 28, 29 (MODE0..3), RXC = GPIO6_IO30 (PHYAD2); RM ch. 4 pin mux table. */
#define GPIO6_RGMII_RX_CTL  ((uint32_t)1u << 24)
#define GPIO6_RGMII_RD0     ((uint32_t)1u << 25)
#define GPIO6_RGMII_RD1     ((uint32_t)1u << 27)
#define GPIO6_RGMII_RD2     ((uint32_t)1u << 28)
#define GPIO6_RGMII_RD3     ((uint32_t)1u << 29)
#define GPIO6_RGMII_RXC     ((uint32_t)1u << 30)

/* KSZ9021 timing (data sheet: reset timing, strapping): reset low >= 10 ms, straps kept
 * >= 100 us after the release, first MDIO access >= 100 us after the release. */
#define PHY_RESET_LOW_US    10000u
#define PHY_STRAP_HOLD_US   100u
/* Board PHY: MDIO address 6 (strap status register 257 readback). */
#define ENET_PHY_ADDR       6u

typedef struct {
    uint32_t addr;
    uint32_t value;
} pin_cfg_t;

/* Strap pad: mux register of an RGMII pad and its GPIO6 bit while it drives a strap level. */
typedef struct {
    uint32_t mux;
    uint32_t gpio_bit;
} strap_pin_t;

/* One MDIO frame: start with EIR MII cleared, wait for EIR MII (bounded). */
/* Implements: LLR-ENET-010 */
static int32_t mdio_xfer(uint32_t mmfr, uint16_t *data)
{
    int32_t rc = ENET_RC_MDIO_TIMEOUT;

    reg_write(ENET_EIR, EIR_MII);
    reg_write(ENET_MMFR, mmfr);
    if (timer_wait_reg(ENET_EIR, EIR_MII, EIR_MII, ENET_MDIO_TIMEOUT_US) == TIMER_RC_OK) {
        reg_write(ENET_EIR, EIR_MII);
        if (data != NULL) {
            *data = mdio_frame_data(reg_read(ENET_MMFR));
        }
        rc = ENET_RC_OK;
    }
    return rc;
}

/* MDIO read of the board PHY for ksz9021.c (bound at link time). */
/* Implements: LLR-ENET-010, LLR-ENET-024 */
int32_t ksz9021_mdio_read(uint32_t reg, uint16_t *value)
{
    int32_t rc = KSZ9021_RC_BAD_ARG;
    uint32_t mmfr = 0u;

    if ((value != NULL) && (mdio_frame_read(ENET_PHY_ADDR, reg, &mmfr) == MDIO_FRAME_RC_OK)) {
        rc = (mdio_xfer(mmfr, value) == ENET_RC_OK) ? KSZ9021_RC_OK : KSZ9021_RC_MDIO_TIMEOUT;
    }
    return rc;
}

/* MDIO write of the board PHY for ksz9021.c (bound at link time). */
/* Implements: LLR-ENET-010, LLR-ENET-024 */
int32_t ksz9021_mdio_write(uint32_t reg, uint16_t value)
{
    int32_t rc = KSZ9021_RC_BAD_ARG;
    uint32_t mmfr = 0u;

    if (mdio_frame_write(ENET_PHY_ADDR, reg, value, &mmfr) == MDIO_FRAME_RC_OK) {
        rc = (mdio_xfer(mmfr, NULL) == ENET_RC_OK) ? KSZ9021_RC_OK : KSZ9021_RC_MDIO_TIMEOUT;
    }
    return rc;
}

/* Implements: LLR-ENET-001 */
void enet_phy_clock_gate(void)
{
    reg_write(CCM_CCGR1, reg_read(CCM_CCGR1) | CCGR1_ENET);
}

/* Driver pin table (RM 36.4), checked against the registers read back after U-Boot. */
/* Implements: LLR-ENET-002, LLR-ENET-003 */
void enet_phy_pin_mux(void)
{
    static const pin_cfg_t pins[] = {
        { MUX_RGMII_TXC, MUX_ALT1 },        { MUX_RGMII_TD0, MUX_ALT1 },
        { MUX_RGMII_TD1, MUX_ALT1 },        { MUX_RGMII_TD2, MUX_ALT1 },
        { MUX_RGMII_TD3, MUX_ALT1 },        { MUX_RGMII_RX_CTL, MUX_ALT1 },
        { MUX_RGMII_RD0, MUX_ALT1 },        { MUX_RGMII_TX_CTL, MUX_ALT1 },
        { MUX_RGMII_RD1, MUX_ALT1 },        { MUX_RGMII_RD2, MUX_ALT1 },
        { MUX_RGMII_RD3, MUX_ALT1 },        { MUX_RGMII_RXC, MUX_ALT1 },
        { MUX_ENET_MDIO, MUX_ALT1 },        { MUX_ENET_REF_CLK, MUX_ALT1 },
        { MUX_ENET_MDC, MUX_ALT1 },
        /* RGMII pads: bit 17 = 0 (ERR004307) */
        { PAD_RGMII_TXC, PAD_RGMII_VAL },   { PAD_RGMII_TD0, PAD_RGMII_VAL },
        { PAD_RGMII_TD1, PAD_RGMII_VAL },   { PAD_RGMII_TD2, PAD_RGMII_VAL },
        { PAD_RGMII_TD3, PAD_RGMII_VAL },   { PAD_RGMII_RX_CTL, PAD_RGMII_VAL },
        { PAD_RGMII_RD0, PAD_RGMII_VAL },   { PAD_RGMII_TX_CTL, PAD_RGMII_VAL },
        { PAD_RGMII_RD1, PAD_RGMII_VAL },   { PAD_RGMII_RD2, PAD_RGMII_VAL },
        { PAD_RGMII_RD3, PAD_RGMII_VAL },   { PAD_RGMII_RXC, PAD_RGMII_VAL },
        { PAD_ENET_MDIO, PAD_MDIO_CLK_VAL }, { PAD_ENET_REF_CLK, PAD_MDIO_CLK_VAL },
        { PAD_ENET_MDC, PAD_MDIO_CLK_VAL },
        { GRP_DDR_TYPE_RGMII, GRP_DDR_TYPE_RGMII_VAL },
        { GRP_RGMII_TERM, GRP_RGMII_TERM_VAL },
        { SEL_MAC0_MDIO, SELECT_INPUT_ALT1 },     { SEL_MAC0_RX_CLK, SELECT_INPUT_ALT1 },
        { SEL_MAC0_RX_DATA0, SELECT_INPUT_ALT1 }, { SEL_MAC0_RX_DATA1, SELECT_INPUT_ALT1 },
        { SEL_MAC0_RX_DATA2, SELECT_INPUT_ALT1 }, { SEL_MAC0_RX_DATA3, SELECT_INPUT_ALT1 },
        { SEL_MAC0_RX_EN, SELECT_INPUT_ALT1 },
    };
    const uint32_t count = (uint32_t)(sizeof(pins) / sizeof(pins[0]));
    uint32_t i;

    reg_write(IOMUXC_GPR1, reg_read(IOMUXC_GPR1) & ~GPR1_ENET_CLK_SEL);
    for (i = 0u; i < count; i++) {
        reg_write(pins[i].addr, pins[i].value);
    }
}

/* Strap pads: RX_CTL (CLK125_EN), RD0..RD3 (MODE0..3), RXC (PHYAD2) on GPIO6 ALT5, all high. */
static const strap_pin_t strap_pins[] = {
    { MUX_RGMII_RX_CTL, GPIO6_RGMII_RX_CTL }, { MUX_RGMII_RD0, GPIO6_RGMII_RD0 },
    { MUX_RGMII_RD1, GPIO6_RGMII_RD1 },       { MUX_RGMII_RD2, GPIO6_RGMII_RD2 },
    { MUX_RGMII_RD3, GPIO6_RGMII_RD3 },       { MUX_RGMII_RXC, GPIO6_RGMII_RXC },
};

/* Strap pads to GPIO (levels driven) or back to their RGMII function. */
/* Implements: LLR-ENET-004 */
static void strap_mux(uint32_t mux_value)
{
    const uint32_t count = (uint32_t)(sizeof(strap_pins) / sizeof(strap_pins[0]));
    uint32_t i;

    for (i = 0u; i < count; i++) {
        reg_write(strap_pins[i].mux, mux_value);
    }
}

/* PHY reset line driven low (no wait, no MDIO): first step of enet_phy_reset(), and after a failed
 * init or start, where the PHY then neither links nor negotiates until the next enet_init(), whose
 * PHY reset releases it (the line is an output since enet_phy_reset() of that init). */
/* Implements: LLR-ENET-004, LLR-ENET-020, LLR-ENET-073 */
void enet_phy_hold_reset(void)
{
    reg_write(GPIO3_BASE + GPIO_DR, reg_read(GPIO3_BASE + GPIO_DR) & ~PHY_RESET_BIT);
}

/* Cold PHY reset with the strap levels; the strap hold wait also covers LLR-ENET-005. */
/* Implements: LLR-ENET-004, LLR-ENET-005 */
void enet_phy_reset(void)
{
    const uint32_t count = (uint32_t)(sizeof(strap_pins) / sizeof(strap_pins[0]));
    uint32_t straps = 0u;
    uint32_t i;

    for (i = 0u; i < count; i++) {
        straps |= strap_pins[i].gpio_bit;
    }
    /* Reset low first, then the strap levels on the pads. */
    enet_phy_hold_reset();
    reg_write(GPIO3_BASE + GPIO_GDIR, reg_read(GPIO3_BASE + GPIO_GDIR) | PHY_RESET_BIT);
    reg_write(MUX_EIM_DATA23, MUX_ALT5_GPIO);
    reg_write(PAD_EIM_DATA23, PAD_EIM_DATA23_VAL);
    reg_write(GPIO6_BASE + GPIO_DR, reg_read(GPIO6_BASE + GPIO_DR) | straps);
    reg_write(GPIO6_BASE + GPIO_GDIR, reg_read(GPIO6_BASE + GPIO_GDIR) | straps);
    strap_mux(MUX_ALT5_GPIO);
    timer_delay_us(PHY_RESET_LOW_US);
    reg_write(GPIO3_BASE + GPIO_DR, reg_read(GPIO3_BASE + GPIO_DR) | PHY_RESET_BIT);
    timer_delay_us(PHY_STRAP_HOLD_US);
    strap_mux(MUX_ALT1);
    reg_write(GPIO6_BASE + GPIO_GDIR, reg_read(GPIO6_BASE + GPIO_GDIR) & ~straps);
}

/* Interrupts off, events cleared; MDC from the IPG clock (the MAC reset cleared MSCR). */
/* Implements: LLR-ENET-007, LLR-ENET-023 */
int32_t enet_phy_mdc_setup(void)
{
    int32_t rc = ENET_RC_MDIO_TIMEOUT;     /* no MDC possible: no MDIO access can complete */
    uint32_t mscr = 0u;

    reg_write(ENET_EIMR, 0u);
    reg_write(ENET_EIR, EIR_ALL);
    if (mdio_frame_mscr(clock_get()->ipg, &mscr) == MDIO_FRAME_RC_OK) {
        reg_write(ENET_MSCR, mscr);
        rc = ENET_RC_OK;
    }
    return rc;
}

