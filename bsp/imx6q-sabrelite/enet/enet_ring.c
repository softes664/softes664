/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET transmit descriptor ring bookkeeping (pure C, host-testable).
 * i.MX6DQ RM Rev. 6, chapter 23: 23.6.14.2 enhanced TxBD, 23.5.1 EIR, 23.5.3 TDAR.
 * No hardware access, no barriers: the ENET driver publishes the prepared descriptors.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "enet_ring.h"

/* EIR bits cleared by enet_tx_poll(): transmit errors and transmit events. */
#define EIR_TX_EVENTS   (ENET_RING_EIR_UN | ENET_RING_EIR_LC | ENET_RING_EIR_RL \
                         | ENET_RING_EIR_EBERR | ENET_RING_EIR_TXF | ENET_RING_EIR_TXB)

/* Implements: LLR-ENET-039, LLR-ENET-050, LLR-ENET-094 */
static uint32_t next_index(const enet_ring_t *ring, uint32_t i)
{
    return ((i + 1u) == ring->size) ? 0u : (i + 1u);
}

/* Status of a free descriptor: W on the last one only. */
/* Implements: LLR-ENET-031, LLR-ENET-039, LLR-ENET-045, LLR-ENET-072 */
static uint16_t free_status(const enet_ring_t *ring, uint32_t i)
{
    return ((i + 1u) == ring->size) ? ENET_RING_BD_W : (uint16_t)0u;
}

/* Implements: LLR-ENET-031, LLR-ENET-072 */
void enet_ring_bd_clear(volatile enet_ring_bd_t *bd)
{
    bd->err = 0u;
    bd->ctrl = 0u;
    bd->res_0c = 0u;
    bd->res_10 = 0u;
    bd->bdu = 0u;
    bd->ts = 0u;
    bd->res_18 = 0u;
    bd->res_1c = 0u;
}

/* Reset every descriptor to free (length 0, W on the last, every field but the buffer address 0)
 * and the ring to empty. */
/* Implements: LLR-ENET-031, LLR-ENET-072 */
static void reset_descriptors(enet_ring_t *ring)
{
    uint32_t i;

    for (i = 0u; i < ring->size; i++) {
        ring->desc[i].len = 0u;
        ring->desc[i].status = free_status(ring, i);
        enet_ring_bd_clear(&ring->desc[i]);
    }
    ring->head = 0u;
    ring->tail = 0u;
    ring->count = 0u;
}

/* Implements: LLR-ENET-031, LLR-ENET-032, LLR-ENET-047 */
int32_t enet_ring_init(enet_ring_t *ring, volatile enet_ring_bd_t *desc,
                       const uint32_t *buf_bus, uint32_t size)
{
    int32_t rc = ENET_RING_RC_OK;

    if ((ring == NULL) || (desc == NULL) || (buf_bus == NULL) || (size == 0u)) {
        rc = ENET_RING_RC_BAD_ARG;
    } else {
        uint32_t i;

        ring->desc = desc;
        ring->size = size;
        for (i = 0u; i < size; i++) {
            ring->desc[i].buf = buf_bus[i];
        }
        reset_descriptors(ring);
    }
    return rc;
}

/* Implements: LLR-ENET-039, LLR-ENET-049 */
int32_t enet_ring_prepare(enet_ring_t *ring, uint32_t len, uint32_t *index)
{
    int32_t rc = ENET_RING_RC_OK;
    const uint32_t i = ring->head;

    if (ring->count >= ring->size) {
        rc = ENET_RING_RC_FULL;
    } else {
        ring->desc[i].len = (uint16_t)len;
        ring->desc[i].bdu = 0u;         /* 1 from the last frame of this descriptor */
        ring->desc[i].status = (uint16_t)(ENET_RING_BD_L | ENET_RING_BD_TC | free_status(ring, i));
        ring->head = next_index(ring, i);
        ring->count++;
        *index = i;
    }
    return rc;
}

/* Implements: LLR-ENET-045 */
void enet_ring_cancel(enet_ring_t *ring)
{
    /* The last prepared descriptor is the one before head, in ring order. */
    const uint32_t i = (ring->head == 0u) ? (ring->size - 1u) : (ring->head - 1u);

    ring->desc[i].len = 0u;
    ring->desc[i].status = free_status(ring, i);
    ring->head = i;
    ring->count--;
}

/* Implements: LLR-ENET-050 */
uint32_t enet_ring_reclaim(enet_ring_t *ring)
{
    uint32_t done = 0u;
    bool stop = false;

    /* Bounded by the ring size: count decreases on every reclaim. */
    while ((ring->count > 0u) && (!stop)) {
        if (enet_ring_bd_unreleased(&ring->desc[ring->tail])) {
            stop = true;
        } else {
            ring->tail = next_index(ring, ring->tail);
            ring->count--;
            done++;
        }
    }
    return done;
}

/* Implements: LLR-ENET-051 */
uint32_t enet_ring_pending(const enet_ring_t *ring)
{
    return ring->count;
}

/* Implements: LLR-ENET-094 */
uint32_t enet_ring_unreleased(const enet_ring_t *ring)
{
    uint32_t n = 0u;
    uint32_t i = ring->tail;
    uint32_t k;

    for (k = 0u; k < ring->count; k++) {
        if (enet_ring_bd_unreleased(&ring->desc[i])) {
            n++;
        }
        i = next_index(ring, i);
    }
    return n;
}

/* Implements: LLR-ENET-072 */
uint32_t enet_ring_release(enet_ring_t *ring)
{
    const uint32_t released = ring->count;

    reset_descriptors(ring);
    return released;
}

/* Implements: LLR-ENET-053 */
uint32_t enet_ring_eir_decode(uint32_t eir)
{
    uint32_t flags = 0u;

    if ((eir & ENET_RING_EIR_UN) != 0u) {
        flags |= ENET_RING_TXERR_UNDERRUN;
    }
    if ((eir & ENET_RING_EIR_LC) != 0u) {
        flags |= ENET_RING_TXERR_LATE_COLLISION;
    }
    if ((eir & ENET_RING_EIR_RL) != 0u) {
        flags |= ENET_RING_TXERR_RETRY_LIMIT;
    }
    if ((eir & ENET_RING_EIR_EBERR) != 0u) {
        flags |= ENET_RING_TXERR_BUS_ERROR;
    }
    return flags;
}

/* Implements: LLR-ENET-058 */
uint32_t enet_ring_eir_clear_mask(uint32_t eir)
{
    return eir & EIR_TX_EVENTS;
}

/* Implements: LLR-ENET-059 */
bool enet_ring_rekick_needed(const enet_ring_t *ring, uint32_t tdar)
{
    return (ring->count > 0u) && ((tdar & ENET_RING_TDAR_ACTIVE) == 0u);
}
