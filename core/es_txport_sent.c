/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Transmit port write and frame memory of the TX core, module es_txport, schedule level part
 * (es_txport_priv.h): the frame calls of es_tx at the schedule level (L1): the ready frame of a
 * sub-VL, the message in flight, the sent mark, the bodies taken by a network (LLR-TX-031 to
 * LLR-TX-037). Constant time, no loop over the table. Defines the state the parts share but the
 * IPv4 identification and the header values (es_txport_priv.h).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "es_byteorder.h"
#include "es_storage.h"
#include "es_txport.h"
#include "es_txport_priv.h"
#include "netif.h"

#define TXP_FRAG_OFF_MASK  0x1FFFu       /* IPv4 fragment offset in the flags and offset field */
#define TXP_NO_SLOT    0xFFFFFFFFu       /* no sub-VL slot */
#define TXP_NO_PORT    0xFFFFFFFFu       /* no port presented */
#define TXP_HALF_RANGE 0x80000000u       /* a 32-bit count difference at or above it is negative */

es_txport_port_t *es_txport_tx_port;
es_txport_sub_t *es_txport_tx_sub;
volatile uint16_t *es_txport_order_ring;
uint16_t *es_txport_place_ring;
volatile uint16_t *es_txport_use_ring;
uint32_t *es_txport_body_id0;
uint32_t es_txport_port_count;
uint32_t es_txport_vl_count;
volatile uint32_t es_txport_taken[NETIF_COUNT];

/* ------------------------------------------------------------------ schedule level */

/* Sub-VL slot of (vl_index, sub_vl), TXP_NO_SLOT when out of range. */
/* Implements: LLR-TX-031 */
static uint32_t slot_of(uint32_t vl_index, uint32_t sub_vl)
{
    uint32_t s = TXP_NO_SLOT;

    if ((vl_index < es_txport_vl_count) && (sub_vl < ES_CFG_SUB_VL_MAX)) {
        s = (vl_index * ES_CFG_SUB_VL_MAX) + sub_vl;
    }
    return s;
}

/* The port presented by sub-VL s: the head of the place ring when the order head is not before it,
 * else the order head; *placed tells which; TXP_NO_PORT when none or s is TXP_NO_SLOT. */
/* Implements: LLR-TX-031 */
static uint32_t head_port(uint32_t s, bool *placed)
{
    uint32_t port = TXP_NO_PORT;

    *placed = false;
    if (s != TXP_NO_SLOT) {
        uint32_t trc = es_txport_tx_sub[s].trc;
        uint32_t twc = es_txport_tx_sub[s].twc;
        bool tokens = (twc != trc);
        bool place_first = false;
        uint32_t phead = TXP_NO_PORT;

        if (es_txport_tx_sub[s].pcount > 0u) {
            phead = es_txport_place_ring[es_txport_tx_sub[s].pbase + es_txport_tx_sub[s].phead];
            place_first = (!tokens) || ((trc - es_txport_tx_port[phead].stamp) < TXP_HALF_RANGE);
        }
        if (place_first) {
            port = phead;
            *placed = true;
        } else if (tokens) {
            port = es_txport_order_ring[es_txport_tx_sub[s].obase + es_txport_tx_sub[s].tri];
        } else {
            /* no port presented: port stays TXP_NO_PORT */
        }
    }
    return port;
}

/* Body of port i presented now (sampling: pub, queuing: at ri). */
/* Implements: LLR-TX-031 */
static uint32_t head_body(uint32_t i)
{
    uint32_t body;

    if (es_txport_tx_port[i].kind == (uint8_t)ES_TXPORT_KIND_QUEUING) {
        body = es_txport_use_ring[es_txport_tx_port[i].use0 + es_txport_tx_port[i].ri];
    } else {
        body = es_txport_tx_port[i].pub & ES_TXPORT_BODY_MASK;
    }
    return body;
}

/* Implements: LLR-TX-031, LLR-TX-035 */
bool es_txport_ready(uint32_t vl_index, uint32_t sub_vl, es_txport_frame_t *frame)
{
    uint32_t s = slot_of(vl_index, sub_vl);
    bool placed = false;
    uint32_t i = TXP_NO_PORT;
    bool ready = false;

    if (frame != NULL) {
        i = head_port(s, &placed);
    }
    if (i != TXP_NO_PORT) {
        uint32_t pub = es_txport_tx_port[i].pub;

        ready = (es_txport_tx_port[i].kind == (uint8_t)ES_TXPORT_KIND_QUEUING) || (pub != 0u);
    }
    if (ready) {
        uint32_t body = head_body(i);
        const uint8_t *b = es_txport_body_ptr(i, body);

        if (b != NULL) {
            uint32_t total = es_be_u16(&b[ES_TXPORT_OFF_TOTAL]);

            frame->frame.vl = es_txport_tx_port[i].lv;
            frame->frame.body = es_txport_tx_port[i].body0 + body;
            frame->frame.body_len = (total < NETIF_BODY_MIN_BYTES)
                                        ? NETIF_BODY_MIN_BYTES
                                        : total;
            frame->body_id = es_txport_body_id_of(i, body);
        } else {
            ready = false;
        }
    }
    return ready;
}

/* The frame at the head of queuing port i is not the first fragment of its message. */
/* Implements: LLR-TX-037 */
static bool later_fragment(uint32_t i)
{
    const uint8_t *b = es_txport_body_ptr(i, head_body(i));

    return (b != NULL) && ((es_be_u16(&b[ES_TXPORT_OFF_FRAG]) & TXP_FRAG_OFF_MASK) != 0u);
}

/* Implements: LLR-TX-037 */
void es_txport_flight(uint32_t vl_index, uint32_t sub_vl, bool in_flight)
{
    uint32_t s = slot_of(vl_index, sub_vl);
    bool placed = false;
    uint32_t i = head_port(s, &placed);

    if ((i != TXP_NO_PORT) && (es_txport_tx_port[i].kind == (uint8_t)ES_TXPORT_KIND_QUEUING)) {
        bool started = in_flight;

        if (!started) {
            started = later_fragment(i);
        }
        es_txport_tx_port[i].begun = es_txport_tx_port[i].consumed + (started ? 1u : 0u);
    }
}

/* Take the order head of sub-VL s. */
/* Implements: LLR-TX-031 */
static void order_pop(uint32_t s)
{
    es_txport_tx_sub[s].tri =
        es_txport_ring_next(es_txport_tx_sub[s].tri, es_txport_tx_sub[s].ocap);
    es_txport_tx_sub[s].trc = es_txport_tx_sub[s].trc + 1u;
}

/* Sampling port i of sub-VL s, just taken from its ring, to the tail of the place ring, stamped
 * with the count of order elements published now. */
/* Implements: LLR-TX-031, LLR-TX-035 */
static void place_again(uint32_t s, uint32_t i)
{
    uint32_t tail = es_txport_tx_sub[s].phead + es_txport_tx_sub[s].pcount;

    if (tail >= es_txport_tx_sub[s].pcap) {
        tail -= es_txport_tx_sub[s].pcap;
    }
    es_txport_place_ring[es_txport_tx_sub[s].pbase + tail] = (uint16_t)i;
    es_txport_tx_port[i].stamp = es_txport_tx_sub[s].twc;
    es_txport_tx_sub[s].pcount++;
}

/* Sent mark of sampling port i of sub-VL s, just taken from its ring, for the frame with body
 * body_id: placed again when written since (another body published), else the port leaves the
 * sub-VL and its published message is marked sent. */
/* Implements: LLR-TX-031, LLR-TX-035 */
static void sampling_sent(uint32_t s, uint32_t i, uint32_t body_id)
{
    uint32_t pub = es_txport_tx_port[i].pub;

    if (es_txport_body_id_of(i, pub & ES_TXPORT_BODY_MASK) != body_id) {
        place_again(s, i);
    } else {
        es_txport_tx_port[i].consumed = es_txport_tx_port[i].consumed + 1u;
        es_txport_tx_port[i].sent = pub;
    }
}

/* Sent mark of the first frame of queuing port i, the order head of sub-VL s: with its last frame
 * the message leaves the port and the sub-VL; begun, one above consumed since its first start,
 * keeps its value. */
/* Implements: LLR-TX-031, LLR-TX-037 */
static void queuing_sent(uint32_t s, uint32_t i)
{
    const uint8_t *b = es_txport_body_ptr(i, head_body(i));
    bool last = (b == NULL) || ((es_be_u16(&b[ES_TXPORT_OFF_FRAG]) & ES_TXPORT_MF) == 0u);

    es_txport_tx_port[i].ri = es_txport_ring_next(es_txport_tx_port[i].ri, es_txport_tx_port[i].nb);
    es_txport_tx_port[i].rframes = es_txport_tx_port[i].rframes + 1u;
    if (last) {
        uint32_t consumed = es_txport_tx_port[i].consumed + 1u;

        es_txport_tx_port[i].consumed = consumed;
        es_txport_tx_port[i].begun = consumed;
        order_pop(s);
    }
}

/* Implements: LLR-TX-031, LLR-TX-035, LLR-TX-037 */
void es_txport_sent(uint32_t vl_index, uint32_t sub_vl, uint32_t body_id)
{
    uint32_t s = slot_of(vl_index, sub_vl);
    bool placed = false;
    uint32_t i = head_port(s, &placed);

    if (i == TXP_NO_PORT) {
        /* nothing ready */
    } else if (placed) {
        es_txport_tx_sub[s].phead =
            es_txport_ring_next(es_txport_tx_sub[s].phead, es_txport_tx_sub[s].pcap);
        es_txport_tx_sub[s].pcount--;
        sampling_sent(s, i, body_id);
    } else if (es_txport_tx_port[i].kind == (uint8_t)ES_TXPORT_KIND_QUEUING) {
        queuing_sent(s, i);
    } else {
        order_pop(s);
        sampling_sent(s, i, body_id);
    }
}

/* Implements: LLR-TX-032 */
void es_txport_take(netif_id_t net, uint32_t body_id)
{
    if (net < NETIF_COUNT) {
        es_txport_taken[net] = body_id;
    }
}

/* Implements: LLR-TX-032 */
void es_txport_release(netif_id_t net)
{
    if (net < NETIF_COUNT) {
        es_txport_taken[net] = ES_TXPORT_NONE;
    }
}
