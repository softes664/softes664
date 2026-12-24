/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET transmit descriptor ring bookkeeping (pure C, host-testable).
 * i.MX6DQ RM Rev. 6, chapter 23: 23.6.14.2 enhanced TxBD (Table 23-37; ECR EN1588 = 1), 23.6.13.2
 * status bits, 23.5.1 EIR, 23.5.3 TDAR.
 *
 * The ring prepares descriptors (length, L, TC, W; never R), cancels the last prepare when it
 * cannot be published, and reclaims them in order when the MAC has cleared R. Publishing
 * (barriers, cache syncs, R = 1, TDAR write) and the frame length check are done by the ENET
 * driver.
 * Descriptors are in little-endian layout (ECR DBSWP = 1). Buffer bus addresses are uint32_t
 * values from the caller; the ring never converts them to or from pointers.
 * Not reentrant: one caller context (the stack scheduler on core 0).
 */
#ifndef BSP_ENET_RING_H
#define BSP_ENET_RING_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Enhanced transmit buffer descriptor (32 bytes, RM 23.6.14.2 Table 23-37, little-endian layout
 * with ECR DBSWP = 1: the RM halfword at offset +0 is the upper half of word 0, and so on):
 * word 0 length (offset 0) and status (offset 2), word 1 buffer bus address (offset 4), word 2
 * error field (offset 8) and control field (offset 0xA: INT, TS, PINS, IINS; always 0: no
 * interrupt, no time stamp, no checksum insertion), word 4 BDU (offset 0x12, bit 15), word 5 the
 * 1588 time stamp (offset 0x14, unused); words 3, 6, 7 and the halfword at offset 0x10 reserved.
 * The MAC writes back status (R cleared), error field, BDU and time stamp.
 */
typedef struct {
    uint16_t len;       /* offset 0x00: data length in bytes */
    uint16_t status;    /* offset 0x02: ENET_RING_BD_* bits */
    uint32_t buf;       /* offset 0x04: buffer bus address */
    uint16_t err;       /* offset 0x08: error field (bit 15 TXE: OR of UE, EE, FE, LCE, OE, TSE,
                           bits 13..8; valid on the descriptor with L) */
    uint16_t ctrl;      /* offset 0x0A: control field (INT, TS, PINS, IINS), always 0 */
    uint32_t res_0c;    /* offset 0x0C: reserved, 0 */
    uint16_t res_10;    /* offset 0x10: reserved, 0 */
    uint16_t bdu;       /* offset 0x12: bit 15 BDU, set when the MAC has written it back */
    uint32_t ts;        /* offset 0x14: 1588 time stamp (not requested) */
    uint32_t res_18;    /* offset 0x18: reserved, 0 */
    uint32_t res_1c;    /* offset 0x1C: reserved, 0 */
} enet_ring_bd_t;

/* TxBD status bits (offset 2). */
#define ENET_RING_BD_R      ((uint16_t)0x8000u)     /* ready: owned by the MAC */
#define ENET_RING_BD_W      ((uint16_t)0x2000u)     /* wrap: last descriptor of the ring */
#define ENET_RING_BD_L      ((uint16_t)0x0800u)     /* last buffer of the frame */
#define ENET_RING_BD_TC     ((uint16_t)0x0400u)     /* MAC appends the FCS */

/* Enhanced TxBD write-back bits (RM 23.6.14.2 Table 23-37): TXE in the error field (offset 8), BDU
 * at offset 0x12. */
#define ENET_RING_BD_TXE    ((uint16_t)0x8000u)     /* transmit error (OR of the error bits) */
#define ENET_RING_BD_BDU    ((uint16_t)0x8000u)     /* descriptor written back by the MAC */

/* EIR transmit event bits (RM 23.5.1). */
#define ENET_RING_EIR_TXF   ((uint32_t)1u << 27)
#define ENET_RING_EIR_TXB   ((uint32_t)1u << 26)
#define ENET_RING_EIR_EBERR ((uint32_t)1u << 22)
#define ENET_RING_EIR_LC    ((uint32_t)1u << 21)
#define ENET_RING_EIR_RL    ((uint32_t)1u << 20)
#define ENET_RING_EIR_UN    ((uint32_t)1u << 19)

/* TDAR TDAR bit (RM 23.5.3): 1 while the MAC has ready descriptors to process. */
#define ENET_RING_TDAR_ACTIVE ((uint32_t)1u << 24)

/* Transmit error flags returned by enet_ring_eir_decode(). */
#define ENET_RING_TXERR_UNDERRUN        0x1u
#define ENET_RING_TXERR_LATE_COLLISION  0x2u
#define ENET_RING_TXERR_RETRY_LIMIT     0x4u
#define ENET_RING_TXERR_BUS_ERROR       0x8u

/* Status codes. */
#define ENET_RING_RC_OK         ((int32_t)0)
#define ENET_RING_RC_BAD_ARG    ((int32_t)-1)   /* NULL pointer or ring size 0 */
#define ENET_RING_RC_FULL       ((int32_t)-2)   /* every descriptor submitted */

/* Ring state. Fields are private to enet_ring.c. */
typedef struct {
    volatile enet_ring_bd_t *desc;  /* descriptor array of size entries */
    uint32_t size;                  /* number of descriptors */
    uint32_t head;                  /* index of the next descriptor to prepare */
    uint32_t tail;                  /* index of the oldest submitted descriptor */
    uint32_t count;                 /* descriptors submitted and not yet reclaimed */
} enet_ring_t;

/*
 * Initialise the ring over desc[0..size-1]: every descriptor gets length 0, status 0 (W on the
 * last one), buffer bus address buf_bus[i] and every other field and reserved word 0; the ring is
 * empty.
 * Returns ENET_RING_RC_OK, or ENET_RING_RC_BAD_ARG (NULL pointer or size 0; nothing written).
 */
int32_t enet_ring_init(enet_ring_t *ring, volatile enet_ring_bd_t *desc,
                       const uint32_t *buf_bus, uint32_t size);

/*
 * Write 0 to every field and reserved word of descriptor bd but length, status and buffer address
 * (error and control field, BDU, time stamp, reserved words), in field order. The one list of
 * those fields: used by enet_ring_init(), enet_ring_release() and the start path
 * (enet_tx_start.c), which writes the status after it. Precondition: bd not NULL.
 */
void enet_ring_bd_clear(volatile enet_ring_bd_t *bd);

/* End mark test of descriptor bd (RM Table 23-37): true while R reads 1 (not yet sent, or being
 * sent) or BDU reads 0 (its last update by the MAC not done). Two reads, in no order that matters:
 * each bit only changes to the mark. Precondition: bd not NULL. */
/* Implements: LLR-ENET-094 */
static inline bool enet_ring_bd_unreleased(const volatile enet_ring_bd_t *bd)
{
    const uint16_t status = bd->status;
    const uint16_t bdu = bd->bdu;

    return ((status & ENET_RING_BD_R) != 0u) || ((bdu & ENET_RING_BD_BDU) == 0u);
}

/*
 * Prepare the next free descriptor for a frame of len bytes: length, BDU 0, status L, TC and W
 * (last descriptor only), R = 0. The descriptor counts as submitted. The caller copies the frame
 * into the descriptor's buffer and publishes it (R = 1), or cancels it with enet_ring_cancel(),
 * before the next call to the ring.
 * Preconditions: ring initialised by enet_ring_init(); len is a checked frame length (enet.c:
 * ENET_FRAME_MIN_BYTES..ENET_FRAME_MAX_BYTES, so it fits the 16-bit length field).
 * Returns ENET_RING_RC_OK with *index set, or ENET_RING_RC_FULL (nothing prepared, *index
 * unchanged).
 */
int32_t enet_ring_prepare(enet_ring_t *ring, uint32_t len, uint32_t *index);

/*
 * Cancel the last prepare, whose descriptor was not published (R = 0): the descriptor is free
 * again (length 0, status 0 or W on the last one), it is the next one to prepare, and the pending
 * count is one lower. Precondition: called right after a successful enet_ring_prepare(), with no
 * other ring call in between.
 */
void enet_ring_cancel(enet_ring_t *ring);

/*
 * Reclaim submitted descriptors in ring order, oldest first, while they carry the end mark
 * (enet_ring_bd_unreleased() false).
 * Precondition: ring initialised. Returns the number reclaimed by this call.
 */
uint32_t enet_ring_reclaim(enet_ring_t *ring);

/* Number of descriptors submitted and not yet reclaimed. Precondition: ring initialised. */
uint32_t enet_ring_pending(const enet_ring_t *ring);

/* Number of descriptors submitted and not yet reclaimed without the end mark
 * (enet_ring_bd_unreleased()); reads descriptor memory only. Precondition: ring initialised. */
uint32_t enet_ring_unreleased(const enet_ring_t *ring);

/*
 * Release every submitted descriptor after the MAC was disabled (ECR ETHEREN cleared resets the
 * MAC's descriptor pointer to TDSR): descriptors are reset as in enet_ring_init() (every field but
 * the buffer address 0, W on the last one) with their buffer addresses kept, the ring is empty.
 * Precondition: ring initialised.
 * Returns the number of descriptors released (submitted and not reclaimed).
 */
uint32_t enet_ring_release(enet_ring_t *ring);

/* Transmit error flags (ENET_RING_TXERR_*) for the EIR value eir; other EIR bits are ignored. */
uint32_t enet_ring_eir_decode(uint32_t eir);

/* EIR bits to clear by writing 1: the transmit event bits of eir (UN, LC, RL, EBERR, TXF, TXB). */
uint32_t enet_ring_eir_clear_mask(uint32_t eir);

/*
 * Lost TDAR write check (erratum ERR006358): true when descriptors are pending and the TDAR value
 * tdar read from the register has the TDAR bit clear. Precondition: ring initialised.
 */
bool enet_ring_rekick_needed(const enet_ring_t *ring, uint32_t tdar);

#endif /* BSP_ENET_RING_H */
