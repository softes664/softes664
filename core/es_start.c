/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Start-up of the TX core (es_start.h; ARINC 664 P7-1 3.2.5.1, 3.2.5.2, 3.2.6.1). Host-tested:
 * tests/core/test_es_start.c.
 *
 * Runs at the thread level before entry 0 is armed: the schedule and RX levels do not run yet, so
 * the words it writes through the module functions keep their one writer level at run time.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "es_accident.h"
#include "es_byteorder.h"
#include "es_config.h"
#include "es_main.h"
#include "es_sched.h"
#include "es_start.h"
#include "es_tx.h"
#include "es_txport.h"
#include "netif.h"

#define START_COUNT_FIELD  0xFFFFFFu     /* count in the low 24 bits of a detail */
#define START_REASON_SHIFT 24u
#define START_SRC_MAC_HI   0x02000000u   /* source MAC: 0x020000, then user_id */
#define START_IFACE_A      0x20u         /* Interface_ID 001, 5 zero bits */
#define START_IFACE_B      0x40u         /* Interface_ID 010, 5 zero bits */
#define START_ETHERTYPE    0x0800u       /* IPv4 */
#define START_DST_VL_OFF   4u
#define START_SRC_OFF      6u
#define START_SRC_LO_OFF   10u
#define START_TYPE_OFF     12u
#define START_BYTE_MASK    0xFFu
#define START_BYTE_SHIFT   8u

/* Detail of the start report and of the idle at the limit: (r << 24) | min(count, 0xFFFFFF). */
/* Implements: LLR-TX-062, LLR-TX-064 */
static uint32_t estart_detail(uint32_t r, uint32_t count)
{
    const uint32_t c = (count > START_COUNT_FIELD) ? START_COUNT_FIELD : count;

    return (r << START_REASON_SHIFT) | c;
}

/* Header piece of one VL and network: destination MAC (mac_const, vl_id), source MAC (0x020000,
 * user_id, Interface_ID, 5 zero bits), EtherType 0x0800, most significant byte first. */
/* Implements: LLR-TX-063 */
static void estart_header(uint8_t *h, const es_cfg_global_t *g, const es_cfg_vl_t *v, netif_id_t n)
{
    const uint32_t uid = (uint32_t)g->user_id;
    uint32_t iface = START_IFACE_B;

    if (n == NETIF_A) {
        iface = START_IFACE_A;
    }

    es_be_put_u32(h, g->mac_const);
    es_be_put_u16(&h[START_DST_VL_OFF], v->vl_id);
    es_be_put_u32(&h[START_SRC_OFF], START_SRC_MAC_HI | (uid >> START_BYTE_SHIFT));
    es_be_put_u16(&h[START_SRC_LO_OFF],
                  (uint16_t)(((uid & START_BYTE_MASK) << START_BYTE_SHIFT) | iface));
    es_be_put_u16(&h[START_TYPE_OFF], (uint16_t)START_ETHERTYPE);
}

/* Header pieces of one transmit VL (layout index lv), each of its networks. */
/* Implements: LLR-TX-063 */
static void estart_vl_headers(const es_cfg_global_t *g, const es_cfg_vl_t *v, uint32_t lv)
{
    netif_id_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        if ((((uint32_t)v->networks >> n) & 1u) != 0u) {
            uint8_t *h = netif_tx_hdr(lv, n);

            if (h != NULL) {
                estart_header(h, g, v, n);
            }
        }
    }
}

/* Header pieces of every transmit VL and each of its networks. */
/* Implements: LLR-TX-063 */
static void estart_headers(const es_cfg_global_t *g)
{
    uint32_t i;

    for (i = 0u; i < g->vl_count; i++) {
        const es_cfg_vl_t *v = es_config_vl(i);
        const uint32_t lv = es_txport_layout_vl(i);

        if ((v != NULL) && (lv != ES_TXPORT_NONE)) {
            estart_vl_headers(g, v, lv);
        }
    }
}

/* Networks of the table: bit n for a network of any VL. */
/* Implements: LLR-TX-023, LLR-TX-060 */
static uint32_t estart_nets(const es_cfg_global_t *g)
{
    uint32_t nets = 0u;
    uint32_t i;

    for (i = 0u; i < g->vl_count; i++) {
        const es_cfg_vl_t *v = es_config_vl(i);

        if (v != NULL) {
            nets |= (uint32_t)v->networks;
        }
    }
    return nets;
}

/* Start each network of the table with the table speed; a network that does not start is lost
 * (lost count, degraded flag, accident stop when every transmit network is lost: es_tx_lose()). */
/* Implements: LLR-TX-023, LLR-TX-060 */
static void estart_networks(const es_cfg_global_t *g)
{
    const uint32_t nets = estart_nets(g);
    netif_id_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        if (((nets >> n) & 1u) != 0u) {
            if (netif_start(n, g->speed_mbps) != NETIF_RC_OK) {
                es_tx_lose(n);
            }
        }
    }
}

/* Initial TX state: every module of the TX core, the restart flag excepted. */
/* Implements: LLR-TX-065 */
static void estart_state(void)
{
    es_accident_init();
    es_txport_init();
    es_tx_init();
    es_sched_init();
    es_main_init();
}

/* TX layout of the board when the table has a transmit VL: true when placed or not needed. */
/* Implements: LLR-TX-061 */
static bool estart_layout(void)
{
    uint32_t count = 0u;
    const netif_tx_vl_need_t *needs = es_txport_needs(&count);
    bool ok = true;

    if (count != 0u) {
        if (netif_tx_layout(needs, count) != NETIF_RC_OK) {
            board_idle((int32_t)ES_CFG_RULE_TX_MEM, 0u);
            ok = false;
        }
    }
    return ok;
}

/* Watchdog, first liveness stamp, period base, arm of entry 0 (pend when it has passed). */
/* Implements: LLR-TX-060 */
static int32_t estart_schedule(void)
{
    int32_t rc = ES_START_RC_WDOG;

    if (board_wdog_start(board_platform()->wdog_ms) == BOARD_RC_OK) {
        uint32_t t0;

        es_main_stamp_set();
        t0 = es_sched_begin(board_time_now());
        if (board_sched_arm(t0) == BOARD_RC_SCHED_LATE) {
            board_sched_pend();
        }
        rc = ES_START_RC_OK;
    }
    return rc;
}

/* Implements: LLR-TX-060, LLR-TX-062, LLR-TX-064 */
int32_t es_start(void)
{
    const es_cfg_global_t *g = es_config_global();
    int32_t rc = ES_START_RC_NO_TABLE;

    if (g != NULL) {
        uint32_t r = 0u;
        const uint32_t count = es_accident_start((uint32_t)g->accident_limit, &r);

        rc = ES_START_RC_IDLE;
        if (count >= (uint32_t)g->accident_limit) {
            board_idle((int32_t)ES_START_IDLE_ACCIDENT, estart_detail(r, count));
        } else {
            board_report((int32_t)ES_START_REPORT, estart_detail(r, count));
            es_main_set_restart(r != (uint32_t)ES_ACCIDENT_REASON_NONE);
            estart_state();
            if (estart_layout()) {
                estart_headers(g);
                estart_networks(g);
                rc = estart_schedule();
            }
        }
    }
    return rc;
}
