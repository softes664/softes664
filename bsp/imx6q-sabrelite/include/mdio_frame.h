/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET MDIO management frame and MDC clock values (pure C, host-testable).
 * i.MX6DQ RM Rev. 6, chapter 23: 23.5.6 MMFR (clause 22 frame), 23.5.7 MSCR.
 * Computes register values only; enet_phy.c writes them and waits for EIR MII.
 */
#ifndef BSP_MDIO_FRAME_H
#define BSP_MDIO_FRAME_H

#include <stdint.h>

/* Highest clause 22 PHY address and register number (5-bit fields). */
#define MDIO_FRAME_ADDR_MAX     31u

/* Status codes. */
#define MDIO_FRAME_RC_OK        ((int32_t)0)
#define MDIO_FRAME_RC_BAD_ARG   ((int32_t)-1)   /* NULL pointer or value out of range */

/*
 * MMFR value of a clause 22 read of register reg of the PHY at address phy:
 * ST = 01, OP = 10, PA = phy, RA = reg, TA = 10, DATA = 0.
 * Returns MDIO_FRAME_RC_OK with *mmfr set, or MDIO_FRAME_RC_BAD_ARG (mmfr NULL, phy or reg > 31;
 * *mmfr unchanged).
 */
int32_t mdio_frame_read(uint32_t phy, uint32_t reg, uint32_t *mmfr);

/*
 * MMFR value of a clause 22 write of data to register reg of the PHY at address phy:
 * ST = 01, OP = 01, PA = phy, RA = reg, TA = 10, DATA = data.
 * Returns MDIO_FRAME_RC_OK with *mmfr set, or MDIO_FRAME_RC_BAD_ARG (mmfr NULL, phy or reg > 31;
 * *mmfr unchanged).
 */
int32_t mdio_frame_write(uint32_t phy, uint32_t reg, uint16_t data, uint32_t *mmfr);

/* Register value read by a completed read frame: the low 16 bits of the MMFR value mmfr. */
uint16_t mdio_frame_data(uint32_t mmfr);

/*
 * MSCR value for the IPG (internal module) clock ipg_hz: MII_SPEED is the smallest value from 1
 * to 63 giving an MDC of at most 2.5 MHz, HOLDTIME the smallest value giving an MDIO hold time of
 * at least 10 ns, DIS_PRE = 0 (preamble sent).
 * Returns MDIO_FRAME_RC_OK with *mscr set, or MDIO_FRAME_RC_BAD_ARG (mscr NULL, ipg_hz 0 or
 * above 320 MHz, where no MII_SPEED fits; *mscr unchanged).
 */
int32_t mdio_frame_mscr(uint32_t ipg_hz, uint32_t *mscr);

#endif /* BSP_MDIO_FRAME_H */
