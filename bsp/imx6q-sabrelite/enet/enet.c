/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET transmit driver (see enet.h), module enet, MAC part: bring-up and stop (init, start, stop,
 * link, MAC reset and configuration, ring set-up). PHY board wiring: enet_phy.c; submit path:
 * enet_tx_queue.c; start path: enet_tx_start.c; shared state and registers: enet_priv.h.
 * i.MX6DQ RM Rev. 6: ch. 18 (CCM_CCGR1), 23 (ENET: 23.5 registers, 23.6.14.2 enhanced TxBD),
 * 28 (GPIO), 36 (IOMUXC); KSZ9021RL/RN data sheet DS00003050A (reset timing, strapping);
 * errata IMX6DQCE Rev. 7: ERR004307 (pad input mode), ERR006358 (lost TDAR write).
 * Ring bookkeeping: enet_ring.c; MDIO frames: mdio_frame.c; PHY register sequences: ksz9021.c;
 * DMA memory: enet_dma.c.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "enet.h"
#include "enet_priv.h"
#include "enet_dma.h"
#include "enet_ring.h"
#include "barrier.h"
#include "ksz9021.h"
#include "l2c.h"
#include "regs.h"
#include "timer.h"

#define ECR_RESERVED        0xF0000000u             /* bits 31..28: always written as 1 */
#define ECR_RESET           ((uint32_t)1u << 0)
#define ECR_ETHEREN         ((uint32_t)1u << 1)
#define ECR_DBSWP           ((uint32_t)1u << 8)     /* little-endian descriptors */
#define ECR_EN1588          ((uint32_t)1u << 4)     /* enhanced descriptors (RM 23.5.5) */
#define RCR_MAX_FL_SHIFT    16u
#define RCR_MAX_FL_BYTES    1518u                   /* frame with FCS, DA to FCS */
#define RCR_RMII_10T        ((uint32_t)1u << 9)
#define RCR_RGMII_EN        ((uint32_t)1u << 6)
#define RCR_MII_MODE        ((uint32_t)1u << 2)
/* RCR of mac_config() (no speed bit); enet_start() adds RMII_10T for 10 Mb/s. */
#define RCR_CONFIG          (((uint32_t)RCR_MAX_FL_BYTES << RCR_MAX_FL_SHIFT) | RCR_RGMII_EN \
                             | RCR_MII_MODE)
#define TCR_FDEN            ((uint32_t)1u << 2)     /* full duplex; ADDINS (bit 8) = 0 */
#define TCR_GTS             ((uint32_t)1u << 0)     /* graceful transmit stop: enet_fatal_stop() */
#define TCR_CONFIG          TCR_FDEN                /* TCR of mac_config() */
/* TFWR (RM 23.5 ENET_TFWR): STRFWD (bit 8) clear and the TFWR field (bits 5..0) 0: transmission
 * starts at 64 bytes in the transmit FIFO (LLR-ENET-016) and the DMA fills the rest meanwhile, so
 * the delay from the start command to the wire does not grow with the frame length. */
#define TFWR_CONFIG         0u

/* Station MAC address 02:00:0a:0a:0a:02 (RM 23.5.11/12: PALR bytes 0..3, PAUR bytes 4, 5). */
#define ENET_PALR_STATION   0x02000A0Au
#define ENET_PAUR_STATION   0x0A028808u             /* bytes 4, 5 and the constant TYPE 0x8808 */

/* Wait after the write that ends the PHY power down, before the speed is set: the KSZ9021 resets
 * register 0 to its strap value some time after that write (no value in the data sheet; measured on
 * the board: writes 10, 40 and 70 us after it were lost, 100 us and later kept), so the speed is
 * written after this wait (10 times the board threshold); a reset after that write and before its
 * readback is seen by it (ksz9021_set_speed(): enet_start() fails); a later one is not detected:
 * the PHY then negotiates its strap modes (every speed), and enet_link() reports the link up only
 * when it runs at the started speed in full duplex. */
#define PHY_POWER_UP_US     1000u

/* Wait of a stop: counter ticks and, as in timer.h (second bound for a counter that does not run),
 * passes of the loop per microsecond. */
#define STOP_TICKS_PER_US   (TIMER_HZ / 1000000u)
#define STOP_PASSES_PER_US  16u

/* enet.h and ksz9021.h speed values must be the same numbers (ksz9021_speed_valid() checks the
 * enet_start() argument, which is passed on to ksz9021_set_speed()). */
#if (ENET_SPEED_10 != KSZ9021_SPEED_10) || (ENET_SPEED_100 != KSZ9021_SPEED_100)
#error "enet.c: ENET_SPEED_* and KSZ9021_SPEED_* differ"
#endif

/* Driver state, shared by the files of the module (enet_priv.h). */
enet_state_t enet_drv;

/* DSB (barrier_dsb(): earlier writes such as frame data and descriptors have left the core), then
 * L2 Cache Sync bounded by ENET_SYNC_TIMEOUT_US: earlier writes visible to the DMA.
 * The PL310 r3p1 store buffer drains only on a Cache Sync (IMX6DQCE ERR005199, ARM 769419) and
 * the order in which its slots drain is not specified, so a write that must reach memory before
 * a later one is followed by its own sync. True when the sync completed. */
/* Implements: LLR-ENET-040, LLR-ENET-041, LLR-ENET-042, LLR-ENET-044, LLR-ENET-056, LLR-ENET-079,
 * LLR-ENET-081 */
bool enet_sync_writes(void)
{
    barrier_dsb();
    return l2c_sync(ENET_SYNC_TIMEOUT_US) == L2C_RC_OK;
}

/* Implements: LLR-ENET-006 */
static int32_t mac_reset(void)
{
    reg_write(ENET_ECR, ECR_RESERVED | ECR_RESET);
    return (timer_wait_reg(ENET_ECR, ECR_RESET, 0u, ENET_RESET_TIMEOUT_US) == TIMER_RC_OK)
           ? ENET_RC_OK : ENET_RC_RESET_TIMEOUT;
}

/* KSZ9021 status code to ENET status code. */
/* Implements: LLR-ENET-025, LLR-ENET-073 */
static int32_t map_phy_rc(int32_t phy_rc)
{
    int32_t rc = ENET_RC_MDIO_TIMEOUT;

    if (phy_rc == KSZ9021_RC_OK) {
        rc = ENET_RC_OK;
    } else if (phy_rc == KSZ9021_RC_PHY_ID) {
        rc = ENET_RC_PHY_ID;
    } else {
        /* KSZ9021_RC_MDIO_TIMEOUT and KSZ9021_RC_READBACK (speed not kept, LLR-ENET-073);
         * KSZ9021_RC_BAD_ARG cannot occur with the driver's arguments */
    }
    return rc;
}

/* PHY step of enet_init(): identifier, pad skew, then power down (no link until enet_start()). */
/* Implements: LLR-ENET-025 */
static int32_t phy_setup(void)
{
    static const ksz9021_skew_t board_skew = {
        ENET_PHY_SKEW_CLK_CTL, ENET_PHY_SKEW_RX_DATA, ENET_PHY_SKEW_TX_DATA
    };
    int32_t rc = map_phy_rc(ksz9021_check_id());

    if (rc == ENET_RC_OK) {
        rc = map_phy_rc(ksz9021_set_skew(&board_skew));
    }
    if (rc == ENET_RC_OK) {
        rc = map_phy_rc(ksz9021_power_down());
    }
    return rc;
}

/* Implements: LLR-ENET-048 */
static int32_t ring_setup(void)
{
    uint32_t bus[ENET_TX_RING_SIZE];
    uint32_t i;
    /* Failure value only: ENET_RING_RC_BAD_ARG cannot occur with the driver's arguments (static
     * ring, ENET_TX_RING_SIZE > 0). */
    int32_t rc = ENET_RC_BAD_ARG;

    for (i = 0u; i < ENET_TX_RING_SIZE; i++) {
        bus[i] = enet_dma_buf_bus(i);
    }
    if (enet_ring_init(&enet_drv.ring, enet_dma_desc(), bus, ENET_TX_RING_SIZE)
        == ENET_RING_RC_OK) {
        enet_drv.ring_valid = true;
        rc = ENET_RC_OK;
    }
    return rc;
}

/* MAC configuration without the speed bits; RCR RMII_10T and ECR (speed, MAC enable) are left to
 * enet_start(): the MAC soft reset of enet_init() left ETHEREN clear. */
/* Implements: LLR-ENET-016, LLR-ENET-071 */
static void mac_config(void)
{
    reg_write(ENET_RCR, RCR_CONFIG);
    reg_write(ENET_TCR, TCR_CONFIG);
    reg_write(ENET_TFWR, TFWR_CONFIG);
    reg_write(ENET_PALR, ENET_PALR_STATION);
    reg_write(ENET_PAUR, ENET_PAUR_STATION);
    reg_write(ENET_TDSR, enet_dma_desc_bus());
}

/* Frames given to the MAC without its end mark (R clear and BDU set, RM Table 23-37): those of the
 * ring (submit path) and the last started one (start path); one of the two is always 0. */
/* Implements: LLR-ENET-095 */
static uint32_t frames_unreleased(void)
{
    return enet_ring_unreleased(&enet_drv.ring) + (enet_tx_start_unreleased() ? 1u : 0u);
}

/* Wait until every frame given to the MAC carries the end mark, at most ENET_STOP_FRAME_US for each
 * one without it at the begin (at most ENET_TX_RING_SIZE, so no product wraps). Each pass reads the
 * counter, then the descriptors, also the one that finds the time over. No barrier: an older
 * descriptor value can only end the wait at the bound; enet_stop() counts after its DMB. */
/* Implements: LLR-ENET-095 */
static void wait_frames_released(void)
{
    const uint32_t wait_us = frames_unreleased() * ENET_STOP_FRAME_US;
    const uint32_t passes_max = (wait_us * STOP_PASSES_PER_US) + 1u;
    const uint32_t t0 = timer_ticks();
    uint32_t passes = 0u;
    bool released;
    bool expired;

    do {
        expired = (timer_ticks() - t0) >= (wait_us * STOP_TICKS_PER_US);
        released = (frames_unreleased() == 0u);
        passes++;
    } while (!released && !expired && (passes < passes_max));
}

/* Stop of a MAC to which no frame is added any more (driver not ready): when it is enabled, the
 * frames it was given end first, then ETHEREN is cleared (that cuts a frame being sent, RM 23.5.5).
 * The end of the wait by its bound is not reported: ETHEREN is cleared all the same, so that stop
 * and re-init always complete (rationale of LLR-ENET-022 and LLR-ENET-070). */
/* Implements: LLR-ENET-022, LLR-ENET-070 */
static void mac_stop(void)
{
    if ((reg_read(ENET_ECR) & ECR_ETHEREN) != 0u) {
        wait_frames_released();
    }
    reg_write(ENET_ECR, reg_read(ENET_ECR) & ~ECR_ETHEREN);
}

/* Implements: LLR-ENET-019, LLR-ENET-020, LLR-ENET-022, LLR-ENET-042, LLR-ENET-077, LLR-ENET-082 */
int32_t enet_init(void)
{
    int32_t rc;

    enet_drv.state = ENET_ST_IDLE;
    enet_drv.path = ENET_PATH_OPEN;
    enet_drv.start_pos = 0u;             /* the ring set-up leaves TDSR at descriptor 0 */
    if (enet_drv.ring_valid) {
        mac_stop();                 /* a running MAC ends the frames it was given first */
    }
    enet_drv.last_pos = 0u;
    enet_drv.started = false;            /* after the stop, which waits for that frame */
    enet_drv.ring_valid = false;         /* the MAC reset below ends every use of an earlier ring,
                                          * also of the boot loader's, before the ring set-up */
    enet_drv.tdar_outstanding = false;
    enet_phy_clock_gate();
    enet_phy_pin_mux();
    enet_phy_reset();
    rc = mac_reset();
    if (rc == ENET_RC_OK) {
        rc = enet_phy_mdc_setup();
    }
    if (rc == ENET_RC_OK) {
        rc = phy_setup();
    }
    if (rc == ENET_RC_OK) {
        rc = ring_setup();
    }
    if (rc == ENET_RC_OK) {
        mac_config();
        enet_drv.state = ENET_ST_STARTABLE;  /* not ready: speed and transmission by enet_start() */
    } else {
        enet_phy_hold_reset();               /* no link from a PHY released with its strap modes */
    }
    return rc;
}

/* Start: speed checked first (no hardware access), then the startable state; the power down of
 * enet_init() ended, PHY_POWER_UP_US wait, PHY set to the fixed speed in full duplex without
 * auto-negotiation and read back (bounded MDIO accesses), then RCR with the speed bit, then ECR
 * with the MAC enable (SPEED 0: 10 or 100 Mb/s; EN1588 1: enhanced descriptors, no 1588 clock
 * set-up, no time stamp requested) as the last ENET register write (RM 23.5.5 ECR). A failed PHY
 * access or a speed not kept leaves RCR and ECR unwritten, the PHY held in reset and the driver not
 * startable (enet_init() needed). The link is not waited for. */
/* Implements: LLR-ENET-017, LLR-ENET-021, LLR-ENET-073, LLR-ENET-075, LLR-ENET-077 */
int32_t enet_start(uint32_t speed_mbps)
{
    int32_t rc = ENET_RC_BAD_ARG;

    if (!ksz9021_speed_valid(speed_mbps)) {     /* same values as ENET_SPEED_* (#if above) */
        /* rc: ENET_RC_BAD_ARG, driver state unchanged */
    } else if (enet_drv.state != ENET_ST_STARTABLE) {
        rc = ENET_RC_NOT_READY;
    } else {
        enet_drv.state = ENET_ST_IDLE;   /* not startable again whatever the result below */
        rc = map_phy_rc(ksz9021_power_up());
        if (rc == ENET_RC_OK) {
            timer_delay_us(PHY_POWER_UP_US);    /* register 0 reset by the power-up, see above */
            rc = map_phy_rc(ksz9021_set_speed(speed_mbps));
        }
        if (rc != ENET_RC_OK) {
            enet_phy_hold_reset();       /* no link at the strap modes */
        } else {
            uint32_t rcr = RCR_CONFIG;
            uint32_t ecr = ECR_RESERVED | ECR_DBSWP | ECR_EN1588 | ECR_ETHEREN;

            if (speed_mbps == ENET_SPEED_10) {
                rcr |= RCR_RMII_10T;
            }
            reg_write(ENET_RCR, rcr);
            reg_write(ENET_ECR, ecr);
            enet_drv.speed_mbps = speed_mbps;
            enet_drv.path = ENET_PATH_OPEN;
            enet_drv.state = ENET_ST_READY;
        }
    }
    return rc;
}

/* PHY read at the call, nothing kept (diagnosis only: no transmit call uses the link). */
/* Implements: LLR-ENET-035, LLR-ENET-062, LLR-ENET-063 */
int32_t enet_link(bool *up)
{
    int32_t rc;

    if (up == NULL) {
        rc = ENET_RC_BAD_ARG;
    } else if (enet_drv.state != ENET_ST_READY) {
        rc = ENET_RC_NOT_READY;
    } else {
        bool link = false;

        rc = (ksz9021_link(enet_drv.speed_mbps, &link) == KSZ9021_RC_OK) ? ENET_RC_OK
                                                                    : ENET_RC_MDIO_TIMEOUT;
        *up = (rc == ENET_RC_OK) && link;
    }
    return rc;
}

/* Implements: LLR-ENET-042, LLR-ENET-070, LLR-ENET-087 */
int32_t enet_stop(uint32_t *aborted)
{
    uint32_t released = 0u;

    enet_drv.state = ENET_ST_IDLE;       /* the ring is released: enet_init() needed */
    enet_drv.tdar_outstanding = false;
    if (enet_drv.ring_valid) {
        /* mac_stop() has waited for every frame: one not released now has failed (bound of the
         * wait) or the MAC was already off. Start path (LLR-ENET-087): the last started frame not
         * released (held, or not taken) is the one released (the ring counts stay 0 in that path; a
         * frame is recorded only in the start path, so enet_tx_start_unreleased() is false in the
         * submit path); it is released once: no frame is recorded afterwards, so a second stop
         * reports 0, as the emptied ring of the submit path; submit path: the ring counts */
        bool held;

        mac_stop();
        /* The descriptor reads below (Normal memory) after the register accesses of the stop
         * (Device memory): no order without a barrier, so a frame the MAC completed right before
         * could read as not released and be counted as aborted (both paths). */
        barrier_dmb();
        held = enet_tx_start_unreleased();     /* held or not taken */
        enet_drv.started = false;
        (void)enet_ring_reclaim(&enet_drv.ring);     /* with the end mark: not aborted */
        released = enet_ring_release(&enet_drv.ring) + (held ? 1u : 0u);
    }
    if (aborted != NULL) {
        *aborted = released;
    }
    return (released != 0u) ? ENET_RC_STOP_ABORTED : ENET_RC_OK;
}

/* Graceful transmit stop requested only (RM 23.5.10 TCR GTS, 23.6.9.4.1): the MAC completes the
 * frame on the wire and starts no further one. No GRA wait and no ETHEREN clear (that would cut
 * the frame on the wire, RM 23.5.5); enet_drv is only read, so a preempted driver call is not
 * disturbed (the caller never returns to it). The DSB completes the TCR write before the return. */
/* Implements: LLR-ENET-074 */
void enet_fatal_stop(void)
{
    if (enet_drv.ring_valid) {
        reg_write(ENET_TCR, TCR_CONFIG | TCR_GTS);
        barrier_dsb();
    }
}
