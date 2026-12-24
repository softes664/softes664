/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Transmit port write and frame memory of the TX core, module es_txport, write part
 * (es_txport_priv.h): the port write es_txport_write() at the thread level (L3): IPv4 and UDP
 * headers, checksum, fragments, padding, the bodies of a sampling and of a queuing port and their
 * publication (LLR-TX-032 to LLR-TX-049). The schedule level (es_txport_sent.c) may preempt it at
 * any point: a message is built complete in free bodies and becomes ready by one 32-bit store after
 * board_publish_barrier(). Shared words: es_txport.c. No runtime division.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "es_byteorder.h"
#include "es_config.h"
#include "es_storage.h"
#include "es_txport.h"
#include "es_txport_priv.h"
#include "netif.h"

#define TXP_IP_HDR     20u               /* IPv4 header bytes (no options) */
#define TXP_GEN_SHIFT  3u                /* pub: (generation << 3) | body of the port (0..3) */
#define TXP_GEN_STEPS  3u                /* generation steps: skip 0 and the value marked sent */
#define TXP_FRAG_SHIFT 3u                /* IPv4 fragment offset field: units of 8 bytes */
#define TXP_PROTO_UDP  17u               /* IPv4 protocol: UDP */
#define TXP_GEN_MASK   0x1FFFFFFFu       /* generation in pub: 32 - TXP_GEN_SHIFT bits */
#define TXP_WORD_MASK  0xFFFFu           /* checksum: low 16 bits of the sum */
#define TXP_WORD_BITS  16u               /* checksum: carry fold shift */

/* IPv4 header (ARINC 664 P7-1 3.4.1.4, 3.4.1.5): byte offsets and values (total length and
 * flags and fragment offset: es_txport_priv.h). */
#define TXP_VER_IHL       0x45u          /* version 4, header length 5 words */
#define TXP_ADDR_UNICAST  10u            /* first byte of a unicast address (10.x.x.x) */
#define TXP_ADDR_MCAST    224u           /* first two bytes of a multicast address (224.224) */
#define TXP_OFF_VER_IHL   0u
#define TXP_OFF_TOS       1u
#define TXP_OFF_ID        4u             /* identification, 16 bits */
#define TXP_OFF_TTL       8u
#define TXP_OFF_PROTO     9u
#define TXP_OFF_CSUM      10u            /* header checksum, 16 bits */
#define TXP_OFF_SRC       12u            /* source address: 10, user id (16 bits), partition */
#define TXP_OFF_SRC_USER  13u
#define TXP_OFF_SRC_PART  15u
#define TXP_OFF_DST       16u            /* destination address, first byte */
#define TXP_OFF_DST_USER  17u            /* unicast: user id, 16 bits */
#define TXP_OFF_DST_PART  19u            /* unicast: partition */
#define TXP_OFF_DST_MC2   17u            /* multicast: second byte 224 */
#define TXP_OFF_DST_VL    18u            /* multicast: VL id, 16 bits */
/* UDP header in frame 0, after the IPv4 header: byte offsets of 16-bit fields. */
#define TXP_OFF_UDP_SRC   20u
#define TXP_OFF_UDP_DST   22u
#define TXP_OFF_UDP_LEN   24u
#define TXP_OFF_UDP_CSUM  26u

uint16_t es_txport_ip_id;
uint16_t es_txport_hdr_user_id;
uint8_t es_txport_hdr_tos;
uint8_t es_txport_hdr_ttl;

/* ------------------------------------------------------------------ port write */

/* IPv4 header checksum: ones' complement of the ones' complement sum of the 10 header words with
 * the checksum field 0 (written as 0 before). */
/* Implements: LLR-TX-043 */
static uint16_t ip_checksum(const uint8_t *h)
{
    uint32_t sum = 0u;
    uint32_t i;

    for (i = 0u; i < TXP_IP_HDR; i += 2u) {
        sum += (uint32_t)es_be_u16(&h[i]);
    }
    sum = (sum & TXP_WORD_MASK) + (sum >> TXP_WORD_BITS);
    sum = (sum & TXP_WORD_MASK) + (sum >> TXP_WORD_BITS);
    return (uint16_t)(~sum & TXP_WORD_MASK);
}

/* IPv4 header of a frame of port p on VL vl: total length, flags and fragment offset field. */
/* Implements: LLR-TX-042, LLR-TX-043, LLR-TX-044, LLR-TX-045 */
static void ip_header(uint8_t *h, const es_cfg_port_t *p, const es_cfg_vl_t *vl, uint32_t total,
                      uint32_t frag)
{
    h[TXP_OFF_VER_IHL] = TXP_VER_IHL;
    h[TXP_OFF_TOS] = es_txport_hdr_tos;
    es_be_put_u16(&h[ES_TXPORT_OFF_TOTAL], (uint16_t)total);
    es_be_put_u16(&h[TXP_OFF_ID], es_txport_ip_id);
    es_be_put_u16(&h[ES_TXPORT_OFF_FRAG], (uint16_t)frag);
    h[TXP_OFF_TTL] = es_txport_hdr_ttl;
    h[TXP_OFF_PROTO] = (uint8_t)TXP_PROTO_UDP;
    es_be_put_u16(&h[TXP_OFF_CSUM], 0u);
    h[TXP_OFF_SRC] = TXP_ADDR_UNICAST;
    es_be_put_u16(&h[TXP_OFF_SRC_USER], es_txport_hdr_user_id);
    h[TXP_OFF_SRC_PART] = p->partition;
    if (p->dst_kind == (uint8_t)ES_CFG_DST_UNICAST) {
        h[TXP_OFF_DST] = TXP_ADDR_UNICAST;
        es_be_put_u16(&h[TXP_OFF_DST_USER], p->dst_user_id);
        h[TXP_OFF_DST_PART] = p->dst_partition;
    } else {
        h[TXP_OFF_DST] = TXP_ADDR_MCAST;
        h[TXP_OFF_DST_MC2] = TXP_ADDR_MCAST;
        es_be_put_u16(&h[TXP_OFF_DST_VL], vl->vl_id);
    }
    es_be_put_u16(&h[TXP_OFF_CSUM], ip_checksum(h));
}

/* Message of a write (write_sampling(), write_queuing() fill it once): what every frame of the
 * message is built from. */
typedef struct {
    const es_cfg_port_t *port;          /* port record of the write */
    const es_cfg_vl_t *vl;              /* VL record of the port */
    const uint8_t *data;                /* the message */
    uint32_t m;                         /* message length in bytes */
    uint32_t f;                         /* frame payload: m + 8 for a one-frame message, else F */
} msg_ctx_t;

/* Build frame k of the message msg (offset k x f in the m + 8 bytes of UDP header and message; f =
 * m + 8 for a one-frame message, last = the frame is the last) into body b: IPv4 header, the UDP
 * header in frame 0, its part of the message, zero padding to 45 bytes. */
/* Implements: LLR-TX-041, LLR-TX-042, LLR-TX-046, LLR-TX-047 */
static void build_frame(uint8_t *b, const msg_ctx_t *msg, uint32_t k)
{
    const es_cfg_port_t *const p = msg->port;
    const uint8_t *const data = msg->data;
    const uint32_t f = msg->f;
    uint32_t off = k * f;
    uint32_t stream = msg->m + ES_TXPORT_UDP_HDR;
    uint32_t count = ((stream - off) > f) ? f : (stream - off);
    uint32_t frag = (off >> TXP_FRAG_SHIFT)
                    | (((off + count) < stream) ? ES_TXPORT_MF : 0u);
    uint32_t pos = TXP_IP_HDR;
    uint32_t i;

    ip_header(b, p, msg->vl, TXP_IP_HDR + count, frag);
    if (k == 0u) {
        es_be_put_u16(&b[TXP_OFF_UDP_SRC], p->src_udp);
        es_be_put_u16(&b[TXP_OFF_UDP_DST], p->dst_udp);
        es_be_put_u16(&b[TXP_OFF_UDP_LEN], (uint16_t)stream);
        es_be_put_u16(&b[TXP_OFF_UDP_CSUM], 0u);
        pos += ES_TXPORT_UDP_HDR;
        count -= ES_TXPORT_UDP_HDR;
        off = 0u;
    } else {
        off -= ES_TXPORT_UDP_HDR;
    }
    for (i = 0u; i < count; i++) {
        b[pos + i] = data[off + i];
    }
    for (i = pos + count; i < NETIF_BODY_MIN_BYTES; i++) {
        b[i] = 0u;
    }
}

/* Body of port i marked taken by a network. */
/* Implements: LLR-TX-032 */
static bool body_taken(uint32_t i, uint32_t body)
{
    uint32_t gid = es_txport_body_id_of(i, body);
    bool t = false;
    uint32_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        if (es_txport_taken[n] == gid) {
            t = true;
        }
    }
    return t;
}

/* Put an order element of port i into its sub-VL ring (not yet published). */
/* Implements: LLR-TX-031, LLR-TX-033 */
static void order_put(uint32_t i)
{
    uint32_t s = es_txport_tx_port[i].slot;

    es_txport_order_ring[es_txport_tx_sub[s].obase + es_txport_tx_sub[s].twi] = (uint16_t)i;
    es_txport_tx_sub[s].twi =
        es_txport_ring_next(es_txport_tx_sub[s].twi, es_txport_tx_sub[s].ocap);
    es_txport_tx_port[i].appended++;
}

/* Publish the element put last into the order ring of port i's sub-VL: one store of its count. */
/* Implements: LLR-TX-031, LLR-TX-033 */
static void order_publish(uint32_t i)
{
    uint32_t s = es_txport_tx_port[i].slot;

    es_txport_tx_sub[s].twc = es_txport_tx_sub[s].twc + 1u;
}

/* Free body of sampling port i for a new message: neither the published one (old) nor one marked
 * taken by a network. The port has nets + 2 bodies; at most nets are taken and one is published,
 * so the loop always finds a free body and the start value tx_port[i].nb is never used. */
/* Implements: LLR-TX-032, LLR-TX-034 */
static uint32_t sampling_body(uint32_t i, uint32_t old)
{
    uint32_t body = es_txport_tx_port[i].nb;
    uint32_t b;

    for (b = es_txport_tx_port[i].nb; b > 0u; b--) {
        bool used = (old != 0u) && ((b - 1u) == (old & ES_TXPORT_BODY_MASK));

        if ((!used) && (!body_taken(i, b - 1u))) {
            body = b - 1u;
        }
    }
    return body;
}

/* Published word of body of sampling port i: the next generation, skipping 0 (no message) and
 * the value marked sent (at most 3 steps). */
/* Implements: LLR-TX-033, LLR-TX-034 */
static uint32_t sampling_pub(uint32_t i, uint32_t body, uint32_t sent)
{
    uint32_t pub = 0u;
    uint32_t b;

    for (b = 0u; b < TXP_GEN_STEPS; b++) {
        if ((pub == 0u) || (pub == sent)) {
            es_txport_tx_port[i].gen = (es_txport_tx_port[i].gen + 1u) & TXP_GEN_MASK;
            pub = (es_txport_tx_port[i].gen == 0u)
                      ? 0u
                      : ((es_txport_tx_port[i].gen << TXP_GEN_SHIFT) | body);
        }
    }
    return pub;
}

/* Order element of sampling port i after the publication of pub: when the port has no place in its
 * sub-VL and pub is not marked sent. consumed is read before sent: in the other order a sent mark
 * of the new message between the two reads would be missed and the element would send it twice. */
/* Implements: LLR-TX-033, LLR-TX-034, LLR-TX-035 */
static void sampling_order(uint32_t i, uint32_t pub)
{
    uint32_t consumed = es_txport_tx_port[i].consumed;
    uint32_t sent = es_txport_tx_port[i].sent;

    if ((es_txport_tx_port[i].appended == consumed) && (sent != pub)) {
        order_put(i);
        order_publish(i);
    }
}

/* Sampling write (LLR-TX-034): one frame into a free body, published by the store of pub; a port
 * that still has its place in the sub-VL keeps it. */
/* Implements: LLR-TX-032, LLR-TX-033, LLR-TX-034, LLR-TX-035, LLR-TX-041, LLR-TX-045 */
static void write_sampling(uint32_t i, const es_cfg_port_t *p, const es_cfg_vl_t *vl,
                           const uint8_t *data, uint32_t len)
{
    uint32_t old = es_txport_tx_port[i].pub;
    uint32_t sent = es_txport_tx_port[i].sent;
    uint32_t body = sampling_body(i, old);
    const msg_ctx_t msg = { p, vl, data, len, len + ES_TXPORT_UDP_HDR };
    uint32_t pub;

    build_frame(es_txport_body_ptr(i, body), &msg, 0u);
    es_txport_ip_id++;
    pub = sampling_pub(i, body, sent);
    board_publish_barrier();
    es_txport_tx_port[i].pub = pub;
    sampling_order(i, pub);
}

/* Use position c of the use ring of queuing port i for a new frame: when its body is taken, swap
 * it with the next free position whose body is not taken (free positions c .. c + free - 1). */
/* Implements: LLR-TX-032, LLR-TX-037 */
static uint32_t queue_body(uint32_t i, uint32_t c, uint32_t free)
{
    uint32_t base = es_txport_tx_port[i].use0;
    uint32_t j = c;
    uint32_t step = 0u;
    uint16_t body = es_txport_use_ring[base + c];

    /* At most nets bodies are taken and free holds at least nets + 1 positions (an accepted write
     * finds at most queue_depth messages in the port, which has bodies for one more and nets), so a
     * body not taken lies within the free part; the bound keeps j inside it. */
    while (body_taken(i, body) && ((step + 1u) < free) && (step <= NETIF_COUNT)) {
        j = es_txport_ring_next(j, es_txport_tx_port[i].nb);
        step++;
        body = es_txport_use_ring[base + j];
    }
    es_txport_use_ring[base + j] = es_txport_use_ring[base + c];
    es_txport_use_ring[base + c] = body;
    return body;
}

/* Queuing write: every frame into a free body, then the order element and one store. */
/* Implements: LLR-TX-032, LLR-TX-033, LLR-TX-037, LLR-TX-041, LLR-TX-045, LLR-TX-047 */
static void write_queuing(uint32_t i, const es_cfg_port_t *p, const es_cfg_vl_t *vl,
                          const uint8_t *data, uint32_t len)
{
    uint32_t n = es_txport_frames_of(len, vl->lmax);
    uint32_t f = (n == 1u) ? (len + ES_TXPORT_UDP_HDR) : es_txport_frag_bytes(vl->lmax);
    uint32_t free =
        es_txport_tx_port[i].nb - (es_txport_tx_port[i].wframes - es_txport_tx_port[i].rframes);
    uint32_t c = es_txport_tx_port[i].wi;
    const msg_ctx_t msg = { p, vl, data, len, f };
    uint32_t k;

    for (k = 0u; k < n; k++) {
        uint32_t body = queue_body(i, c, free - k);

        build_frame(es_txport_body_ptr(i, body), &msg, k);
        c = es_txport_ring_next(c, es_txport_tx_port[i].nb);
    }
    es_txport_ip_id++;
    es_txport_tx_port[i].wi = c;
    es_txport_tx_port[i].wframes += n;
    order_put(i);
    board_publish_barrier();
    order_publish(i);
}

/* VL of a writable transmit port and its record in *pp; NULL for a bad port. */
/* Implements: LLR-TX-040 */
static const es_cfg_vl_t *port_vl(uint32_t port, const es_cfg_port_t **pp)
{
    const es_cfg_port_t *p = NULL;
    const es_cfg_vl_t *vl = NULL;

    if (port < es_txport_port_count) {
        p = es_config_port(port);
        vl = (p != NULL) ? es_config_vl(p->vl_index) : NULL;
    }
    if ((vl != NULL) && ((es_txport_tx_port[port].kind == (uint8_t)ES_TXPORT_KIND_NONE)
                         || (es_txport_body_ptr(port, es_txport_tx_port[port].nb - 1u) == NULL))) {
        vl = NULL;
    }
    *pp = p;
    return vl;
}

/* Implements: LLR-TX-037, LLR-TX-040, LLR-TX-049 */
int32_t es_txport_write(uint32_t port, const uint8_t *data, uint32_t len)
{
    int32_t rc = ES_TXPORT_RC_OK;
    const es_cfg_port_t *p = NULL;
    const es_cfg_vl_t *vl = port_vl(port, &p);

    if (vl == NULL) {
        rc = ES_TXPORT_RC_BAD_PORT;
    } else if (data == NULL) {
        rc = ES_TXPORT_RC_BAD_ARG;
    } else if ((len == 0u) || (len > (uint32_t)p->max_msg)) {
        rc = ES_TXPORT_RC_BAD_LEN;
    } else if (es_txport_tx_port[port].kind == (uint8_t)ES_TXPORT_KIND_QUEUING) {
        /* one load of begun: the admission point; a change by L1 after it cannot exceed the room,
         * which is for queue_depth + 1 messages */
        if ((es_txport_tx_port[port].appended - es_txport_tx_port[port].begun) >=
            (uint32_t)p->queue_depth) {
            rc = ES_TXPORT_RC_OVERFLOW;
        } else {
            write_queuing(port, p, vl, data, len);
        }
    } else {
        write_sampling(port, p, vl, data, len);
    }
    return rc;
}
