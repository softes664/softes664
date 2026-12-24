/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: start-up of the TX core (core/es_start.c), with the fake decoded tables of
 * tests/core/fake/fake_config.c and link-time fakes in this file of the board services, netif
 * (layout, header pieces, start) and the other TX core modules (es_accident, es_txport, es_tx,
 * es_sched, es_main). Every fake call goes into one event log, so the tests see the order of the
 * start-up steps (LLR-TX-060). The header bytes are checked against hand-built references.
 *
 * Fake table: VL0 transmit on A and B (vl_id 0x1234), VL1 receive on A, VL2 transmit on B (vl_id
 * 0x00FF); mac_const 0x03000000, user_id 0xBEEF, speed 100; layout VL index of VL0 0, of VL2 1.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "unity.h"
#include "board.h"
#include "es_accident.h"
#include "es_config.h"
#include "es_main.h"
#include "es_sched.h"
#include "es_start.h"
#include "es_tx.h"
#include "es_txport.h"
#include "netif.h"
#include "fake_config.h"

#define LOG_MAX  64u
#define LV_MAX   2u

enum {
    EV_ACC_START = 1, EV_ACC_INIT, EV_TXP_INIT, EV_TX_INIT, EV_SCHED_INIT, EV_MAIN_INIT,
    EV_RESTART, EV_LAYOUT, EV_HDR, EV_NET_START, EV_LOSE, EV_WDOG, EV_STAMP, EV_BEGIN, EV_ARM,
    EV_PEND, EV_IDLE, EV_REPORT, EV_NOW
};

typedef struct {
    uint32_t kind;
    uint32_t a;
    uint32_t b;
} ev_t;

static ev_t ev_log[LOG_MAX];
static uint32_t ev_count;

static void ev(uint32_t kind, uint32_t a, uint32_t b)
{
    if (ev_count < LOG_MAX) {
        ev_log[ev_count].kind = kind;
        ev_log[ev_count].a = a;
        ev_log[ev_count].b = b;
    }
    ev_count++;
}

static uint32_t ev_n(uint32_t kind)
{
    uint32_t i;
    uint32_t n = 0u;

    for (i = 0u; (i < ev_count) && (i < LOG_MAX); i++) {
        if (ev_log[i].kind == kind) {
            n++;
        }
    }
    return n;
}

static uint32_t ev_at(uint32_t kind)
{
    uint32_t i;

    for (i = 0u; (i < ev_count) && (i < LOG_MAX); i++) {
        if (ev_log[i].kind == kind) {
            return i;
        }
    }
    return LOG_MAX;
}

static const ev_t *ev_first(uint32_t kind)
{
    const uint32_t i = ev_at(kind);

    return (i < LOG_MAX) ? &ev_log[i] : NULL;
}

/* ---- fakes ---- */

static uint32_t acc_count;               /* es_accident_start() result */
static uint32_t acc_reason;
static uint32_t needs_count;
static netif_tx_vl_need_t needs[LV_MAX];
static int32_t layout_rc;
static uint8_t hdr[LV_MAX][NETIF_COUNT][NETIF_HDR_BYTES];
static int32_t net_rc[NETIF_COUNT];
static int32_t wdog_rc;
static int32_t arm_rc;
static board_platform_t platform;
static uint32_t now;

uint32_t es_accident_start(uint32_t accident_limit, uint32_t *reason)
{
    ev(EV_ACC_START, accident_limit, 0u);
    *reason = acc_reason;
    return acc_count;
}

void es_accident_init(void)
{
    ev(EV_ACC_INIT, 0u, 0u);
}

void es_txport_init(void)
{
    ev(EV_TXP_INIT, 0u, 0u);
}

const netif_tx_vl_need_t *es_txport_needs(uint32_t *count)
{
    *count = needs_count;
    return needs;
}

uint32_t es_txport_layout_vl(uint32_t vl_index)
{
    return (vl_index == 0u) ? 0u : ((vl_index == 2u) ? 1u : ES_TXPORT_NONE);
}

void es_tx_init(void)
{
    ev(EV_TX_INIT, 0u, 0u);
}

void es_tx_lose(netif_id_t net)
{
    ev(EV_LOSE, net, 0u);
}

void es_sched_init(void)
{
    ev(EV_SCHED_INIT, 0u, 0u);
}

uint32_t es_sched_begin(uint32_t base)
{
    ev(EV_BEGIN, base, 0u);
    return base + 7u;
}

void es_main_init(void)
{
    ev(EV_MAIN_INIT, 0u, 0u);
}

void es_main_set_restart(bool restarted)
{
    ev(EV_RESTART, restarted ? 1u : 0u, 0u);
}

void es_main_stamp_set(void)
{
    ev(EV_STAMP, 0u, 0u);
}

int32_t netif_tx_layout(const netif_tx_vl_need_t *vls, uint32_t vl_count)
{
    ev(EV_LAYOUT, vl_count, (vls == needs) ? 1u : 0u);
    return layout_rc;
}

uint8_t *netif_tx_hdr(uint32_t vl, netif_id_t net)
{
    ev(EV_HDR, vl, net);
    return ((vl < LV_MAX) && (net < NETIF_COUNT)) ? hdr[vl][net] : NULL;
}

int32_t netif_start(netif_id_t net, uint32_t mbps)
{
    ev(EV_NET_START, net, mbps);
    return net_rc[net];
}

int32_t board_wdog_start(uint32_t timeout_ms)
{
    ev(EV_WDOG, timeout_ms, 0u);
    return wdog_rc;
}

const board_platform_t *board_platform(void)
{
    return &platform;
}

uint32_t board_time_now(void)
{
    ev(EV_NOW, now, 0u);
    return now;
}

int32_t board_sched_arm(uint32_t t_next)
{
    ev(EV_ARM, t_next, 0u);
    return arm_rc;
}

void board_sched_pend(void)
{
    ev(EV_PEND, 0u, 0u);
}

void board_idle(int32_t code, uint32_t detail)
{
    ev(EV_IDLE, (uint32_t)code, detail);
}

void board_report(int32_t code, uint32_t detail)
{
    ev(EV_REPORT, (uint32_t)code, detail);
}

/* ---- helpers ---- */

static void vl(uint32_t i, uint8_t dir, uint8_t networks, uint16_t vl_id)
{
    fake_cfg_vl[i].dir = dir;
    fake_cfg_vl[i].networks = networks;
    fake_cfg_vl[i].vl_id = vl_id;
    fake_cfg_vl[i].lmax = 200u;
    fake_cfg_vl[i].sub_vl_count = 1u;
    if (fake_cfg_global.vl_count <= i) {
        fake_cfg_global.vl_count = i + 1u;
    }
}

void setUp(void)
{
    uint32_t n;

    fake_config_reset();
    fake_cfg_global.user_id = 0xBEEFu;
    fake_cfg_global.accident_limit = 5u;
    vl(0u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)(ES_CFG_NET_A | ES_CFG_NET_B), 0x1234u);
    vl(1u, (uint8_t)ES_CFG_DIR_RX, (uint8_t)ES_CFG_NET_A, 0x0100u);
    vl(2u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_NET_B, 0x00FFu);
    acc_count = 0u;
    acc_reason = 0u;
    needs_count = 2u;
    layout_rc = NETIF_RC_OK;
    memset(hdr, 0xEE, sizeof hdr);
    for (n = 0u; n < NETIF_COUNT; n++) {
        net_rc[n] = NETIF_RC_OK;
    }
    wdog_rc = BOARD_RC_OK;
    arm_rc = BOARD_RC_OK;
    memset(&platform, 0, sizeof platform);
    platform.wdog_ms = 500u;
    now = 0x1000u;
    ev_count = 0u;
}

void tearDown(void)
{
}

/* LLR-TX-060: the event log of one es_start() with a passed table: the order of the logged calls
 * and the values passed (period base, armed value, watchdog time-out, accident limit). */
static void test_order(void)
{
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_TRUE(ev_at(EV_ACC_START) < ev_at(EV_REPORT));
    TEST_ASSERT_TRUE(ev_at(EV_REPORT) < ev_at(EV_RESTART));
    TEST_ASSERT_TRUE(ev_at(EV_RESTART) < ev_at(EV_ACC_INIT));
    TEST_ASSERT_TRUE(ev_at(EV_ACC_INIT) < ev_at(EV_LAYOUT));
    TEST_ASSERT_TRUE(ev_at(EV_TXP_INIT) < ev_at(EV_LAYOUT));
    TEST_ASSERT_TRUE(ev_at(EV_TX_INIT) < ev_at(EV_LAYOUT));
    TEST_ASSERT_TRUE(ev_at(EV_SCHED_INIT) < ev_at(EV_LAYOUT));
    TEST_ASSERT_TRUE(ev_at(EV_MAIN_INIT) < ev_at(EV_LAYOUT));
    TEST_ASSERT_TRUE(ev_at(EV_LAYOUT) < ev_at(EV_HDR));
    TEST_ASSERT_TRUE(ev_at(EV_HDR) < ev_at(EV_NET_START));
    TEST_ASSERT_TRUE(ev_at(EV_NET_START) < ev_at(EV_WDOG));
    TEST_ASSERT_TRUE(ev_at(EV_WDOG) < ev_at(EV_STAMP));
    TEST_ASSERT_TRUE(ev_at(EV_STAMP) < ev_at(EV_NOW));
    TEST_ASSERT_TRUE(ev_at(EV_NOW) < ev_at(EV_BEGIN));
    TEST_ASSERT_TRUE(ev_at(EV_BEGIN) < ev_at(EV_ARM));
    TEST_ASSERT_EQUAL_UINT32(0x1000u, ev_first(EV_BEGIN)->a);
    TEST_ASSERT_EQUAL_UINT32(0x1007u, ev_first(EV_ARM)->a);
    TEST_ASSERT_EQUAL_UINT32(500u, ev_first(EV_WDOG)->a);
    TEST_ASSERT_EQUAL_UINT32(5u, ev_first(EV_ACC_START)->a);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_PEND));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_IDLE));
}

/* LLR-TX-060: entry 0 already passed at its arm: one pend from the thread level. */
static void test_first_arm_late(void)
{
    arm_rc = BOARD_RC_SCHED_LATE;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_PEND));
    TEST_ASSERT_TRUE(ev_at(EV_ARM) < ev_at(EV_PEND));
}

/* LLR-TX-060: watchdog refused: no stamp, no arm, ES_START_RC_WDOG. */
static void test_wdog_refused(void)
{
    wdog_rc = BOARD_RC_WDOG_BAD_TIMEOUT;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_WDOG, es_start());
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_STAMP));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_ARM));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_BEGIN));
}

/* LLR-TX-060: no checked table: nothing. */
static void test_no_table(void)
{
    fake_cfg_valid = false;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_NO_TABLE, es_start());
    TEST_ASSERT_EQUAL_UINT32(0u, ev_count);
}

/* LLR-TX-061: the layout with the needs of es_txport; refused: idle 0x197, detail 0, no header,
 * no network start, no watchdog, no arm. */
static void test_layout_refused(void)
{
    layout_rc = NETIF_RC_NO_MEMORY;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_IDLE, es_start());
    TEST_ASSERT_EQUAL_UINT32(2u, ev_first(EV_LAYOUT)->a);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_first(EV_LAYOUT)->b);
    TEST_ASSERT_EQUAL_UINT32(0x197u, ev_first(EV_IDLE)->a);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_first(EV_IDLE)->b);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_CFG_RULE_TX_MEM, 0x197u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_HDR));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_NET_START));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_WDOG));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_ARM));
}

/* LLR-TX-061: no transmit VL (needs count 0): no layout call; the start goes on. */
static void test_no_tx_vl_no_layout(void)
{
    needs_count = 0u;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_LAYOUT));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_IDLE));
}

/* LLR-TX-062: accident count at the limit: idle 0x1E0 with (r << 24) | count; nothing started,
 * no report, no initial state. */
static void test_accident_limit(void)
{
    acc_count = 5u;
    acc_reason = 3u;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_IDLE, es_start());
    TEST_ASSERT_EQUAL_UINT32(0x1E0u, ev_first(EV_IDLE)->a);
    TEST_ASSERT_EQUAL_UINT32(0x03000005u, ev_first(EV_IDLE)->b);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_REPORT));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TX_INIT));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_NET_START));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_WDOG));
}

/* LLR-TX-062, LLR-TX-064: count one below the limit: the ES starts, start report 0x1E1 with
 * (r << 24) | count, no idle. */
static void test_accident_below_limit(void)
{
    acc_count = 4u;
    acc_reason = 3u;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_IDLE));
    TEST_ASSERT_EQUAL_UINT32(0x1E1u, ev_first(EV_REPORT)->a);
    TEST_ASSERT_EQUAL_UINT32(0x03000004u, ev_first(EV_REPORT)->b);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_ARM));
}

/* LLR-TX-062: the count in 24 bits, min(count, 0xFFFFFF). */
static void test_accident_limit_count_field(void)
{
    acc_count = 0x12345678u;
    acc_reason = 4u;
    (void)es_start();
    TEST_ASSERT_EQUAL_UINT32(0x04FFFFFFu, ev_first(EV_IDLE)->b);
}

/* LLR-TX-064: below the limit: start report 0x1E1 with (r << 24) | count. */
static void test_start_report(void)
{
    acc_count = 2u;
    acc_reason = 1u;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_UINT32(0x1E1u, ev_first(EV_REPORT)->a);
    TEST_ASSERT_EQUAL_UINT32(0x01000002u, ev_first(EV_REPORT)->b);
}

/* LLR-TX-064: no kept reason: restart flag clear; report of a power-on start 0, 0. */
static void test_start_report_cold(void)
{
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_UINT32(0u, ev_first(EV_REPORT)->b);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RESTART));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_first(EV_RESTART)->a);
}

/* LLR-TX-064: the restart flag after a start-up with each kept reason in the list (other than 0),
 * below the limit and at it (idle: no flag write). */
static void test_restart_flag(void)
{
    static const uint32_t reason[] = {
        (uint32_t)ES_ACCIDENT_REASON_RUN, (uint32_t)ES_ACCIDENT_REASON_LATE,
        (uint32_t)ES_ACCIDENT_REASON_STEP, (uint32_t)ES_ACCIDENT_REASON_NETS, 5u, 0x100u,
        0x80000000u, 0xFFFFFFFFu
    };
    uint32_t i;

    for (i = 0u; i < (uint32_t)(sizeof reason / sizeof reason[0]); i++) {
        acc_reason = reason[i];
        acc_count = 1u;
        ev_count = 0u;
        TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RESTART));
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(1u, ev_first(EV_RESTART)->a, "restart flag");

        acc_count = 5u;                  /* accident_limit */
        ev_count = 0u;
        TEST_ASSERT_EQUAL_INT32(ES_START_RC_IDLE, es_start());
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RESTART));
    }
}

/* LLR-TX-063: the header pieces written for VL 0 on A and B and VL 1 on B, against reference
 * bytes; the piece of a network the VL does not use stays untouched. */
static void test_headers(void)
{
    static const uint8_t ref_0a[NETIF_HDR_BYTES] = {
        0x03u, 0x00u, 0x00u, 0x00u, 0x12u, 0x34u, 0x02u, 0x00u, 0x00u, 0xBEu, 0xEFu, 0x20u,
        0x08u, 0x00u
    };
    static const uint8_t ref_0b[NETIF_HDR_BYTES] = {
        0x03u, 0x00u, 0x00u, 0x00u, 0x12u, 0x34u, 0x02u, 0x00u, 0x00u, 0xBEu, 0xEFu, 0x40u,
        0x08u, 0x00u
    };
    static const uint8_t ref_1b[NETIF_HDR_BYTES] = {
        0x03u, 0x00u, 0x00u, 0x00u, 0x00u, 0xFFu, 0x02u, 0x00u, 0x00u, 0xBEu, 0xEFu, 0x40u,
        0x08u, 0x00u
    };
    uint8_t untouched[NETIF_HDR_BYTES];

    memset(untouched, 0xEE, sizeof untouched);
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ref_0a, hdr[0][NETIF_A], NETIF_HDR_BYTES);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ref_0b, hdr[0][NETIF_B], NETIF_HDR_BYTES);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ref_1b, hdr[1][NETIF_B], NETIF_HDR_BYTES);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(untouched, hdr[1][NETIF_A], NETIF_HDR_BYTES);
    TEST_ASSERT_EQUAL_UINT32(3u, ev_n(EV_HDR));
}

/* LLR-TX-060, LLR-TX-023: each network of the table started with the table speed; one that does
 * not return OK is lost (es_tx_lose(): count, degraded, networks lost check). */
static void test_network_start_lost(void)
{
    fake_cfg_global.speed_mbps = 10u;
    net_rc[NETIF_B] = NETIF_RC_HW_ERROR;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_UINT32(2u, ev_n(EV_NET_START));
    TEST_ASSERT_EQUAL_UINT32(10u, ev_first(EV_NET_START)->b);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LOSE));
    TEST_ASSERT_EQUAL_UINT32(NETIF_B, ev_first(EV_LOSE)->a);
    TEST_ASSERT_TRUE(ev_at(EV_LOSE) < ev_at(EV_WDOG));
}

/* LLR-TX-060: only the networks of the table are started (receive VLs count). */
static void test_network_start_table_only(void)
{
    fake_cfg_vl[0].networks = (uint8_t)ES_CFG_NET_A;
    fake_cfg_vl[2].dir = (uint8_t)ES_CFG_DIR_RX;
    fake_cfg_vl[2].networks = (uint8_t)ES_CFG_NET_A;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_NET_START));
    TEST_ASSERT_EQUAL_UINT32(NETIF_A, ev_first(EV_NET_START)->a);
}

/* LLR-TX-065: the initial state of every TX core module before the first netif_start(). */
static void test_initial_state_before_start(void)
{
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_ACC_INIT));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TXP_INIT));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TX_INIT));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SCHED_INIT));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_MAIN_INIT));
    TEST_ASSERT_TRUE(ev_at(EV_MAIN_INIT) < ev_at(EV_NET_START));
    TEST_ASSERT_TRUE(ev_at(EV_SCHED_INIT) < ev_at(EV_NET_START));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_order);
    RUN_TEST(test_first_arm_late);
    RUN_TEST(test_wdog_refused);
    RUN_TEST(test_no_table);
    RUN_TEST(test_layout_refused);
    RUN_TEST(test_no_tx_vl_no_layout);
    RUN_TEST(test_accident_limit);
    RUN_TEST(test_accident_below_limit);
    RUN_TEST(test_accident_limit_count_field);
    RUN_TEST(test_start_report);
    RUN_TEST(test_start_report_cold);
    RUN_TEST(test_restart_flag);
    RUN_TEST(test_headers);
    RUN_TEST(test_network_start_lost);
    RUN_TEST(test_network_start_table_only);
    RUN_TEST(test_initial_state_before_start);
    return UNITY_END();
}
