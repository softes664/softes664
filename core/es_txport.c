/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Transmit port write and frame memory of the TX core (es_txport.h; ARINC 664 P7-1 3.2.6.1, 3.3.1,
 * 3.3.3.2, 3.4.1.4, 3.4.1.5). Part files sharing es_txport_priv.h: this file the start-up (storage,
 * bodies, rings, needs of the TX layout) and the port lookup; es_txport_write.c the port write;
 * es_txport_sent.c the frame calls of es_tx. Host-tested: tests/core/test_es_txport.c.
 *
 * Levels: the port write at the thread level (L3), the frame calls of es_tx at the schedule level
 * (L1), which may preempt L3 at any point. Each port owns a run of bodies of its VL, one per
 * network more than its messages need: a network may read a body after its sent mark (LLR-TX-032).
 * Each sub-VL has an order ring, filled by L3 and emptied by L1, and a place ring, of L1 alone, for
 * the sampling ports written again while their frame was in flight.
 *
 * Shared words (volatile, one writer each): L3 pub, the order elements, the use ring, twc; L1 sent,
 * consumed, begun, rframes, trc, taken. No runtime division: positions wrap by comparison, frames()
 * counts by subtraction.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "es_config.h"
#include "es_storage.h"
#include "es_txport.h"
#include "es_txport_priv.h"
#include "netif.h"

#define TXP_BODY_OVER  19u               /* body piece: lmax - 19 bytes */
#define TXP_VL_NONE    0xFFFFu           /* layout_vl[]: not a transmit VL */

/* Start-up state of the TX layout, constant after es_txport_init(). */
static netif_tx_vl_need_t *needs;            /* index layout VL (storage of the board) */
static uint16_t *layout_vl;                  /* layout VL index of each VL record (storage) */
static uint32_t lv_count;                    /* transmit VLs */

/* ------------------------------------------------------------------ helpers */

/* Number of networks in a networks bit mask (bits 0 and 1). */
/* Implements: LLR-TX-030 */
static uint32_t net_count(uint32_t networks)
{
    return (networks & 1u) + ((networks >> 1) & 1u);
}

/* Kind of port record p of the checked tables. */
/* Implements: LLR-TX-040 */
static uint8_t kind_of(const es_cfg_port_t *p)
{
    uint8_t kind = (uint8_t)ES_TXPORT_KIND_NONE;

    if (p->dir == (uint8_t)ES_CFG_DIR_TX) {
        if (p->mode == (uint8_t)ES_CFG_MODE_QUEUING) {
            kind = (uint8_t)ES_TXPORT_KIND_QUEUING;
        } else if (p->mode == (uint8_t)ES_CFG_MODE_SAMPLING) {
            kind = (uint8_t)ES_TXPORT_KIND_SAMPLING;
        } else {
            kind = (uint8_t)ES_TXPORT_KIND_NONE;
        }
    }
    return kind;
}

/* ------------------------------------------------------------------ start-up */

/* The arrays of the storage of the board. */
/* Implements: LLR-TX-030, LLR-TX-031 */
static void take_storage(void)
{
    const es_storage_t *store = board_storage();

    es_txport_tx_port = store->tx_port;
    es_txport_tx_sub = store->tx_sub;
    es_txport_order_ring = store->order_ring;
    es_txport_place_ring = store->place_ring;
    es_txport_use_ring = store->use_ring;
    needs = store->needs;
    es_txport_body_id0 = store->body_id0;
    layout_vl = store->layout_vl;
}

/* No VL and no port, no body taken, identification 0. */
/* Implements: LLR-TX-032, LLR-TX-045 */
static void clear_state(void)
{
    uint32_t i;

    for (i = 0u; i < NETIF_COUNT; i++) {
        es_txport_taken[i] = ES_TXPORT_NONE;
    }
    es_txport_ip_id = 0u;
    es_txport_port_count = 0u;
    es_txport_vl_count = 0u;
    lv_count = 0u;
}

/* First value of every word of the ports (ports ports) and sub-VLs (slots slots) of the table. */
/* Implements: LLR-TX-031, LLR-TX-032, LLR-TX-037 */
static void clear_words(uint32_t ports, uint32_t slots)
{
    uint32_t i;

    for (i = 0u; i < ports; i++) {
        es_txport_tx_port[i].kind = (uint8_t)ES_TXPORT_KIND_NONE;
        es_txport_tx_port[i].lv = 0u;
        es_txport_tx_port[i].slot = 0u;
        es_txport_tx_port[i].body0 = 0u;
        es_txport_tx_port[i].nb = 0u;
        es_txport_tx_port[i].use0 = 0u;
        es_txport_tx_port[i].pub = 0u;
        es_txport_tx_port[i].appended = 0u;
        es_txport_tx_port[i].wi = 0u;
        es_txport_tx_port[i].wframes = 0u;
        es_txport_tx_port[i].gen = 0u;
        es_txport_tx_port[i].sent = 0u;
        es_txport_tx_port[i].consumed = 0u;
        es_txport_tx_port[i].begun = 0u;
        es_txport_tx_port[i].ri = 0u;
        es_txport_tx_port[i].rframes = 0u;
        es_txport_tx_port[i].stamp = 0u;
    }
    for (i = 0u; i < slots; i++) {
        es_txport_tx_sub[i].obase = 0u;
        es_txport_tx_sub[i].ocap = 0u;
        es_txport_tx_sub[i].pbase = 0u;
        es_txport_tx_sub[i].pcap = 0u;
        es_txport_tx_sub[i].twi = 0u;
        es_txport_tx_sub[i].twc = 0u;
        es_txport_tx_sub[i].tri = 0u;
        es_txport_tx_sub[i].trc = 0u;
        es_txport_tx_sub[i].phead = 0u;
        es_txport_tx_sub[i].pcount = 0u;
    }
}

/* Number the transmit VLs in table order and set their networks and body bytes. */
/* Implements: LLR-TX-030 */
static void init_vls(void)
{
    uint32_t v;

    for (v = 0u; v < es_txport_vl_count; v++) {
        const es_cfg_vl_t *vl = es_config_vl(v);

        layout_vl[v] = (uint16_t)TXP_VL_NONE;
        if ((vl != NULL) && (vl->dir == (uint8_t)ES_CFG_DIR_TX)) {
            layout_vl[v] = (uint16_t)lv_count;
            needs[lv_count].networks = vl->networks;
            needs[lv_count].bodies = 0u;
            needs[lv_count].body_bytes = (uint32_t)vl->lmax - TXP_BODY_OVER;
            lv_count++;
        }
    }
}

/* Bodies of port p on VL vl and its places in the sub-VL rings; the port's body run. A queuing port
 * holds at most queue_depth + 1 messages, the one in flight included. */
/* Implements: LLR-TX-030 */
static void init_port(uint32_t i, const es_cfg_port_t *p, const es_cfg_vl_t *vl, uint32_t *qpos)
{
    uint32_t lv = layout_vl[p->vl_index];
    uint32_t slot = ((uint32_t)p->vl_index * ES_CFG_SUB_VL_MAX) + (uint32_t)p->sub_vl;
    uint32_t nets = net_count(vl->networks);
    uint32_t nb = nets + 2u;

    es_txport_tx_port[i].kind = kind_of(p);
    es_txport_tx_port[i].lv = (uint16_t)lv;
    es_txport_tx_port[i].slot = slot;
    if (es_txport_tx_port[i].kind == (uint8_t)ES_TXPORT_KIND_QUEUING) {
        uint32_t msgs = (uint32_t)p->queue_depth + 1u;
        uint32_t b;

        nb = (msgs * es_txport_frames_of(p->max_msg, vl->lmax)) + nets;
        es_txport_tx_port[i].use0 = *qpos;
        for (b = 0u; b < nb; b++) {
            es_txport_use_ring[*qpos + b] = (uint16_t)b;
        }
        *qpos += nb;
        es_txport_tx_sub[slot].ocap += msgs;
    } else {
        es_txport_tx_sub[slot].ocap += 1u;
        es_txport_tx_sub[slot].pcap += 1u;
    }
    es_txport_tx_port[i].body0 = needs[lv].bodies;
    es_txport_tx_port[i].nb = nb;
    needs[lv].bodies += nb;
}

/* Bases of the rings of each sub-VL and of each layout VL's body ids. */
/* Implements: LLR-TX-030, LLR-TX-031 */
static void init_bases(void)
{
    uint32_t obase = 0u;
    uint32_t pbase = 0u;
    uint32_t gid = 0u;
    uint32_t i;

    for (i = 0u; i < (es_txport_vl_count * ES_CFG_SUB_VL_MAX); i++) {
        es_txport_tx_sub[i].obase = obase;
        es_txport_tx_sub[i].pbase = pbase;
        obase += es_txport_tx_sub[i].ocap;
        pbase += es_txport_tx_sub[i].pcap;
    }
    for (i = 0u; i < lv_count; i++) {
        es_txport_body_id0[i] = gid;
        gid += needs[i].bodies;
    }
}

/* Implements: LLR-TX-030, LLR-TX-031, LLR-TX-032, LLR-TX-045 */
void es_txport_init(void)
{
    const es_cfg_global_t *g = es_config_global();
    uint32_t qpos = 0u;

    clear_state();
    if (g != NULL) {
        uint32_t i;

        take_storage();
        es_txport_vl_count = g->vl_count;
        es_txport_port_count = g->port_count;
        clear_words(es_txport_port_count, es_txport_vl_count * ES_CFG_SUB_VL_MAX);
        init_vls();
        for (i = 0u; i < es_txport_port_count; i++) {
            const es_cfg_port_t *p = es_config_port(i);
            const es_cfg_vl_t *vl = (p != NULL) ? es_config_vl(p->vl_index) : NULL;

            if ((vl != NULL) && (kind_of(p) != (uint8_t)ES_TXPORT_KIND_NONE)) {
                init_port(i, p, vl, &qpos);
            }
        }
        es_txport_hdr_user_id = g->user_id;
        es_txport_hdr_tos = g->ip_tos;
        es_txport_hdr_ttl = g->ip_ttl;
        init_bases();
    }
}

/* Implements: LLR-TX-030 */
const netif_tx_vl_need_t *es_txport_needs(uint32_t *count)
{
    if (count != NULL) {
        *count = lv_count;
    }
    return needs;
}

/* Implements: LLR-TX-030 */
uint32_t es_txport_layout_vl(uint32_t vl_index)
{
    uint32_t lv = ES_TXPORT_NONE;

    if ((vl_index < es_txport_vl_count) && (layout_vl[vl_index] != (uint16_t)TXP_VL_NONE)) {
        lv = layout_vl[vl_index];
    }
    return lv;
}

/* ------------------------------------------------------------------ port API */

/* Port name equal to the string at name, reading name no further than its first NUL, its first
 * differing byte and its 32nd byte. */
/* Implements: LLR-TX-039 */
static bool name_equal(const char *name, const char *port_name)
{
    bool equal = false;
    bool done = false;
    uint32_t i = 0u;

    while ((!done) && (i < ES_CFG_NAME_BYTES)) {
        char c = name[i];

        if (c != port_name[i]) {
            done = true;
        } else if (c == '\0') {
            equal = true;
            done = true;
        } else {
            i++;
        }
    }
    return equal;
}

/* Implements: LLR-TX-039 */
int32_t es_txport_find(const char *name, uint32_t *port)
{
    int32_t rc = ES_TXPORT_RC_NOT_FOUND;
    const es_cfg_global_t *g = es_config_global();
    uint32_t n = (g != NULL) ? g->port_count : 0u;

    if ((name == NULL) || (port == NULL)) {
        rc = ES_TXPORT_RC_BAD_ARG;
    } else {
        uint32_t i = 0u;

        while ((rc == ES_TXPORT_RC_NOT_FOUND) && (i < n)) {
            const es_cfg_port_t *p = es_config_port(i);

            if ((p != NULL) && name_equal(name, p->name)) {
                *port = i;
                rc = ES_TXPORT_RC_OK;
            }
            i++;
        }
    }
    return rc;
}
