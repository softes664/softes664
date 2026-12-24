/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET driver, module enet, submit path (enet.h enet_tx_submit(), enet_tx_poll()): copy into the
 * driver's DMA buffers, publish with DSB + L2 sync, TDAR write and re-kick (ERR006358), EIR decode
 * and reclaim. State and registers: enet_priv.h; ring bookkeeping: enet_ring.c.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "enet.h"
#include "enet_priv.h"
#include "enet_dma.h"
#include "enet_ring.h"
#include "regs.h"

/* DSB and L2 Cache Sync (bounded), then the TDAR write; else the write stays outstanding. */
/* Implements: LLR-ENET-040, LLR-ENET-041, LLR-ENET-042, LLR-ENET-056, LLR-ENET-057 */
static int32_t tdar_kick(void)
{
    int32_t rc = ENET_RC_SYNC_TIMEOUT;

    if (enet_sync_writes()) {
        reg_write(ENET_TDAR, ENET_RING_TDAR_ACTIVE);
        enet_drv.tdar_outstanding = false;
        rc = ENET_RC_OK;
    } else {
        enet_drv.tdar_outstanding = true;
    }
    return rc;
}

/* Copy the frame into the prepared descriptor's buffer and publish the descriptor: frame data
 * and descriptor fields made visible first, then R = 1 with its own sync before TDAR. When the
 * first sync does not complete, R stays 0 and the descriptor is released again. */
/* Implements: LLR-ENET-038, LLR-ENET-040, LLR-ENET-043, LLR-ENET-044 */
static int32_t copy_and_publish(uint32_t index, const uint8_t *frame, uint32_t len)
{
    volatile enet_ring_bd_t *desc = enet_dma_desc();
    volatile uint8_t *buf = enet_dma_buf(index);     /* index < ENET_TX_RING_SIZE (ring) */
    int32_t rc = ENET_RC_DATA_SYNC_TIMEOUT;
    uint32_t i;

    for (i = 0u; i < len; i++) {
        buf[i] = frame[i];
    }
    if (enet_sync_writes()) {
        desc[index].status = (uint16_t)(desc[index].status | ENET_RING_BD_R);
        rc = tdar_kick();
    } else {
        enet_ring_cancel(&enet_drv.ring);
    }
    return rc;
}

/* Implements: LLR-ENET-033, LLR-ENET-034, LLR-ENET-035, LLR-ENET-037,
 * LLR-ENET-042, LLR-ENET-046, LLR-ENET-057, LLR-ENET-077 */
int32_t enet_tx_submit(const uint8_t *frame, uint32_t len)
{
    int32_t rc;
    uint32_t index = 0u;

    if (frame == NULL) {
        rc = ENET_RC_BAD_ARG;
    } else if ((enet_drv.state != ENET_ST_READY) || (enet_drv.path == ENET_PATH_START)) {
        rc = ENET_RC_NOT_READY;
    } else {
        enet_drv.path = ENET_PATH_SUBMIT;    /* first call of this start: submit path */
        if (enet_drv.tdar_outstanding) {
            /* Result not needed: on a sync time-out enet_drv.tdar_outstanding stays set
             * (LLR-ENET-042) and the next submit or poll retries. Done also for a frame rejected
             * below. */
            (void)tdar_kick();
        }
        if ((len < ENET_FRAME_MIN_BYTES) || (len > ENET_FRAME_MAX_BYTES)) {
            rc = ENET_RC_BAD_LEN;
        } else if (enet_ring_prepare(&enet_drv.ring, len, &index) != ENET_RING_RC_OK) {
            rc = ENET_RC_RING_FULL;
        } else {
            rc = copy_and_publish(index, frame, len);
        }
    }
    return rc;
}

/* Implements: LLR-ENET-035, LLR-ENET-042, LLR-ENET-052, LLR-ENET-054, LLR-ENET-055,
 * LLR-ENET-056, LLR-ENET-057, LLR-ENET-077 */
int32_t enet_tx_poll(enet_tx_status_t *status)
{
    int32_t rc = ENET_RC_OK;

    if (status == NULL) {
        rc = ENET_RC_BAD_ARG;
    } else if ((enet_drv.state != ENET_ST_READY) || (enet_drv.path == ENET_PATH_START)) {
        rc = ENET_RC_NOT_READY;
    } else {
        const uint32_t eir = reg_read(ENET_EIR);
        const uint32_t errors = enet_ring_eir_decode(eir);
        const uint32_t completed = enet_ring_reclaim(&enet_drv.ring);

        reg_write(ENET_EIR, enet_ring_eir_clear_mask(eir));
        if ((errors & ENET_TXERR_BUS_ERROR) != 0u) {
            enet_drv.state = ENET_ST_IDLE;   /* the MAC cleared ETHEREN; enet_init() needed */
            rc = ENET_RC_BUS_ERROR;
        } else if (enet_drv.tdar_outstanding
                   || enet_ring_rekick_needed(&enet_drv.ring, reg_read(ENET_TDAR))) {
            /* Result not needed: on a sync time-out enet_drv.tdar_outstanding stays set
             * (LLR-ENET-042) and the next submit or poll retries. */
            (void)tdar_kick();
        } else {
            /* nothing to hand over */
        }
        status->completed = completed;
        status->pending = enet_ring_pending(&enet_drv.ring);
        status->errors = errors;
    }
    return rc;
}

