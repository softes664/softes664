/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
#ifndef CORE_ES_TXPORT_PRIV_H
#define CORE_ES_TXPORT_PRIV_H

/*
 * Internal header of the transmit port write and frame memory (module es_txport, split over
 * es_txport.c, es_txport_write.c and es_txport_sent.c): the constants of the frames and rings, the
 * state the part files share and the helpers both levels use. Included only by these files. Public
 * interface: es_txport.h. Levels, bodies, rings and shared words: es_txport.c.
 */
#include <stdbool.h>
#include <stdint.h>
#include "es_config.h"
#include "es_storage.h"
#include "es_txport.h"
#include "netif.h"

/* Kind of a port record for the transmit write. */
enum {
    ES_TXPORT_KIND_NONE      = 0,        /* not a transmit sampling or queuing port: a receive
                                            port, or a SAP port (rule 0x199 keeps transmit SAP
                                            ports out of a passed table until transmission
                                            through SAP ports is implemented) */
    ES_TXPORT_KIND_SAMPLING  = 1,        /* transmit sampling port */
    ES_TXPORT_KIND_QUEUING   = 2         /* transmit queuing port */
};

#define ES_TXPORT_UDP_HDR        8u      /* UDP header bytes */
#define ES_TXPORT_ONE_FRAME_OVER 47u     /* one frame: m <= lmax - 47 */
#define ES_TXPORT_FRAG_OVER      39u     /* fragment payload F = (lmax - 39) rounded down to 8 */
#define ES_TXPORT_MF             0x2000u /* IPv4 flags: more fragments */

#define ES_TXPORT_BODY_MASK  0x7u        /* body of the port in pub */
#define ES_TXPORT_FRAG_MASK  0x7u        /* fragment payload: low bits cleared to a multiple of 8 */
#define ES_TXPORT_MSG_FRAMES 342u        /* most frames of a message: 8192 bytes, F 24 */

/* IPv4 header (ARINC 664 P7-1 3.4.1.4, 3.4.1.5): byte offsets both levels read. */
#define ES_TXPORT_OFF_TOTAL  2u          /* total length, 16 bits */
#define ES_TXPORT_OFF_FRAG   6u          /* flags and fragment offset, 16 bits */

/*
 * State shared by the part files (es_txport.c holds the rest of the start-up state). The arrays of
 * the storage of the board (es_storage.h), taken by es_txport_init() and constant afterwards.
 * es_txport_tx_port[i].appended - consumed: the messages a queuing port holds (one order element
 * each); for a sampling port 1 while it has a place in its sub-VL, else 0. appended - begun: the
 * messages of a queuing port not started (begun of a sampling port stays 0). Every index is checked
 * against the counts below, which are 0 without a passed table: the pointers are then not used.
 * Definitions: the arrays, the counts and taken in es_txport_sent.c, the part of the schedule level
 * (its accesses keep one base address); the IPv4 identification and the header values in
 * es_txport_write.c, the part that writes the headers. es_txport_init() writes them all.
 */
extern es_txport_port_t *es_txport_tx_port;     /* index port record */
extern es_txport_sub_t *es_txport_tx_sub;       /* index sub-VL slot: vl_index x 4 + sub_vl */
extern volatile uint16_t *es_txport_order_ring;
extern uint16_t *es_txport_place_ring;
extern volatile uint16_t *es_txport_use_ring;
extern uint32_t *es_txport_body_id0;            /* body id of body 0 of each layout VL */

/* Counts of the table, constant after es_txport_init(). */
extern uint32_t es_txport_port_count;
extern uint32_t es_txport_vl_count;

extern volatile uint32_t es_txport_taken[NETIF_COUNT];  /* body id taken per network */
extern uint16_t es_txport_ip_id;                 /* IPv4 identification of the next message */
extern uint16_t es_txport_hdr_user_id;           /* header values of the table */
extern uint8_t es_txport_hdr_tos;
extern uint8_t es_txport_hdr_ttl;

/* Fragment payload F of a VL: (lmax - 39) rounded down to a multiple of 8. */
/* Implements: LLR-TX-047, LLR-TX-048 */
static inline uint32_t es_txport_frag_bytes(uint32_t lmax)
{
    return (lmax - ES_TXPORT_FRAG_OVER) & ~ES_TXPORT_FRAG_MASK;
}

/* frames(m, v): 1 when m <= lmax - 47, else the number of F-byte parts of the m + 8 bytes of UDP
 * header and message, counted by subtraction (at most 342 steps for m <= 8192, F >= 24). */
/* Implements: LLR-TX-048 */
static inline uint32_t es_txport_frames_of(uint32_t m, uint32_t lmax)
{
    uint32_t n = 1u;

    if (m > (lmax - ES_TXPORT_ONE_FRAME_OVER)) {
        uint32_t f = es_txport_frag_bytes(lmax);
        uint32_t rem = m + ES_TXPORT_UDP_HDR;

        n = 0u;
        while ((rem > 0u) && (n < ES_TXPORT_MSG_FRAMES)) {
            rem = (rem > f) ? (rem - f) : 0u;
            n++;
        }
    }
    return n;
}

/* Next position of a ring of cap elements (wrap by comparison, no division). */
/* Implements: LLR-TX-031, LLR-TX-032 */
static inline uint32_t es_txport_ring_next(uint32_t pos, uint32_t cap)
{
    uint32_t n = pos + 1u;

    return (n >= cap) ? 0u : n;
}

/* Body body of port i (port body run of its layout VL). */
/* Implements: LLR-TX-032 */
static inline uint8_t *es_txport_body_ptr(uint32_t i, uint32_t body)
{
    return netif_tx_body(es_txport_tx_port[i].lv, es_txport_tx_port[i].body0 + body);
}

/* Body id (es_txport_frame_t) of body body of port i. */
/* Implements: LLR-TX-031, LLR-TX-032 */
static inline uint32_t es_txport_body_id_of(uint32_t i, uint32_t body)
{
    return es_txport_body_id0[es_txport_tx_port[i].lv] + es_txport_tx_port[i].body0 + body;
}

#endif /* CORE_ES_TXPORT_PRIV_H */
