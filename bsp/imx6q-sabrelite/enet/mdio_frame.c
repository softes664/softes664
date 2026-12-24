/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET MDIO management frame and MDC clock values (pure C, host-testable).
 * i.MX6DQ RM Rev. 6, chapter 23: 23.5.6 MMFR (clause 22 frame, table 23-41), 23.5.7 MSCR.
 * No hardware access.
 */
#include <stdint.h>
#include <stddef.h>
#include "mdio_frame.h"

/* MMFR fields (RM 23.5.6). */
#define MMFR_ST_CLAUSE22    ((uint32_t)1u << 30)    /* ST = 01 */
#define MMFR_OP_WRITE       ((uint32_t)1u << 28)    /* OP = 01 */
#define MMFR_OP_READ        ((uint32_t)2u << 28)    /* OP = 10 */
#define MMFR_PA_SHIFT       23u
#define MMFR_RA_SHIFT       18u
#define MMFR_TA             ((uint32_t)2u << 16)    /* TA = 10 */
#define MMFR_DATA_MASK      0xFFFFu

/* MSCR fields (RM 23.5.7). */
#define MSCR_MII_SPEED_SHIFT    1u
#define MSCR_MII_SPEED_MIN      1u      /* 0 turns MDC off */
#define MSCR_HOLDTIME_SHIFT     8u

/*
 * MDC <= 2.5 MHz (IEEE 802.3 clause 22): MDC = IPG / ((MII_SPEED + 1) * 2), so
 * MII_SPEED + 1 >= IPG / MDIO_MDC_STEP_HZ with MDIO_MDC_STEP_HZ = 2 * 2.5 MHz.
 */
#define MDIO_MDC_STEP_HZ        5000000u
/* Hold time >= 10 ns: (HOLDTIME + 1) IPG cycles >= 10 ns, so HOLDTIME + 1 >= IPG / 100 MHz. */
#define MDIO_HOLD_STEP_HZ       100000000u
/* Highest IPG clock with MII_SPEED <= 63 (6-bit field): 64 * MDIO_MDC_STEP_HZ. */
#define MDIO_IPG_MAX_HZ         320000000u

/*
 * Rounded-up quotients by the constant steps: the Cortex-A9 has no divide instruction, so a
 * division by a variable would call a routine of the compiler's runtime library, which no image
 * links; a division by a constant becomes inline code. Smallest n with n * step >= ipg_hz, without
 * overflow.
 */
/* Implements: LLR-ENET-008 */
static uint32_t mdc_steps(uint32_t ipg_hz)
{
    uint32_t n = ipg_hz / MDIO_MDC_STEP_HZ;

    if ((ipg_hz % MDIO_MDC_STEP_HZ) != 0u) {
        n++;
    }
    return n;
}

/* Implements: LLR-ENET-008 */
static uint32_t hold_steps(uint32_t ipg_hz)
{
    uint32_t n = ipg_hz / MDIO_HOLD_STEP_HZ;

    if ((ipg_hz % MDIO_HOLD_STEP_HZ) != 0u) {
        n++;
    }
    return n;
}

/* Clause 22 frame with the given operation; phy, reg and mmfr checked by the caller. */
/* Implements: LLR-ENET-009 */
static uint32_t frame(uint32_t op, uint32_t phy, uint32_t reg, uint16_t data)
{
    return MMFR_ST_CLAUSE22 | op | (phy << MMFR_PA_SHIFT) | (reg << MMFR_RA_SHIFT) | MMFR_TA
           | (uint32_t)data;
}

/* Implements: LLR-ENET-009, LLR-ENET-028 */
int32_t mdio_frame_read(uint32_t phy, uint32_t reg, uint32_t *mmfr)
{
    int32_t rc = MDIO_FRAME_RC_OK;

    if ((mmfr == NULL) || (phy > MDIO_FRAME_ADDR_MAX) || (reg > MDIO_FRAME_ADDR_MAX)) {
        rc = MDIO_FRAME_RC_BAD_ARG;
    } else {
        *mmfr = frame(MMFR_OP_READ, phy, reg, 0u);
    }
    return rc;
}

/* Implements: LLR-ENET-009, LLR-ENET-028 */
int32_t mdio_frame_write(uint32_t phy, uint32_t reg, uint16_t data, uint32_t *mmfr)
{
    int32_t rc = MDIO_FRAME_RC_OK;

    if ((mmfr == NULL) || (phy > MDIO_FRAME_ADDR_MAX) || (reg > MDIO_FRAME_ADDR_MAX)) {
        rc = MDIO_FRAME_RC_BAD_ARG;
    } else {
        *mmfr = frame(MMFR_OP_WRITE, phy, reg, data);
    }
    return rc;
}

/* Implements: LLR-ENET-009 */
uint16_t mdio_frame_data(uint32_t mmfr)
{
    return (uint16_t)(mmfr & MMFR_DATA_MASK);
}

/* Implements: LLR-ENET-008, LLR-ENET-028 */
int32_t mdio_frame_mscr(uint32_t ipg_hz, uint32_t *mscr)
{
    int32_t rc = MDIO_FRAME_RC_OK;

    if ((mscr == NULL) || (ipg_hz == 0u) || (ipg_hz > MDIO_IPG_MAX_HZ)) {
        rc = MDIO_FRAME_RC_BAD_ARG;
    } else {
        /* ipg_hz in 1..320 MHz: MII_SPEED + 1 in 1..64, HOLDTIME + 1 in 1..4 (field max 7). */
        uint32_t mii_speed = mdc_steps(ipg_hz) - 1u;
        uint32_t holdtime = hold_steps(ipg_hz) - 1u;

        if (mii_speed < MSCR_MII_SPEED_MIN) {
            mii_speed = MSCR_MII_SPEED_MIN;
        }
        *mscr = (holdtime << MSCR_HOLDTIME_SHIFT) | (mii_speed << MSCR_MII_SPEED_SHIFT);
    }
    return rc;
}
