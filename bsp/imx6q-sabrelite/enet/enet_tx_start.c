/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET driver, module enet, start path (enet.h enet_tx_start(), enet_tx_left()): checks, three
 * enhanced descriptors per frame from TX pool pieces, start at the start reference unless late
 * (deadline), one TDAR re-write (ERR006358), not-taken, held, MAC-active and bus error halt tests,
 * replacement of a frame not taken; every check of the last frame begins with a DMB, so it is not
 * older than a counter value the caller read before (LLR-ENET-093). State and registers:
 * enet_priv.h; pool: mmu.h, board_config.h.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "enet.h"
#include "enet_priv.h"
#include "enet_dma.h"
#include "enet_ring.h"
#include "barrier.h"
#include "mmu.h"
#include "regs.h"
#include "timer.h"

/* Descriptors of a started frame (LLR-ENET-078): header at p, body at p + 1, sequence number byte
 * at p + 2 (the third, which enet_tx_left() reads); the next frame starts 3 positions on. */
#define START_BODY_DESC     1u
#define START_SN_DESC       2u
#define START_DESCS         3u

/* Late test (LLR-ENET-090): an unsigned tick difference at or above it is negative. */
#define START_HALF_RANGE    0x80000000u

/* Ring position k places after p (modulo ENET_TX_RING_SIZE, a constant divisor); p and k below
 * ENET_TX_RING_SIZE. */
/* Implements: LLR-ENET-078, LLR-ENET-083, LLR-ENET-085 */
static uint32_t ring_pos(uint32_t p, uint32_t k)
{
    return (p + k) % ENET_TX_RING_SIZE;
}

/* True when the piece of len bytes at offset off starts at a multiple of ENET_PIECE_ALIGN_BYTES
 * (the ENET DMA garbles pieces at other addresses; the pool base is aligned) and lies entirely in
 * the TX pool (TX_POOL_BYTES): the offset is compared first, then the length with the room left, so
 * no sum is formed. */
/* Implements: LLR-ENET-084 */
static bool piece_in_pool(uint32_t off, uint32_t len)
{
    bool in = false;

    if (((off % ENET_PIECE_ALIGN_BYTES) == 0u) && (off <= TX_POOL_BYTES)) {
        in = len <= (TX_POOL_BYTES - off);
    }
    return in;
}

/* Third descriptor (sn piece, with L) of the last started frame: the one the held test and
 * enet_tx_left() read. Precondition: a frame was started (enet_drv.started). No access. */
/* Implements: LLR-ENET-084, LLR-ENET-085, LLR-ENET-087, LLR-ENET-095 */
static const volatile enet_ring_bd_t *last_sn_desc(void)
{
    return &enet_dma_desc()[ring_pos(enet_drv.last_pos, START_SN_DESC)];
}

/* Release test of the last started frame from its third descriptor: true while R reads 1 or BDU
 * reads 0 (the MAC reads the descriptors in order, so the third stands for the frame; a frame not
 * taken reads so too). False when no frame is recorded. Reads descriptor memory only. */
/* Implements: LLR-ENET-084, LLR-ENET-085, LLR-ENET-087, LLR-ENET-095 */
bool enet_tx_start_unreleased(void)
{
    bool unreleased = false;

    if (enet_drv.started) {
        unreleased = enet_ring_bd_unreleased(last_sn_desc());
    }
    return unreleased;
}

/* State of the last started frame at a check (LLR-ENET-084, 085, 088, 089). */
typedef enum {
    LAST_HALTED,            /* the MAC halted on a bus error (EIR EBERR): nothing known of it */
    LAST_NONE,              /* no frame recorded (enet_start(), a removal) */
    LAST_NOT_TAKEN,         /* TDAR bit 24 reads 0 and the first descriptor R = 1 */
    LAST_HELD,              /* taken, third descriptor not released */
    LAST_ACTIVE,            /* taken and released, TDAR bit 24 still reads 1 */
    LAST_RELEASED           /* taken and released, TDAR bit 24 reads 0 */
} last_state_t;

/* Not-taken test of the recorded last frame for a TDAR bit 24 read as active: when it read 0 (the
 * MAC has no start command and reads no descriptor), a DMB, then the first descriptor of the frame:
 * R = 1 means the MAC has not begun it (a lost TDAR write, ERR006358). Precondition: a frame is
 * recorded. No register access, no write. */
/* Implements: LLR-ENET-084, LLR-ENET-085, LLR-ENET-089 */
static bool last_not_taken(bool active)
{
    bool not_taken = false;

    if (!active) {
        const volatile enet_ring_bd_t *first = &enet_dma_desc()[enet_drv.last_pos];

        barrier_dmb();                  /* descriptor read after the TDAR read */
        not_taken = (first->status & ENET_RING_BD_R) != 0u;
    }
    return not_taken;
}

/* Descriptor at ring position pos for a piece of len bytes at bus address buf with the status
 * bits flags (W added on the last ring position): every other field and reserved word 0, the
 * status halfword written last. */
/* Implements: LLR-ENET-078, LLR-ENET-079 */
static void start_desc(uint32_t pos, uint32_t buf, uint32_t len, uint16_t flags)
{
    volatile enet_ring_bd_t *bd = &enet_dma_desc()[pos];
    uint16_t status = flags;

    if (pos == (ENET_TX_RING_SIZE - 1u)) {
        status = (uint16_t)(status | ENET_RING_BD_W);
    }
    bd->len = (uint16_t)len;            /* len <= ENET_BODY_MAX_BYTES: fits 16 bits */
    bd->buf = buf;
    enet_ring_bd_clear(bd);
    bd->status = status;
}

/* Halt check of the start path: EIR read once; EBERR set (the MAC halted on a bus error and
 * cleared ETHEREN): the driver becomes not ready and not startable (enet_init() needed) and true
 * is returned. EIR is not written (enet_init() clears it), so EBERR stays set until then. */
/* Implements: LLR-ENET-084, LLR-ENET-085, LLR-ENET-088 */
static bool start_halted(void)
{
    bool halted = false;

    if ((reg_read(ENET_EIR) & ENET_RING_EIR_EBERR) != 0u) {
        enet_drv.state = ENET_ST_IDLE;
        halted = true;
    }
    return halted;
}

/* State of the last started frame, read after a DMB: halted, none, not taken (one TDAR read, a DMB
 * and one descriptor read), held (third descriptor), active (released while TDAR bit 24 read 1: the
 * MAC may still fetch the next descriptor, the start position) or released. TDAR is read before
 * EIR: a bus error halt sets EBERR, which clears ETHEREN and with it TDAR, and leaves R set, so
 * EBERR reads 1 after a TDAR bit cleared by a halt and such a frame is never taken as not taken.
 * Constant time, no write but the state change of a halt (start_halted()). */
/* Implements: LLR-ENET-084, LLR-ENET-085, LLR-ENET-088, LLR-ENET-089, LLR-ENET-092,
 * LLR-ENET-093 */
static last_state_t last_state(void)
{
    last_state_t st;
    bool active = false;

    /* The caller's counter read (Device, another peripheral) is ordered before every read of the
     * state: TDAR, EIR and the descriptors (Normal memory) (LLR-ENET-093). */
    barrier_dmb();
    if (enet_drv.started) {
        active = (reg_read(ENET_TDAR) & ENET_RING_TDAR_ACTIVE) != 0u;
    }
    if (start_halted()) {                   /* EIR read after the TDAR read */
        st = LAST_HALTED;
    } else if (!enet_drv.started) {
        st = LAST_NONE;
    } else if (last_not_taken(active)) {
        st = LAST_NOT_TAKEN;
    } else if (enet_tx_start_unreleased()) {
        st = LAST_HELD;
    } else if (active) {
        st = LAST_ACTIVE;
    } else {
        st = LAST_RELEASED;
    }
    return st;
}

/* Argument check of enet_tx_start(): true when pieces, t_ref and dropped are not NULL and each
 * piece of *pieces is aligned and lies in the TX pool.
 * No effect. A function of its own keeps start_check() simple: each && and || is a branch. */
/* Implements: LLR-ENET-084 */
static bool start_args_ok(const enet_tx_pieces_t *pieces, const uint32_t *t_ref,
                          const uint32_t *dropped)
{
    bool ok = false;

    if ((pieces != NULL) && (t_ref != NULL) && (dropped != NULL)) {
        ok = piece_in_pool(pieces->hdr_off, ENET_HDR_BYTES)
             && piece_in_pool(pieces->body_off, pieces->body_len)
             && piece_in_pool(pieces->sn_off, ENET_SN_BYTES);
    }
    return ok;
}

/* Checks of LLR-ENET-084 in their order (the ready check latches the start path); ENET_RC_OK when
 * every check passed, then *not_taken tells whether the last started frame is not taken (to be
 * replaced, LLR-ENET-089). ENET_RC_TX_BUSY when the last frame is released while TDAR bit 24 still
 * reads 1: the MAC may still fetch the descriptor at the start position, so no R may be written
 * there (LLR-ENET-092). With no frame recorded the MAC is idle: after enet_start() and after the
 * removal of a frame it has had no TDAR write since a TDAR read of 0 (start_command() is the only
 * TDAR writer). No effect but the path latch and that of a halt (start_halted()). */
/* Implements: LLR-ENET-077, LLR-ENET-084, LLR-ENET-088, LLR-ENET-089, LLR-ENET-092 */
static int32_t start_check(const enet_tx_pieces_t *pieces, const uint32_t *t_ref,
                           const uint32_t *dropped, bool *not_taken)
{
    int32_t rc = ENET_RC_OK;

    if (!start_args_ok(pieces, t_ref, dropped)) {
        rc = ENET_RC_BAD_ARG;
    } else if ((pieces->body_len < ENET_BODY_MIN_BYTES)
               || (pieces->body_len > ENET_BODY_MAX_BYTES)) {
        rc = ENET_RC_BAD_LEN;
    } else if ((enet_drv.state != ENET_ST_READY) || (enet_drv.path == ENET_PATH_SUBMIT)) {
        rc = ENET_RC_NOT_READY;
    } else {
        last_state_t st;

        enet_drv.path = ENET_PATH_START;     /* first call of this start: start path */
        st = last_state();
        if (st == LAST_HALTED) {
            rc = ENET_RC_BUS_ERROR;
        } else if (st == LAST_HELD) {
            rc = ENET_RC_TX_HELD;
        } else if (st == LAST_ACTIVE) {
            rc = ENET_RC_TX_BUSY;
        } else {
            /* LAST_NONE, LAST_NOT_TAKEN (replaced), LAST_RELEASED: rc stays ENET_RC_OK */
        }
        *not_taken = (st == LAST_NOT_TAKEN);
    }
    return rc;
}

/* Start command of a published frame at p (LLR-ENET-080, 090): the counter read as the last access
 * before the TDAR write (the MAC idle since the checks: TDAR bit 24 read 0 or no frame recorded, so
 * R in the first descriptor reaches the MAC only by this TDAR write); not late (reference -
 * deadline, signed modulo 2^32, 0 or less: the unsigned difference 0 or at least 2^31): TDAR
 * write, *t_ref, DSB, one TDAR read; when it reads 0, a DMB, the first descriptor and at most one
 * re-write while it has R (ERR006358); frame recorded at p,
 * position p + 3, ENET_RC_OK; late: R = 0 back in the first descriptor, DSB + bounded sync (a
 * time-out changes nothing: no TDAR write), the record of the last started frame (its result stays
 * for enet_tx_left(); none after a removal) and the position unchanged, ENET_RC_TX_LATE. */
/* Implements: LLR-ENET-080, LLR-ENET-083, LLR-ENET-090 */
static int32_t start_command(uint32_t p, uint32_t deadline, uint32_t *t_ref)
{
    volatile enet_ring_bd_t *first = &enet_dma_desc()[p];
    const uint32_t t = timer_ticks();                   /* last access before the TDAR write */
    const uint32_t diff = t - deadline;
    int32_t rc = ENET_RC_OK;

    if ((diff != 0u) && (diff < START_HALF_RANGE)) {
        first->status = (uint16_t)(first->status & (uint16_t)~ENET_RING_BD_R);
        /* Result not needed: a time-out changes nothing, TDAR is not written and the next start
         * writes the first descriptor last (LLR-ENET-090). */
        (void)enet_sync_writes();
        rc = ENET_RC_TX_LATE;
    } else {
        reg_write(ENET_TDAR, ENET_RING_TDAR_ACTIVE);
        *t_ref = t;
        barrier_dsb();
        if ((reg_read(ENET_TDAR) & ENET_RING_TDAR_ACTIVE) == 0u) {
            /* A Device read (TDAR) and a later Normal read (the descriptor) have no order without
             * a barrier: the DMB keeps an R older than the TDAR value from causing a re-write.
             * Only on this path: an active TDAR and a late start need no descriptor. */
            barrier_dmb();
            if ((first->status & ENET_RING_BD_R) != 0u) {
                reg_write(ENET_TDAR, ENET_RING_TDAR_ACTIVE);    /* lost write (ERR006358) */
            }
        }
        enet_drv.last_pos = p;
        enet_drv.started = true;
        enet_drv.start_pos = ring_pos(p, START_DESCS);
    }
    return rc;
}

/* Start path: checks (a DMB, the not-taken and active tests of the last frame, one EIR read for the
 * halt: nothing written while the MAC may still read descriptors), removal of a last frame not
 * taken (no frame recorded, start position back to it: the new frame takes its descriptors),
 * descriptors at p, p + 1, p + 2 (third and second with R, first without), DSB + sync (a time-out:
 * nothing started, position kept; the MAC stops at the first descriptor and the next start rewrites
 * the same positions), R in the first, DSB + sync (a time-out does not stop the start), then the
 * start command or the late refusal (start_command()). *dropped at every return but BAD_ARG. No
 * loop, no wait but the bounded syncs. */
/* Implements: LLR-ENET-078, LLR-ENET-079, LLR-ENET-080, LLR-ENET-081, LLR-ENET-083, LLR-ENET-084,
 * LLR-ENET-086, LLR-ENET-088, LLR-ENET-089, LLR-ENET-090, LLR-ENET-091, LLR-ENET-092,
 * LLR-ENET-093 */
int32_t enet_tx_start(const enet_tx_pieces_t *pieces, uint32_t deadline, uint32_t *t_ref,
                      uint32_t *dropped)
{
    bool not_taken = false;
    int32_t rc = start_check(pieces, t_ref, dropped, &not_taken);

    if (rc == ENET_RC_OK) {
        uint32_t p;
        const uint16_t last = (uint16_t)(ENET_RING_BD_L | ENET_RING_BD_TC);

        if (not_taken) {
            /* the MAC reads no descriptor while TDAR reads 0: the frame is removed and its
             * descriptors take the new one (LLR-ENET-089) */
            enet_drv.started = false;
            enet_drv.start_pos = enet_drv.last_pos;
        }
        p = enet_drv.start_pos;
        /* Bus addresses: the pool base constant plus the checked offsets (no wrap: offset and
         * length within TX_POOL_BYTES, the pool within the DMA region, mmu.h). */
        start_desc(ring_pos(p, START_SN_DESC), MMU_TX_POOL_BASE + pieces->sn_off, ENET_SN_BYTES,
                   (uint16_t)(last | ENET_RING_BD_R));
        start_desc(ring_pos(p, START_BODY_DESC), MMU_TX_POOL_BASE + pieces->body_off,
                   pieces->body_len, ENET_RING_BD_R);
        start_desc(p, MMU_TX_POOL_BASE + pieces->hdr_off, ENET_HDR_BYTES, 0u);
        if (!enet_sync_writes()) {
            rc = ENET_RC_DATA_SYNC_TIMEOUT;
        } else {
            volatile enet_ring_bd_t *first = &enet_dma_desc()[p];

            first->status = (uint16_t)(first->status | ENET_RING_BD_R);
            /* Result not needed: a time-out of this sync does not stop the start (LLR-ENET-081); a
             * frame the MAC then misses is reported not taken by enet_tx_left() and replaced by the
             * next start. */
            (void)enet_sync_writes();
            rc = start_command(p, deadline, t_ref);
        }
    }
    if (rc == ENET_RC_BAD_ARG) {
        /* nothing written (LLR-ENET-089) */
    } else if (not_taken) {
        *dropped = 1u;
    } else {
        *dropped = 0u;
    }
    return rc;
}

/* Checks in this sequence: ready and path, then after a DMB (LLR-ENET-093) the halt
 * (one EIR read, after the TDAR read when a frame is recorded), then the last started frame: none,
 * not taken (TDAR read 0, DMB, first descriptor), held (third descriptor), else (released, TDAR bit
 * 24 either way) its error field after a DMB. */
/* Implements: LLR-ENET-077, LLR-ENET-085, LLR-ENET-086, LLR-ENET-088, LLR-ENET-093 */
int32_t enet_tx_left(void)
{
    int32_t rc = ENET_RC_OK;

    if ((enet_drv.state != ENET_ST_READY) || (enet_drv.path == ENET_PATH_SUBMIT)) {
        rc = ENET_RC_NOT_READY;
    } else {
        const last_state_t st = last_state();

        if (st == LAST_HALTED) {
            rc = ENET_RC_BUS_ERROR;
        } else if (st == LAST_NOT_TAKEN) {
            rc = ENET_RC_TX_NOT_TAKEN;
        } else if (st == LAST_HELD) {
            rc = ENET_RC_TX_HELD;
        } else if ((st == LAST_RELEASED) || (st == LAST_ACTIVE)) {
            const volatile enet_ring_bd_t *bd = last_sn_desc();

            barrier_dmb();              /* error field read after the R and BDU reads */
            if ((bd->err & ENET_RING_BD_TXE) != 0u) {
                rc = ENET_RC_TX_FAILED;
            }
        } else {
            /* rc: ENET_RC_OK, no frame recorded */
        }
    }
    return rc;
}
