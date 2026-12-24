/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * KSZ9021RN PHY helpers (pure C, host-testable): identifier check, extended registers, RGMII pad
 * skew, power down and up, fixed speed, link state. KSZ9021RL/RN data sheet DS00003050A,
 * chapter 4 (registers), 3.4 (speed without auto-negotiation), 3.10.2 (software power down).
 *
 * MDIO access goes through ksz9021_mdio_read() / ksz9021_mdio_write(), declared here and defined
 * by the MAC driver (enet_phy.c) for the board's PHY address; the host test links a fake. Static
 * binding at link time, no function pointers.
 * Not reentrant: one caller context (enet.c on core 0).
 */
#ifndef BSP_KSZ9021_H
#define BSP_KSZ9021_H

#include <stdbool.h>
#include <stdint.h>

/* Status codes. */
#define KSZ9021_RC_OK           ((int32_t)0)
#define KSZ9021_RC_BAD_ARG      ((int32_t)-1)   /* NULL pointer or value out of range */
#define KSZ9021_RC_PHY_ID       ((int32_t)-2)   /* identifier is not a KSZ9021 */
#define KSZ9021_RC_MDIO_TIMEOUT ((int32_t)-3)   /* MDIO access failed (from the MDIO functions) */
#define KSZ9021_RC_READBACK     ((int32_t)-4)   /* register read back differs from written value */

/* Link speeds in Mb/s, always full duplex. 1000 Mb/s is not supported by the SABRE Lite BSP (not a
 * valid speed). */
#define KSZ9021_SPEED_10        10u
#define KSZ9021_SPEED_100       100u

/* Highest extended register number (register 11 page bit 8 and address bits 7..0). */
#define KSZ9021_EXT_REG_MAX     0x1FFu

/* RGMII pad skew values of the board (extended registers 260, 261, 262). */
typedef struct {
    uint16_t clk_ctl;       /* 260 (0x104): clock and control pad skew */
    uint16_t rx_data;       /* 261 (0x105): RX data pad skew */
    uint16_t tx_data;       /* 262 (0x106): TX data pad skew */
} ksz9021_skew_t;

/*
 * MDIO access to PHY register reg (0..31), defined by the MAC driver.
 * Returns KSZ9021_RC_OK (*value set for a read), KSZ9021_RC_MDIO_TIMEOUT, or KSZ9021_RC_BAD_ARG
 * (value NULL or reg > 31, no access). The helpers below report every code other than
 * KSZ9021_RC_OK as KSZ9021_RC_MDIO_TIMEOUT (LLR-ENET-011).
 */
int32_t ksz9021_mdio_read(uint32_t reg, uint16_t *value);
int32_t ksz9021_mdio_write(uint32_t reg, uint16_t value);

/* True when speed_mbps is KSZ9021_SPEED_10 or KSZ9021_SPEED_100, false for any other value (also
 * 1000). No MDIO access. */
bool ksz9021_speed_valid(uint32_t speed_mbps);

/*
 * Read registers 2 and 3 and check the identifier (0x0022, 0x1610 with revision bits 3..0 masked).
 * Returns KSZ9021_RC_OK, KSZ9021_RC_PHY_ID, or the code of the first failing MDIO access.
 */
int32_t ksz9021_check_id(void);

/*
 * Write value to extended register reg (0..KSZ9021_EXT_REG_MAX): register 11, then register 12.
 * Returns KSZ9021_RC_OK, KSZ9021_RC_BAD_ARG (reg out of range, no MDIO access), or the code of
 * the first failing MDIO access.
 */
int32_t ksz9021_ext_write(uint32_t reg, uint16_t value);

/*
 * Read extended register reg (0..KSZ9021_EXT_REG_MAX) into *value: register 11, then register 13.
 * Returns KSZ9021_RC_OK, KSZ9021_RC_BAD_ARG (value NULL or reg out of range, no MDIO access), or
 * the code of the first failing MDIO access.
 */
int32_t ksz9021_ext_read(uint32_t reg, uint16_t *value);

/*
 * Write the RGMII pad skew registers 260, 261 and 262 with *skew, in this order.
 * Returns KSZ9021_RC_OK, KSZ9021_RC_BAD_ARG (skew NULL, no MDIO access), or the code of the first
 * failing MDIO access.
 */
int32_t ksz9021_set_skew(const ksz9021_skew_t *skew);

/*
 * Power the PHY down: register 0 written with bit 11 (power down) set and all other bits 0. In
 * power down only the MDIO management interface is active (no link).
 * Returns KSZ9021_RC_OK or KSZ9021_RC_MDIO_TIMEOUT.
 */
int32_t ksz9021_power_down(void);

/*
 * End the power down: register 0 written with every bit 0 (bit 11, power down, clear; bit 12,
 * auto-negotiation, off: no mode offered to the link partner). The PHY then resets register 0 to
 * its strap value after a delay the caller waits for before ksz9021_set_speed() (enet.c
 * PHY_POWER_UP_US).
 * Returns KSZ9021_RC_OK or KSZ9021_RC_MDIO_TIMEOUT.
 */
int32_t ksz9021_power_up(void);

/*
 * Set the fixed speed speed_mbps in full duplex without auto-negotiation: register 0 written with
 * 0x0100 (10 Mb/s) or 0x2100 (100 Mb/s) in one write, then read back. The setting stays after a
 * link loss: the PHY finds the link again without a further write.
 * Returns KSZ9021_RC_OK, KSZ9021_RC_BAD_ARG (speed not valid, no MDIO access), KSZ9021_RC_READBACK
 * (register 0 read back differs from the value written, e.g. reset by the PHY to its strap value
 * after the write), or the code of the first failing MDIO access.
 */
int32_t ksz9021_set_speed(uint32_t speed_mbps);

/*
 * Link state for the configured speed speed_mbps: register 1 is read twice (link status latches
 * low), the second read counts; when it shows the link up, register 31 is read. *up is true only
 * when the link is up at the configured speed (and no other speed) in full duplex.
 * Returns KSZ9021_RC_OK, KSZ9021_RC_BAD_ARG (up NULL or speed not valid; no MDIO access), or the
 * code of the first failing MDIO access; *up is false on every error (when up is not NULL).
 */
int32_t ksz9021_link(uint32_t speed_mbps, bool *up);

#endif /* BSP_KSZ9021_H */
