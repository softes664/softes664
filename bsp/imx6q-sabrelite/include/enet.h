/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET transmit driver: i.MX6Q ENET MAC with the KSZ9021RN PHY in RGMII mode (SABRE Lite).
 * i.MX6DQ RM Rev. 6 chapter 23 (ENET), 36 (IOMUXC), 28 (GPIO); KSZ9021RL/RN data sheet
 * DS00003050A; errata IMX6DQCE Rev. 7 (ERR004307, ERR006358).
 *
 * Driver states: enet_init() OK -> initialised (startable, MAC disabled, not ready, no link
 * speed) -> enet_start(speed) OK -> ready (MAC enabled at that speed); enet_stop(), a failed
 * enet_init(), a failed enet_start() and a bus error reported by enet_tx_poll(), enet_tx_start()
 * or enet_tx_left() (ENET_RC_BUS_ERROR) leave it not ready and not startable: only a successful
 * enet_init() makes it startable again.
 * Transmit only, polled, no interrupts: enet_tx_submit(), enet_tx_poll(), enet_tx_start() and
 * enet_tx_left() return at once (the only hardware waits are bounded L2 cache syncs). After
 * enet_init(), the MDIO users are enet_start() (bounded PHY accesses and a fixed 1 ms PHY settle
 * wait, once per start) and enet_link() (bounded PHY reads).
 * Used only by the netif binding of the hardware configuration and by bench images.
 * Not reentrant: one caller context on core 0. Needs bsp_init(), mmu_init() and l2c_init() first.
 */
#ifndef BSP_ENET_H
#define BSP_ENET_H

#include <stdbool.h>
#include <stdint.h>
#include "enet_ring.h"

/* Link speeds in Mb/s (enet_start()), always full duplex. 1000 Mb/s is not supported by the SABRE
 * Lite BSP. */
#define ENET_SPEED_10           10u
#define ENET_SPEED_100          100u

/* Status codes. The value -5 is retired: do not give it to a new code. */
#define ENET_RC_OK                ((int32_t)0)
#define ENET_RC_RING_FULL         ((int32_t)-1)  /* every descriptor submitted, not queued */
#define ENET_RC_BAD_LEN           ((int32_t)-2)  /* frame length out of range, not queued */
#define ENET_RC_PHY_ID            ((int32_t)-3)  /* PHY identifier is not a KSZ9021 */
#define ENET_RC_MDIO_TIMEOUT      ((int32_t)-4)  /* MDIO access failed or PHY readback differs */
#define ENET_RC_BUS_ERROR         ((int32_t)-6)  /* DMA bus error, MAC halted, enet_init() needed */
#define ENET_RC_SYNC_TIMEOUT      ((int32_t)-7)  /* queued, TDAR write outstanding */
#define ENET_RC_STOP_ABORTED      ((int32_t)-8)  /* stopped, untransmitted frames released */
#define ENET_RC_BAD_ARG           ((int32_t)-9)  /* NULL pointer or invalid speed */
#define ENET_RC_NOT_READY         ((int32_t)-10) /* not started, stopped or halted */
#define ENET_RC_RESET_TIMEOUT     ((int32_t)-11) /* ECR RESET did not complete */
#define ENET_RC_DATA_SYNC_TIMEOUT ((int32_t)-12) /* data not DMA-visible in time, not queued */
#define ENET_RC_TX_HELD           ((int32_t)-13) /* last started frame not yet released by MAC */
#define ENET_RC_TX_FAILED         ((int32_t)-14) /* last started frame left with a transmit error */
#define ENET_RC_TX_NOT_TAKEN      ((int32_t)-15) /* last started frame not taken by the MAC */
#define ENET_RC_TX_LATE           ((int32_t)-16) /* start reference past the deadline: not sent */
#define ENET_RC_TX_BUSY           ((int32_t)-17) /* MAC active after the last frame: not sent */

/* Accepted frame lengths without FCS (enet_tx_submit(); enet_tx_start(): 15 + body_len). */
#define ENET_FRAME_MIN_BYTES    60u
#define ENET_FRAME_MAX_BYTES    1514u

/* Pieces of a started frame (enet_tx_start()): header, body, sequence number byte. */
#define ENET_HDR_BYTES          14u
#define ENET_SN_BYTES           1u
#define ENET_BODY_MIN_BYTES     (ENET_FRAME_MIN_BYTES - ENET_HDR_BYTES - ENET_SN_BYTES)   /* 45 */
#define ENET_BODY_MAX_BYTES     (ENET_FRAME_MAX_BYTES - ENET_HDR_BYTES - ENET_SN_BYTES)   /* 1499 */
/* Piece alignment of the start path: ENET_PIECE_ALIGN_BYTES of board_config.h. */

/* Transmit error flags in enet_tx_status_t.errors (decoded from EIR). */
#define ENET_TXERR_UNDERRUN         ENET_RING_TXERR_UNDERRUN
#define ENET_TXERR_LATE_COLLISION   ENET_RING_TXERR_LATE_COLLISION
#define ENET_TXERR_RETRY_LIMIT      ENET_RING_TXERR_RETRY_LIMIT
#define ENET_TXERR_BUS_ERROR        ENET_RING_TXERR_BUS_ERROR

/* Static transmit memory (objects in enet_dma.c). */
#define ENET_TX_RING_SIZE       32u
#define ENET_TX_BUF_BYTES       1536u

/* Bounded waits. Sync: each L2 Cache Sync of enet_tx_submit(), enet_tx_poll() and enet_tx_start()
 * (two for a started frame, three for a late refusal). Stop, per frame given to the MAC and not yet
 * ended, calculated for 10 Mb/s: 1538 bytes (1514, FCS 4, preamble 8, gap 12) x 0.8 us = 1230.4 us,
 * plus 150 us before the first bit (LLR-ENET-095). */
#define ENET_RESET_TIMEOUT_US   1000u
#define ENET_MDIO_TIMEOUT_US    1000u
#define ENET_SYNC_TIMEOUT_US    10u
#define ENET_STOP_FRAME_US      1381u

/* RGMII pad skew of the board PHY: KSZ9021 extended registers 260, 261, 262, the values U-Boot sets
 * on this board, read back from the PHY. Bench images read them back for the board test. */
#define ENET_PHY_SKEW_CLK_CTL   0xF0F0u
#define ENET_PHY_SKEW_RX_DATA   0x0000u
#define ENET_PHY_SKEW_TX_DATA   0x7777u

/* Result of enet_tx_poll(). */
typedef struct {
    uint32_t completed;     /* descriptors reclaimed by this poll */
    uint32_t pending;       /* descriptors submitted and not yet reclaimed */
    uint32_t errors;        /* ENET_TXERR_* flags decoded by this poll */
} enet_tx_status_t;

/* Pieces of a frame of the start path (enet_tx_start()): offsets in the TX pool (mmu.h
 * mmu_tx_pool, TX_POOL_BYTES) and the body length, filled by the caller from its layout. */
typedef struct {
    uint32_t hdr_off;       /* pool offset of the header piece (ENET_HDR_BYTES bytes) */
    uint32_t body_off;      /* pool offset of the body piece (body_len bytes) */
    uint32_t body_len;      /* body length, ENET_BODY_MIN_BYTES..ENET_BODY_MAX_BYTES */
    uint32_t sn_off;        /* pool offset of the sequence number piece (ENET_SN_BYTES byte) */
} enet_tx_pieces_t;

/*
 * Initialise the ENET and the PHY without a link speed: stop of the MAC when the last earlier init
 * set up the transmit ring (as in enet_stop(): the frames given to the MAC end first, within the
 * same bound), clock gate, pins, PHY hardware reset with straps, MAC soft reset, MDIO, PHY check,
 * pad skew and power-down (no link until enet_start()), transmit ring, MAC configuration without
 * the speed bits; the MAC is left disabled (ECR ETHEREN clear) until enet_start(). Any earlier
 * state is discarded: frames not ended within that bound are dropped and descriptors
 * completed but not yet reclaimed by a poll are not reported (the MAC reset drops the frames, the
 * ring is set up again, EIR cleared), and enet_stop() after a failed init accesses no hardware and
 * reports none.
 * Every call marks the driver not ready and not startable (startable again only on success; ready
 * only after enet_start()).
 * Returns ENET_RC_OK (driver startable, not ready), ENET_RC_RESET_TIMEOUT, ENET_RC_MDIO_TIMEOUT or
 * ENET_RC_PHY_ID (driver not ready and not startable, MAC not enabled, PHY held in reset).
 */
int32_t enet_init(void);

/*
 * Set the link speed speed_mbps (ENET_SPEED_10 or ENET_SPEED_100, full duplex) and enable the MAC
 * when the driver is startable (successful enet_init(), not yet started, stopped or halted): PHY
 * power-down of enet_init() ended, 1 ms wait (the PHY resets its control register after the
 * power-up), PHY set to that fixed speed without auto-negotiation and its control register read
 * back (bounded MDIO accesses; the setting stays after a link loss), then RCR with RMII_10T for
 * 10 Mb/s, then ECR with ETHEREN (SPEED always 0) as the last ENET register write. The driver is
 * ready afterwards and keeps the speed until the next enet_init() (enet_link() checks the link
 * against it). The link is not waited for.
 * Returns ENET_RC_OK, ENET_RC_BAD_ARG (speed not valid, also 1000: no hardware access, driver state
 * unchanged, a startable driver stays startable), ENET_RC_NOT_READY (not startable: never
 * initialised, failed init or start, already started, stopped or halted; no ENET or PHY access) or
 * ENET_RC_MDIO_TIMEOUT (a PHY access failed or the speed read back differs: RCR and ECR not
 * written, MAC not enabled, PHY held in reset, driver not ready and not startable, enet_init()
 * needed).
 * Checks in this order: speed, startable.
 */
int32_t enet_start(uint32_t speed_mbps);

/*
 * Two transmit paths, one per start of the driver: the submit path (enet_tx_submit(),
 * enet_tx_poll(): up to ENET_TX_RING_SIZE frames copied into the driver's buffers) and the start
 * path (enet_tx_start(), enet_tx_left(): one frame of three pieces at a time, sent from the TX
 * pool, mmu.h mmu_tx_pool). The first enet_tx_submit() or enet_tx_start() after enet_start() that
 * reaches its ready check chooses the path; the four functions of the other path then return
 * ENET_RC_NOT_READY until the next enet_init() and enet_start().
 */
/*
 * Copy the len bytes at frame (frame without FCS, ENET_FRAME_MIN_BYTES..ENET_FRAME_MAX_BYTES)
 * into the next free transmit buffer and hand it to the MAC, which appends the FCS: frame data
 * made visible (DSB, L2 cache sync), then R = 1, DSB, L2 cache sync, TDAR. The caller's memory is
 * free on return. When the driver is ready, an outstanding TDAR write is completed first, also
 * for a frame that is then rejected. Checks in this order: frame NULL, ready (and not the start
 * path; the first call that reaches this check chooses the submit path), length, free descriptor.
 * No check of the link: without one the MAC takes and releases the frame all the same.
 * Returns ENET_RC_OK, ENET_RC_SYNC_TIMEOUT (queued; the TDAR write follows with the next submit
 * or poll), ENET_RC_BAD_ARG (frame NULL), ENET_RC_NOT_READY (also in the start path, without any
 * other effect), ENET_RC_BAD_LEN, ENET_RC_RING_FULL or ENET_RC_DATA_SYNC_TIMEOUT (descriptor
 * released again); nothing is queued for those.
 */
int32_t enet_tx_submit(const uint8_t *frame, uint32_t len);

/*
 * Reclaim completed descriptors, read and clear the EIR transmit events and, when no bus error is
 * decoded, complete an outstanding TDAR write or re-kick a lost one (ERR006358); when its cache
 * sync does not complete, the TDAR write stays outstanding. *status gets the counts and error flags
 * of this call; descriptors completed and EIR events not yet reported when enet_stop() or
 * enet_init() is called are not reported by a later poll.
 * Returns ENET_RC_OK, ENET_RC_BUS_ERROR (EBERR decoded by this poll: ENET_TXERR_BUS_ERROR set,
 * driver not ready and not startable; the MAC halted at the bus error, frames still pending,
 * including frames submitted between the halt and this poll, are not transmitted),
 * ENET_RC_BAD_ARG (status NULL) or ENET_RC_NOT_READY (also in the start path, without any other
 * effect; status not written for those two).
 */
int32_t enet_tx_poll(enet_tx_status_t *status);

/*
 * Start the frame of three pieces at once (start path, for the transmit schedule), unless it is
 * late: the pieces of *pieces at the offsets hdr_off (ENET_HDR_BYTES bytes), body_off (body_len
 * bytes) and sn_off (ENET_SN_BYTES byte) of the TX pool (mmu.h mmu_tx_pool, TX_POOL_BYTES;
 * non-cacheable DMA region, identity map) are sent from where they are, as one frame (the MAC
 * appends the FCS); the buffer address of a descriptor is MMU_TX_POOL_BASE plus the offset of its
 * piece.
 * Frame not taken: after the checks below, when a last started frame is recorded, TDAR bit 24
 * reads 0 and then, after a DMB, its first descriptor reads R = 1 (the MAC has not begun it: a lost
 * TDAR write, ERR006358), that frame is removed (never transmitted: the MAC reads no descriptor
 * while TDAR reads 0), no frame is recorded as the last started one, the start position goes back
 * to its position and the new frame is described in the same three descriptors.
 * The frame takes the three descriptors at the start position p, p + 1, p + 2 (modulo
 * ENET_TX_RING_SIZE; the position after enet_init() is 0, after each started frame p + 3):
 * descriptors of the second and third piece with R = 1, the first with R = 0, DSB and L2 cache sync
 * (bounded by ENET_SYNC_TIMEOUT_US), R = 1 in the first, DSB and L2 cache sync, then the counter
 * (timer_ticks(), GPT_CNT) read as the last access before the TDAR write. When that value minus
 * deadline (signed, modulo 2^32) is 0 or less: *t_ref gets it, TDAR is written, after a DSB TDAR is
 * read once; only when its bit 24 reads 0, after a DMB the first descriptor is read, and TDAR is
 * written once more when it still has R (lost write, erratum ERR006358), ENET_RC_OK. Else (late):
 * R = 0 written back in the first descriptor, DSB and L2 cache sync (bounded), no TDAR write,
 * *t_ref not written, the record of the last started frame and the start position unchanged,
 * ENET_RC_TX_LATE. No later re-kick: a frame the MAC has not taken is reported by enet_tx_left()
 * and replaced by the next enet_tx_start().
 * Checks in this order, each without any other effect: pieces, t_ref or dropped NULL, or for a
 * piece its offset not a multiple of ENET_PIECE_ALIGN_BYTES (the DMA garbles pieces at other
 * addresses; the pool base is aligned to 16 bytes) or greater than TX_POOL_BYTES, or its
 * length greater than TX_POOL_BYTES minus its offset (no sum formed, so nothing wraps)
 * (ENET_RC_BAD_ARG);
 * body_len outside ENET_BODY_MIN_BYTES..ENET_BODY_MAX_BYTES (ENET_RC_BAD_LEN); not ready or submit
 * path (ENET_RC_NOT_READY); halted on a bus error (ENET_RC_BUS_ERROR: EIR read once, after the
 * TDAR read when a frame is recorded, so a TDAR bit cleared by the halt is not read as a frame not
 * taken; EBERR set: the driver becomes not ready and not startable, nothing is written); last
 * started frame taken and not released
 * (ENET_RC_TX_HELD); last started frame released while TDAR bit 24 still reads 1 (ENET_RC_TX_BUSY:
 * the MAC may still fetch the descriptor at the start position, so nothing is written; with no
 * frame recorded the MAC is idle, so the R = 1 write of the first descriptor reaches it only by
 * the TDAR write of this call). A transmit error of the last frame does not refuse the start, nor
 * does a last frame not taken (it is replaced), nor a missing link: the MAC then takes and releases
 * the frame all the same.
 * *dropped gets 1 when the call removed a frame not taken, else 0, at every return other than
 * ENET_RC_BAD_ARG.
 * Returns ENET_RC_OK (started, *t_ref written, frame recorded, position p + 3), one of the codes
 * above, ENET_RC_DATA_SYNC_TIMEOUT (the sync before the first R did not complete: nothing started,
 * *t_ref not written, position unchanged; a time-out of the second sync does not stop the start)
 * or ENET_RC_TX_LATE.
 * The checks from the halt on read TDAR, EIR and the descriptors after a DMB: their result is not
 * older than any read the caller made before the call, also of the counter.
 * Constant time: one EIR read, at most one TDAR read and one descriptor read before the publish,
 * no loop over descriptors, no wait other than the bounded syncs (two, three for a late refusal).
 */
int32_t enet_tx_start(const enet_tx_pieces_t *pieces, uint32_t deadline, uint32_t *t_ref,
                      uint32_t *dropped);

/*
 * State of the last frame started by enet_tx_start() (start path): ENET_RC_OK when no frame is
 * recorded since enet_start() or the last one was removed; else ENET_RC_TX_NOT_TAKEN
 * when TDAR bit 24 reads 0 and, after a DMB, the first descriptor of the last frame reads R = 1;
 * else, from its third descriptor, ENET_RC_TX_HELD when R reads 1 or BDU reads 0 (taken and not
 * yet released by the MAC), otherwise, after a DMB, ENET_RC_TX_FAILED when the TXE bit of its error
 * field reads 1, ENET_RC_OK when it reads 0.
 * Checks first, in this order: ENET_RC_NOT_READY when the driver is not ready or in the submit
 * path (no access); ENET_RC_BUS_ERROR when halted on a bus error (EIR read once, after the
 * TDAR read when a frame is recorded, EBERR set: the driver becomes not ready and not startable,
 * EIR is not written). A late refusal keeps the frame before it recorded and so its result.
 * After the ready check a DMB comes first: the answer is not older than any read the caller made
 * before the call, also of the counter.
 * At most one TDAR read, one EIR read, then descriptor memory only: no state change but the halt,
 * no hardware write, no wait, constant time.
 */
int32_t enet_tx_left(void);

/*
 * Read the link state from the PHY at the call (2 or 3 bounded MDIO reads); it is not kept and no
 * transmit call uses it. *up is true only for a full-duplex link at the speed of the last
 * enet_start() that returned ENET_RC_OK.
 * Returns ENET_RC_OK, ENET_RC_MDIO_TIMEOUT (*up false), ENET_RC_BAD_ARG (up NULL) or
 * ENET_RC_NOT_READY (*up not written for those two).
 */
int32_t enet_link(bool *up);

/*
 * Stop the MAC: no further frame is accepted; when the MAC is enabled, wait until every frame given
 * to it is released (R clear and BDU set in its descriptor: sent, or left with an error, and
 * written back), at most ENET_STOP_FRAME_US for each frame not released at the call (up to
 * ENET_TX_RING_SIZE in the submit path, 1 in the start path); then ECR ETHEREN cleared, also when
 * that bound ended the wait (a frame still being sent is then cut); after a DMB (the descriptor
 * reads below are not older than these register accesses) descriptors the MAC has
 * completed are reclaimed (not reported) and the descriptors not yet transmitted are released.
 * The driver is not ready and not startable afterwards (enet_init() needed, also when it was
 * initialised and not started: then only ETHEREN is cleared and ENET_RC_OK returned). *aborted
 * (when not NULL) gets the number released; in the start path that is 1 when a frame started
 * since the last enet_start() and not yet released by a stop is not taken or held at the ETHEREN
 * clear (its third descriptor reads R = 1 or BDU = 0), else 0.
 * No hardware access unless the last enet_init() reached the transmit ring set-up (none before the
 * first init or after one that failed).
 * Returns ENET_RC_OK (nothing released) or ENET_RC_STOP_ABORTED.
 */
int32_t enet_stop(uint32_t *aborted);

/*
 * Fatal-error transmit stop (netif_fatal_stop()): TCR GTS set, then DSB; no wait for EIR GRA,
 * ECR ETHEREN left as it is, driver state unchanged. The MAC completes the frame being transmitted
 * and starts no further one (RM 23.5.10, 23.6.9.4.1) until enet_init() (MAC reset); frames queued
 * or submitted later are not transmitted (also after an enet_start(), which does not write TCR).
 * No hardware access unless the last enet_init() reached the transmit ring set-up (as enet_stop()).
 * Callable at any level, also when it preempts another enet_* call (the caller does not return to
 * it).
 */
void enet_fatal_stop(void);

#endif /* BSP_ENET_H */
