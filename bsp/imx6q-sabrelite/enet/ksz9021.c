/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * KSZ9021RN PHY helpers (pure C, host-testable).
 * KSZ9021RL/RN data sheet DS00003050A, chapter 4: registers 0, 1, 2, 3, 11, 12, 13, 31 and
 * extended registers 260..262. MDIO access only through ksz9021_mdio_read()/_write()
 * (enet_phy.c).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "ksz9021.h"

/* IEEE 802.3 clause 22 registers. */
#define REG_BASIC_CONTROL       0u
#define REG_BASIC_STATUS        1u
#define REG_PHY_ID1             2u
#define REG_PHY_ID2             3u
/* KSZ9021 vendor registers. */
#define REG_EXT_CONTROL         11u
#define REG_EXT_DATA_WRITE      12u
#define REG_EXT_DATA_READ       13u
#define REG_PHY_CONTROL         31u

/* Extended registers: RGMII pad skew. */
#define EXT_SKEW_CLK_CTL        0x104u      /* 260 */
#define EXT_SKEW_RX_DATA        0x105u      /* 261 */
#define EXT_SKEW_TX_DATA        0x106u      /* 262 */

/* Register 11: bit 15 selects an extended register write. */
#define EXT_CONTROL_WRITE       0x8000u

/* Identifier: register 2, register 3 without the revision bits 3..0. */
#define PHY_ID1_KSZ9021         0x0022u
#define PHY_ID2_KSZ9021         0x1610u
#define PHY_ID2_MODEL_MASK      0xFFF0u     /* OUI bits and model number, revision masked */

/* Register 0: power down (bit 11), every other bit 0 (data sheet 3.10.2). */
#define BASIC_CONTROL_POWER_DOWN    0x0800u
/* Register 0: normal operation, every bit 0: power down (bit 11) clear, auto-negotiation (bit 12)
 * off. */
#define BASIC_CONTROL_POWER_UP      0x0000u
/* Register 0: fixed speed in full duplex without auto-negotiation (data sheet 3.4): bit 12 clear,
 * bit 8 full duplex, speed in bits 6 and 13: 0, 0 for 10 Mb/s, 0, 1 for 100 Mb/s. */
#define BASIC_CONTROL_10_FD         0x0100u
#define BASIC_CONTROL_100_FD        0x2100u
/* Register 1: link status (bit 2, latches low). */
#define BASIC_STATUS_LINK       0x0004u
/* Register 31: speed status 1000 (bit 6), 100 (bit 5), 10 (bit 4), full duplex (bit 3); the link
 * counts only with the requested speed bit alone, so bit 6 stays in the mask. */
#define PHYCTL_SPEED_1000       0x0040u
#define PHYCTL_SPEED_100        0x0020u
#define PHYCTL_SPEED_10         0x0010u
#define PHYCTL_SPEED_MASK       (PHYCTL_SPEED_1000 | PHYCTL_SPEED_100 | PHYCTL_SPEED_10)
#define PHYCTL_FULL_DUPLEX      0x0008u

/*
 * MDIO accesses of this module. Any failure of the MAC driver's access is reported as
 * KSZ9021_RC_MDIO_TIMEOUT, so callers see only the codes of ksz9021.h.
 */
/* Implements: LLR-ENET-011 */
static int32_t phy_read(uint32_t reg, uint16_t *value)
{
    return (ksz9021_mdio_read(reg, value) == KSZ9021_RC_OK) ? KSZ9021_RC_OK
                                                             : KSZ9021_RC_MDIO_TIMEOUT;
}

/* Implements: LLR-ENET-011 */
static int32_t phy_write(uint32_t reg, uint16_t value)
{
    return (ksz9021_mdio_write(reg, value) == KSZ9021_RC_OK) ? KSZ9021_RC_OK
                                                              : KSZ9021_RC_MDIO_TIMEOUT;
}

/* Implements: LLR-ENET-026 */
bool ksz9021_speed_valid(uint32_t speed_mbps)
{
    return (speed_mbps == KSZ9021_SPEED_10) || (speed_mbps == KSZ9021_SPEED_100);
}

/* Implements: LLR-ENET-011, LLR-ENET-012 */
int32_t ksz9021_check_id(void)
{
    uint16_t id1 = 0u;
    uint16_t id2 = 0u;
    int32_t rc = phy_read(REG_PHY_ID1, &id1);

    if (rc == KSZ9021_RC_OK) {
        rc = phy_read(REG_PHY_ID2, &id2);
    }
    if (rc == KSZ9021_RC_OK) {
        if ((id1 != PHY_ID1_KSZ9021)
            || ((id2 & PHY_ID2_MODEL_MASK) != PHY_ID2_KSZ9021)) {
            rc = KSZ9021_RC_PHY_ID;
        }
    }
    return rc;
}

/* Implements: LLR-ENET-011, LLR-ENET-013, LLR-ENET-027 */
int32_t ksz9021_ext_write(uint32_t reg, uint16_t value)
{
    int32_t rc = KSZ9021_RC_BAD_ARG;

    if (reg <= KSZ9021_EXT_REG_MAX) {
        rc = phy_write(REG_EXT_CONTROL, (uint16_t)(EXT_CONTROL_WRITE | reg));
        if (rc == KSZ9021_RC_OK) {
            rc = phy_write(REG_EXT_DATA_WRITE, value);
        }
    }
    return rc;
}

/* Implements: LLR-ENET-011, LLR-ENET-013, LLR-ENET-027 */
int32_t ksz9021_ext_read(uint32_t reg, uint16_t *value)
{
    int32_t rc = KSZ9021_RC_BAD_ARG;

    if ((value != NULL) && (reg <= KSZ9021_EXT_REG_MAX)) {
        rc = phy_write(REG_EXT_CONTROL, (uint16_t)reg);
        if (rc == KSZ9021_RC_OK) {
            rc = phy_read(REG_EXT_DATA_READ, value);
        }
    }
    return rc;
}

/* Implements: LLR-ENET-011, LLR-ENET-014, LLR-ENET-027 */
int32_t ksz9021_set_skew(const ksz9021_skew_t *skew)
{
    int32_t rc = KSZ9021_RC_BAD_ARG;

    if (skew != NULL) {
        rc = ksz9021_ext_write(EXT_SKEW_CLK_CTL, skew->clk_ctl);
        if (rc == KSZ9021_RC_OK) {
            rc = ksz9021_ext_write(EXT_SKEW_RX_DATA, skew->rx_data);
        }
        if (rc == KSZ9021_RC_OK) {
            rc = ksz9021_ext_write(EXT_SKEW_TX_DATA, skew->tx_data);
        }
    }
    return rc;
}

/* Implements: LLR-ENET-011, LLR-ENET-076 */
int32_t ksz9021_power_down(void)
{
    return phy_write(REG_BASIC_CONTROL, BASIC_CONTROL_POWER_DOWN);
}

/* Implements: LLR-ENET-011, LLR-ENET-076 */
int32_t ksz9021_power_up(void)
{
    return phy_write(REG_BASIC_CONTROL, BASIC_CONTROL_POWER_UP);
}

/* Registers 4 and 9 are not written: they have no effect without auto-negotiation. The readback
 * sees a register reset of the PHY to its strap values that came after the write (late end of the
 * power down) as a difference. */
/* Implements: LLR-ENET-011, LLR-ENET-015, LLR-ENET-027 */
int32_t ksz9021_set_speed(uint32_t speed_mbps)
{
    int32_t rc = KSZ9021_RC_BAD_ARG;

    if (ksz9021_speed_valid(speed_mbps)) {
        const uint16_t control = (speed_mbps == KSZ9021_SPEED_100) ? BASIC_CONTROL_100_FD
                                                                   : BASIC_CONTROL_10_FD;
        uint16_t readback = 0u;

        rc = phy_write(REG_BASIC_CONTROL, control);
        if (rc == KSZ9021_RC_OK) {
            rc = phy_read(REG_BASIC_CONTROL, &readback);
        }
        if ((rc == KSZ9021_RC_OK) && (readback != control)) {
            rc = KSZ9021_RC_READBACK;
        }
    }
    return rc;
}

/* Register 31 speed status bit of a valid configured speed. */
/* Implements: LLR-ENET-061 */
static uint16_t speed_bit(uint32_t speed_mbps)
{
    uint16_t bit = PHYCTL_SPEED_10;

    if (speed_mbps == KSZ9021_SPEED_100) {
        bit = PHYCTL_SPEED_100;
    }
    return bit;
}

/* Implements: LLR-ENET-011, LLR-ENET-027, LLR-ENET-060, LLR-ENET-061 */
int32_t ksz9021_link(uint32_t speed_mbps, bool *up)
{
    int32_t rc = KSZ9021_RC_BAD_ARG;

    if (up != NULL) {
        *up = false;
        if (ksz9021_speed_valid(speed_mbps)) {
            uint16_t status = 0u;
            uint16_t phyctl = 0u;

            /* First read returns the latched-low value; the second one is current. */
            rc = phy_read(REG_BASIC_STATUS, &status);
            if (rc == KSZ9021_RC_OK) {
                rc = phy_read(REG_BASIC_STATUS, &status);
            }
            if ((rc == KSZ9021_RC_OK) && ((status & BASIC_STATUS_LINK) != 0u)) {
                rc = phy_read(REG_PHY_CONTROL, &phyctl);
                if ((rc == KSZ9021_RC_OK)
                    && ((phyctl & PHYCTL_SPEED_MASK) == speed_bit(speed_mbps))
                    && ((phyctl & PHYCTL_FULL_DUPLEX) != 0u)) {
                    *up = true;
                }
            }
        }
    }
    return rc;
}
