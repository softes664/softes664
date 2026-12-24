/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Start path of the netif binding of sabrelite-1port (module netif_1port_enet, part file;
 * netif_1port_enet_priv.h): the TX layout (netif_tx_layout(), once at start-up at the thread
 * level), the piece pointers (netif_tx_hdr(), netif_tx_body(), netif_tx_sn(), any level) and, at
 * the schedule level, netif_tx_start() (pool offsets of the pieces to enet_tx_start()) and
 * netif_tx_left() (enet_tx_left()). The place table and the stop mark are defined here; the stop
 * mark is written by netif_init() and netif_stop() (netif_1port_enet.c). Two levels (netif.h):
 * start and left may preempt netif_link() and netif_stop() at the thread level; while the stop mark
 * is set they answer NOT_READY after their argument checks without a driver call, so a start or
 * left either runs completely before the mark or finds the stop.
 * The layout places VL after VL from pool offset 0: the header and the sequence number piece of
 * network A, then the bodies, each piece in a slot of its size rounded up to
 * ENET_PIECE_ALIGN_BYTES. One table entry per VL gives every offset in constant time.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "netif.h"
#include "board_config.h"
#include "enet.h"
#include "mmu.h"
#include "netif_1port_enet_priv.h"

/* The start path pieces: header and frame length limits of netif.h and of the driver agree. */
#if (NETIF_HDR_BYTES != ENET_HDR_BYTES) || (ENET_SN_BYTES != 1u) \
    || ((NETIF_FRAME_MIN_BYTES - (NETIF_HDR_BYTES + ENET_SN_BYTES)) != ENET_BODY_MIN_BYTES) \
    || ((NETIF_FRAME_MAX_BYTES - (NETIF_HDR_BYTES + ENET_SN_BYTES)) != ENET_BODY_MAX_BYTES)
#error "netif_1port_enet_tx_start.c: NETIF_HDR_BYTES or the body limits differ from the driver's"
#endif

/* Body limits of netif.h and of the driver agree. */
#if (NETIF_BODY_MIN_BYTES != ENET_BODY_MIN_BYTES) || (NETIF_BODY_MAX_BYTES != ENET_BODY_MAX_BYTES)
#error "netif_1port_enet_tx_start.c: NETIF_BODY_*_BYTES and ENET_BODY_*_BYTES differ"
#endif

/* Piece slots of the TX layout: every piece offset a multiple of ENET_PIECE_ALIGN_BYTES (16; the
 * driver refuses others), a slot being its piece size rounded up to it. Header and sequence number
 * slots of network A at the base offset of the VL, the bodies after them. */
/* Implements: LLR-NETIF-116 */
#define HDR_SLOT_BYTES  16u     /* NETIF_HDR_BYTES rounded up to ENET_PIECE_ALIGN_BYTES */
#define SN_SLOT_BYTES   16u     /* ENET_SN_BYTES rounded up to ENET_PIECE_ALIGN_BYTES */
#define VL_HEAD_BYTES   32u     /* HDR_SLOT_BYTES + SN_SLOT_BYTES */

#if ((HDR_SLOT_BYTES % ENET_PIECE_ALIGN_BYTES) != 0u) || (HDR_SLOT_BYTES < NETIF_HDR_BYTES) \
    || (HDR_SLOT_BYTES >= (NETIF_HDR_BYTES + ENET_PIECE_ALIGN_BYTES)) \
    || ((SN_SLOT_BYTES % ENET_PIECE_ALIGN_BYTES) != 0u) || (SN_SLOT_BYTES < ENET_SN_BYTES) \
    || (SN_SLOT_BYTES >= (ENET_SN_BYTES + ENET_PIECE_ALIGN_BYTES)) \
    || (VL_HEAD_BYTES != (HDR_SLOT_BYTES + SN_SLOT_BYTES))
#error "netif_1port_enet_tx_start.c: HDR_SLOT_BYTES / SN_SLOT_BYTES are not the rounded piece sizes"
#endif

/* The smallest body slot of board_config.h (the capacities of the storage of core/ follow it): the
 * smallest body piece NETIF_BODY_MIN_BYTES rounded up to ENET_PIECE_ALIGN_BYTES, as body_stride()
 * rounds. */
#if ((ENET_BODY_SLOT_MIN_BYTES % ENET_PIECE_ALIGN_BYTES) != 0u) \
    || (ENET_BODY_SLOT_MIN_BYTES < NETIF_BODY_MIN_BYTES) \
    || (ENET_BODY_SLOT_MIN_BYTES >= (NETIF_BODY_MIN_BYTES + ENET_PIECE_ALIGN_BYTES))
#error "netif_1port_enet_tx_start.c: ENET_BODY_SLOT_MIN_BYTES is not the rounded smallest body"
#endif

/* Entries of the place table: the number of smallest needs of netif.h (one network, one body of
 * NETIF_BODY_MIN_BYTES) whose slots fit the TX pool, at least 1. A need takes at least these bytes,
 * so more VLs never fit and the table is never the limit. Two build constants, no division at run
 * time: 786432 / (32 + 48) = 9830. */
/* Implements: LLR-NETIF-116 */
#define MIN_PLACE_BYTES (VL_HEAD_BYTES + ENET_BODY_SLOT_MIN_BYTES)
#define PLACES \
    ((TX_POOL_BYTES / MIN_PLACE_BYTES) + ((TX_POOL_BYTES < MIN_PLACE_BYTES) ? 1u : 0u))

/* Place of one VL of the TX layout (pool offsets). */
typedef struct {
    uint32_t base;          /* header piece of network A; SN piece at base + HDR_SLOT_BYTES */
    uint32_t stride;        /* body slot bytes; body b at base + VL_HEAD_BYTES + b x stride */
    uint32_t bodies;        /* number of body pieces */
    uint32_t body_bytes;    /* size of each body piece */
    uint32_t networks;      /* networks of the VL (network A only on this board) */
} place_t;

/* TX layout: written once at the thread level by netif_tx_layout() at start-up, before the first
 * schedule arm (a call into another translation unit, after which the schedule level first runs),
 * place_count last; read at any level afterwards (single writer); place_count 0: no
 * layout. */
static place_t place[PLACES];
static volatile uint32_t place_count;

/* Stop mark of network A (netif_1port_enet_priv.h, LLR-NETIF-118), defined beside the place table
 * that the start path reads with it. */
volatile uint32_t netif_1port_enet_stop_mark;

/* ENET status code of the start path (enet_tx_start(), enet_tx_left()) to netif status code; any
 * other code gives NETIF_RC_HW_ERROR (named: ENET_RC_BUS_ERROR, the halt of the start path).
 * Constant time: a fixed table of eleven rows. */
/* Implements: LLR-NETIF-114 */
static int32_t map_start_rc(int32_t enet_rc)
{
    static const netif_1port_enet_rc_map_t start_map[] = {
        { ENET_RC_OK,                NETIF_RC_OK          },
        { ENET_RC_BAD_ARG,           NETIF_RC_BAD_ARG     },
        { ENET_RC_BAD_LEN,           NETIF_RC_BAD_LEN     },
        { ENET_RC_NOT_READY,         NETIF_RC_NOT_READY   },
        { ENET_RC_TX_HELD,           NETIF_RC_TX_HELD     },
        { ENET_RC_TX_FAILED,         NETIF_RC_TX_FAILED   },
        { ENET_RC_TX_NOT_TAKEN,      NETIF_RC_TX_NOT_TAKEN },
        { ENET_RC_TX_LATE,           NETIF_RC_TX_LATE     },
        { ENET_RC_DATA_SYNC_TIMEOUT, NETIF_RC_QUEUE_FULL  },
        { ENET_RC_TX_BUSY,           NETIF_RC_QUEUE_FULL  },
        { ENET_RC_BUS_ERROR,         NETIF_RC_HW_ERROR    },
    };
    const uint32_t count = (uint32_t)(sizeof(start_map) / sizeof(start_map[0]));

    return netif_1port_enet_map_lookup(start_map, count, enet_rc, NETIF_RC_HW_ERROR);
}

/* Place of the VL of a start (LLR-NETIF-036 BAD_ARG checks): frame, t_ref and dropped not NULL, a
 * TX layout, vl and body in it, net a network of vl, body_len not above body_bytes; else NULL. No
 * effect, constant time. */
/* Implements: LLR-NETIF-036, LLR-NETIF-113 */
static const place_t *start_place(netif_id_t net, const netif_tx_frame_t *frame,
                                  const uint32_t *t_ref, const uint32_t *dropped)
{
    const place_t *pl = NULL;

    if ((frame != NULL) && (t_ref != NULL) && (dropped != NULL) && (frame->vl < place_count)) {
        const place_t *v = &place[frame->vl];

        if ((frame->body < v->bodies) && (frame->body_len <= v->body_bytes)
            && ((v->networks & ((uint32_t)1u << net)) != 0u)) {
            pl = v;
        }
    }
    return pl;
}

/* Pool offset of body piece body of the place pl: base + VL_HEAD_BYTES + body x stride (body below
 * the bodies of a layout that fits TX_POOL_BYTES: no wrap). */
/* Implements: LLR-NETIF-116 */
static uint32_t body_offset(const place_t *pl, uint32_t body)
{
    return pl->base + VL_HEAD_BYTES + (body * pl->stride);
}

/* Checks in this sequence: network, the stop mark (NOT_READY without a driver call,
 * LLR-NETIF-118), then the driver's order (ready and transmit path, bus error halt (HW_ERROR: the
 * driver is then not ready, LLR-NETIF-023), then the state of the last started frame: not taken,
 * held, left). No wait, no state change but the halt's. */
/* Implements: LLR-NETIF-023, LLR-NETIF-037, LLR-NETIF-038, LLR-NETIF-039, LLR-NETIF-040,
 * LLR-NETIF-047, LLR-NETIF-113, LLR-NETIF-114, LLR-NETIF-118 */
int32_t netif_tx_left(netif_id_t net)
{
    int32_t rc = netif_1port_enet_net_check(net);

    if (rc == NETIF_RC_OK) {
        if (netif_1port_enet_stop_mark != 0u) {
            rc = NETIF_RC_NOT_READY;
        } else {
            rc = map_start_rc(enet_tx_left());
        }
    }
    return rc;
}

/* Checks in this sequence: network, the BAD_ARG checks of the frame against the TX layout (no
 * driver call), the length (BAD_LEN), the stop mark (NOT_READY, LLR-NETIF-118), then the driver's
 * order (ready and transmit path, bus error halt (HW_ERROR: the driver is then not ready,
 * LLR-NETIF-023), previous frame held, MAC still active after the previous frame (TX_BUSY),
 * then the bounded sync (DATA_SYNC_TIMEOUT): both "not taken at once", QUEUE_FULL; then late at the
 * start reference). *dropped 0 once the argument checks
 * passed, then the driver's report of a removed frame not taken. The driver writes *t_ref only for
 * a started frame and queues nothing. Constant time: one driver call, a fixed table. */
/* Implements: LLR-NETIF-023, LLR-NETIF-033, LLR-NETIF-034, LLR-NETIF-035, LLR-NETIF-036,
 * LLR-NETIF-039, LLR-NETIF-040, LLR-NETIF-047, LLR-NETIF-048, LLR-NETIF-049, LLR-NETIF-113,
 * LLR-NETIF-114, LLR-NETIF-116, LLR-NETIF-118 */
int32_t netif_tx_start(netif_id_t net, const netif_tx_frame_t *frame, uint32_t deadline,
                       uint32_t *t_ref, uint32_t *dropped)
{
    int32_t rc = netif_1port_enet_net_check(net);

    if (rc == NETIF_RC_OK) {
        const place_t *pl = start_place(net, frame, t_ref, dropped);

        if (pl == NULL) {
            rc = NETIF_RC_BAD_ARG;      /* driver not called, nothing written */
        } else {
            *dropped = 0u;
            if ((frame->body_len < NETIF_BODY_MIN_BYTES)
                || (frame->body_len > NETIF_BODY_MAX_BYTES)) {
                rc = NETIF_RC_BAD_LEN;
            } else if (netif_1port_enet_stop_mark != 0u) {
                rc = NETIF_RC_NOT_READY;    /* stopped or stopping: no driver call */
            } else {
                /* offsets within TX_POOL_BYTES: body < bodies of a layout that fits the pool */
                const uint32_t body_off = body_offset(pl, frame->body);
                const enet_tx_pieces_t pieces = {
                    .hdr_off = pl->base,
                    .body_off = body_off,
                    .body_len = frame->body_len,
                    .sn_off = pl->base + HDR_SLOT_BYTES
                };

                rc = map_start_rc(enet_tx_start(&pieces, deadline, t_ref, dropped));
            }
        }
    }
    return rc;
}

/* True when one VL need passes the argument checks of netif_tx_layout(): networks not 0, only
 * configured ones, bodies not 0 (a transmit VL has a transmit port and so a body), body_bytes in
 * NETIF_BODY_MIN_BYTES..NETIF_BODY_MAX_BYTES. */
/* Implements: LLR-NETIF-044 */
static bool need_ok(const netif_tx_vl_need_t *n)
{
    return (n->networks != 0u) && ((n->networks & ~NETIF_1PORT_ENET_CONFIGURED_NETS) == 0u) &&
           (n->bodies != 0u) && (n->body_bytes >= NETIF_BODY_MIN_BYTES) &&
           (n->body_bytes <= NETIF_BODY_MAX_BYTES);
}

/* Body slot bytes of a need that passed need_ok(): body_bytes rounded up to ENET_PIECE_ALIGN_BYTES
 * (a constant divisor; body_bytes at most NETIF_BODY_MAX_BYTES, no wrap). */
/* Implements: LLR-NETIF-116 */
static uint32_t body_stride(const netif_tx_vl_need_t *n)
{
    return ((n->body_bytes + (ENET_PIECE_ALIGN_BYTES - 1u)) / ENET_PIECE_ALIGN_BYTES)
           * ENET_PIECE_ALIGN_BYTES;
}

/* Argument checks of LLR-NETIF-044 (BAD_ARG): vls not NULL, vl_count not 0, every need below
 * vl_count and PLACES passes need_ok(); no need from PLACES on is read (such a vl_count never fits,
 * layout_fits()). No effect. */
/* Implements: LLR-NETIF-044 */
static bool layout_args_ok(const netif_tx_vl_need_t vls[], uint32_t vl_count)
{
    bool ok = (vls != NULL) && (vl_count != 0u);
    uint32_t v;

    for (v = 0u; ok && (v < vl_count) && (v < PLACES); v++) {
        ok = need_ok(&vls[v]);
    }
    return ok;
}

/* Bytes of the place of one VL in 64 bits: VL_HEAD_BYTES + bodies x stride (a 64-bit product of
 * 32-bit values), at most 32 + (2^32 - 1) x 1504. */
/* Implements: LLR-NETIF-043, LLR-NETIF-116 */
static uint64_t vl_place_bytes(const netif_tx_vl_need_t *need)
{
    return (uint64_t)VL_HEAD_BYTES + ((uint64_t)need->bodies * (uint64_t)body_stride(need));
}

/* End of the last slot of the layout of vls[0..count - 1] placed from offset 0, in 64 bits: at
 * most PLACES places of vl_place_bytes(), each below 2^43 (PLACES at most 2^20 / 80: the TX pool
 * lies in the 1 MB DMA region), so below 2^64. */
/* Implements: LLR-NETIF-043, LLR-NETIF-116 */
static uint64_t layout_end(const netif_tx_vl_need_t vls[], uint32_t count)
{
    uint64_t end = 0u;
    uint32_t v;

    for (v = 0u; v < count; v++) {
        end += vl_place_bytes(&vls[v]);
    }
    return end;
}

/* The layout of vls[0..vl_count - 1] fits: vl_count at most PLACES (more than PLACES smallest needs
 * never fit; checked first, so no need from PLACES on is read) and its last slot ends within
 * TX_POOL_BYTES. No effect. */
/* Implements: LLR-NETIF-043, LLR-NETIF-044, LLR-NETIF-116 */
static bool layout_fits(const netif_tx_vl_need_t vls[], uint32_t vl_count)
{
    return (vl_count <= PLACES) && (layout_end(vls, vl_count) <= (uint64_t)TX_POOL_BYTES);
}

/* Checks in this sequence: arguments (BAD_ARG), a layout already placed (NOT_READY), then the
 * fit in the place table and TX_POOL_BYTES (NO_MEMORY), each without any effect; then the place
 * table, VL after VL from offset 0, place_count last. Thread level, once at start-up. */
/* Implements: LLR-NETIF-043, LLR-NETIF-044, LLR-NETIF-116 */
int32_t netif_tx_layout(const netif_tx_vl_need_t *vls, uint32_t vl_count)
{
    int32_t rc = NETIF_RC_OK;

    if (!layout_args_ok(vls, vl_count)) {
        rc = NETIF_RC_BAD_ARG;
    } else if (place_count != 0u) {
        rc = NETIF_RC_NOT_READY;                /* one layout per board reset */
    } else if (!layout_fits(vls, vl_count)) {
        rc = NETIF_RC_NO_MEMORY;
    } else {
        uint32_t off = 0u;                      /* fits TX_POOL_BYTES: no wrap below */
        uint32_t v;

        for (v = 0u; v < vl_count; v++) {
            place[v].base = off;
            place[v].stride = body_stride(&vls[v]);
            place[v].bodies = vls[v].bodies;
            place[v].body_bytes = vls[v].body_bytes;
            place[v].networks = vls[v].networks;
            off += (uint32_t)vl_place_bytes(&vls[v]);
        }
        place_count = vl_count;
    }
    return rc;
}

/* Place of (vl, net) for the header and SN pointers: NULL when there is no such VL or net is not a
 * network of it. No effect. */
/* Implements: LLR-NETIF-045, LLR-NETIF-117 */
static const place_t *piece_place(uint32_t vl, netif_id_t net)
{
    const place_t *pl = NULL;

    if ((vl < place_count) && (net < NETIF_COUNT)
        && ((place[vl].networks & ((uint32_t)1u << net)) != 0u)) {
        pl = &place[vl];
    }
    return pl;
}

/* Header piece of (vl, net): mmu_tx_pool at its base offset (array indexing, no integer-to-pointer
 * conversion). Constant time, any level. */
/* Implements: LLR-NETIF-045, LLR-NETIF-117 */
uint8_t *netif_tx_hdr(uint32_t vl, netif_id_t net)
{
    const place_t *pl = piece_place(vl, net);

    return (pl != NULL) ? &mmu_tx_pool[pl->base] : NULL;
}

/* Sequence number piece of (vl, net): mmu_tx_pool at base + HDR_SLOT_BYTES. */
/* Implements: LLR-NETIF-045, LLR-NETIF-117 */
uint8_t *netif_tx_sn(uint32_t vl, netif_id_t net)
{
    const place_t *pl = piece_place(vl, net);

    return (pl != NULL) ? &mmu_tx_pool[pl->base + HDR_SLOT_BYTES] : NULL;
}

/* Body piece body of vl: mmu_tx_pool at its offset (within the pool: the layout fits it). */
/* Implements: LLR-NETIF-045, LLR-NETIF-117 */
uint8_t *netif_tx_body(uint32_t vl, uint32_t body)
{
    uint8_t *p = NULL;

    if ((vl < place_count) && (body < place[vl].bodies)) {
        p = &mmu_tx_pool[body_offset(&place[vl], body)];
    }
    return p;
}
