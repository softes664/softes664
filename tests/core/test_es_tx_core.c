/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host integration test of the TX core: the real modules es_start, es_sched, es_tx, es_txport,
 * es_accident, es_main, es_live and es_byteorder, with the decoded tables of
 * tests/core/fake/fake_config.c, the kept reset information of tests/core/fake/fake_board.c and the
 * netif/board model of tests/core/fake/netif_model.c (one controller per network: sent, not
 * taken, held, transmit error, not ready, bus error, with or without a link; gate (B) at the start
 * reference). The test plays the levels: each schedule step runs es_sched_handler() at the armed
 * time (plus a latency) or for a pend, then es_rx_service() for each RX raise; a thread pass runs
 * the main loop for one application call (es_app_entry() writes the ports, then ends the loop by
 * longjmp()).
 *
 * Table (3000 ticks per ms, P = 384000 ticks, 100 Mb/s, J 100000 ns on A and B: Lb = Le = 297
 * ticks; late_m 3): VL0 (vl_id 0x0010, lmax 200, A and B, 2 sub-VLs), VL1 (vl_id 0x0011, lmax 300,
 * A and B); ports P0 S_ONE sampling VL0 sub-VL 0, P1 Q_ONE queuing (depth 4) VL0 sub-VL 1,
 * P2 S_TWO sampling VL1; entries e0 at 0 TX VL0, e1 at 3000 TX VL1 + RX, e2 at 6000 TX
 * VL0 + RX. The state of the modules lies in a fake storage of exactly the size of the table
 * (storage_fit.h), under AddressSanitizer.
 */
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "unity.h"
#include "count64.h"
#include "board.h"
#include "es_accident.h"
#include "es_config.h"
#include "es_main.h"
#include "es_sched.h"
#include "es_start.h"
#include "es_tx.h"
#include "es_txport.h"
#include "netif.h"
#include "fake_board.h"
#include "fake_config.h"
#include "fake_storage.h"
#include "netif_model.h"
#include "storage_fit.h"

#if (FAKE_CFG_VLS < 16385u) || (FAKE_CFG_PORTS < 5u) || (FAKE_CFG_ENTRIES < 3u)
#error "test_es_tx_core needs FAKE_CFG_VLS 16385, FAKE_CFG_PORTS 5 and FAKE_CFG_ENTRIES 3 at least"
#endif

#define P_TICKS   384000u
#define LB        297u
#define VLID0     0x0010u
#define VLID1     0x0011u
#define ANY       0xFFFFu

static jmp_buf loop_end;
static bool w_one;                       /* writes of the next application call */
static bool w_q;
static bool w_two;
static int32_t w_q_rc;                   /* expected result of the queuing write */
static uint8_t payload;
static bool stop_preempted;              /* a schedule step inside netif_stop() */

/* Application entry point: the writes set by the test, then the end of the loop. */
void es_app_entry(void)
{
    uint8_t m[20];

    memset(m, payload, sizeof m);
    if (w_one) {
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(0u, m, 20u));
    }
    if (w_q) {
        TEST_ASSERT_EQUAL_INT32(w_q_rc, es_txport_write(1u, m, 20u));
    }
    if (w_two) {
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(2u, m, 10u));
    }
    w_one = false;
    w_q = false;
    w_two = false;
    payload++;
    longjmp(loop_end, 1);
}

/* ---- table ---- */

static void set_vl(uint32_t i, uint16_t vl_id, uint8_t dir, uint8_t nets, uint16_t lmax,
                   uint8_t subs)
{
    fake_cfg_vl[i].vl_id = vl_id;
    fake_cfg_vl[i].dir = dir;
    fake_cfg_vl[i].networks = nets;
    fake_cfg_vl[i].lmax = lmax;
    fake_cfg_vl[i].sub_vl_count = subs;
    fake_cfg_vl[i].bag_ms = 1u;
    fake_cfg_vl[i].rx_slots = (dir == (uint8_t)ES_CFG_DIR_RX) ? 1u : 0u;
    if (fake_cfg_global.vl_count <= i) {
        fake_cfg_global.vl_count = i + 1u;
    }
}

static void set_port(uint32_t i, const char *name, uint8_t dir, uint8_t mode, uint16_t vl,
                     uint8_t sub, uint16_t max_msg, uint16_t depth)
{
    es_cfg_port_t *p = &fake_cfg_port[i];

    memset(p->name, 0, sizeof p->name);
    memcpy(p->name, name, strlen(name));
    p->mode = mode;
    p->dir = dir;
    p->vl_index = vl;
    p->sub_vl = sub;
    p->max_msg = max_msg;
    p->queue_depth = depth;
    p->src_udp = (uint16_t)(1000u + i);
    p->dst_udp = (uint16_t)(2000u + i);
    p->dst_kind = (uint8_t)ES_CFG_DST_MULTICAST;
    if (fake_cfg_global.port_count <= i) {
        fake_cfg_global.port_count = i + 1u;
    }
}

static void set_entry(uint32_t i, uint32_t t, uint16_t v, uint8_t actions)
{
    fake_cfg_entry[i].time_ticks = t;
    fake_cfg_entry[i].vl_index = v;
    fake_cfg_entry[i].actions = actions;
    if (fake_cfg_global.sched_count <= i) {
        fake_cfg_global.sched_count = i + 1u;
    }
}

static void table(void)
{
    const uint8_t ab = (uint8_t)(ES_CFG_NET_A | ES_CFG_NET_B);

    fake_config_reset();
    fake_cfg_global.j_ns[0] = 100000u;
    fake_cfg_global.j_ns[1] = 100000u;
    fake_cfg_global.user_id = 0x0102u;
    fake_cfg_global.mac_const = 0x03000000u;
    set_vl(0u, VLID0, (uint8_t)ES_CFG_DIR_TX, ab, 200u, 2u);
    set_vl(1u, VLID1, (uint8_t)ES_CFG_DIR_TX, ab, 300u, 1u);
    set_port(0u, "S_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_SAMPLING, 0u, 0u, 20u, 0u);
    set_port(1u, "Q_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING, 0u, 1u, 100u, 4u);
    set_port(2u, "S_TWO", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_SAMPLING, 1u, 0u, 10u, 0u);
    set_entry(0u, 0u, 0u, (uint8_t)ES_CFG_ACT_TX);
    set_entry(1u, 3000u, 1u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    set_entry(2u, 6000u, 0u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
}

/* ---- levels ---- */

/* A frame its controller took and has not released (also not ready or halted, until the stop): its
 * pieces as at the start (LLR-TX-032, LLR-TX-017). */
static void held_unchanged(void)
{
    uint32_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        TEST_ASSERT_TRUE((model_net[n].pending != MODEL_PENDING_HELD) ||
                         model_pieces_same(n));
    }
}

/* One schedule step: a pend first, else the armed time plus latency; then the RX level. */
static void step(uint32_t latency)
{
    if (model_pends > 0u) {
        model_pends--;
    } else {
        TEST_ASSERT_TRUE(model_armed_valid);
        model_now = model_armed + latency;
    }
    es_sched_handler();
    while (model_pends > 0u) {
        model_pends--;
        es_sched_handler();
    }
    while (model_rx_raised > 0u) {
        model_rx_raised--;
        es_rx_service();
    }
    held_unchanged();
}

/* LLR-TX-054: inside netif_stop() the network is not yet marked stopped; with stop_preempted a
 * schedule step preempts the stop, so it must not release the body. */
void model_in_stop(netif_id_t net)
{
    TEST_ASSERT_EQUAL_UINT32(0u, es_main_stopped() & ((uint32_t)1u << net));
    if (stop_preempted) {
        step(0u);
    }
}

/* One period of steps (3 entries) at the latency. */
static void period(uint32_t latency)
{
    uint32_t i;

    for (i = 0u; i < 3u; i++) {
        step(latency);
    }
}

/* One thread pass: stamp, thread work, the application call with the writes set. */
static void pass(bool one, bool q, bool two)
{
    w_one = one;
    w_q = q;
    w_two = two;
    if (setjmp(loop_end) == 0) {
        es_main();
    }
    held_unchanged();
}

static const volatile es_tx_net_counts_t *netc(netif_id_t n)
{
    return &es_tx_counts()->net[n];
}

static const volatile es_tx_vl_counts_t *vlc(uint32_t v)
{
    return es_tx_vl_counts(v);
}

/* Start-up with the table; entry 0 at time 0 has passed at its arm: one pend. */
static void start(void)
{
    storage_fit();
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
}

void setUp(void)
{
    model_reset();
    fake_board_reset();
    table();
    storage_fit();
    payload = 1u;
    stop_preempted = false;
    w_q_rc = ES_TXPORT_RC_OK;
}

void tearDown(void)
{
}

/* ---- start-up ---- */

/* LLR-TX-060, LLR-TX-061, LLR-TX-063, LLR-TX-064, LLR-TX-065: start-up of the table: report 0x1E1,
 * layout of 2 VLs, headers, networks started at 100, watchdog 500 ms, entry 0 pended. */
static void test_startup(void)
{
    start();
    TEST_ASSERT_EQUAL_INT32(0x1E1, model_report_code);
    TEST_ASSERT_EQUAL_UINT32(0u, model_report_detail);
    TEST_ASSERT_EQUAL_UINT32(2u, model_layout_count);
    TEST_ASSERT_EQUAL_UINT32(3u, model_needs[0].networks);
    TEST_ASSERT_EQUAL_UINT32(100u, model_net[NETIF_A].speed);
    TEST_ASSERT_EQUAL_UINT32(100u, model_net[NETIF_B].speed);
    TEST_ASSERT_EQUAL_UINT32(500u, model_wdog_ms);
    TEST_ASSERT_EQUAL_UINT32(1u, model_pends);
    TEST_ASSERT_EQUAL_INT32(-1, model_idle_code);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_RUN, fake_ri_reason);
    TEST_ASSERT_EQUAL_INT32((int32_t)LB, es_sched_le());
}

/* LLR-TX-061, LLR-TX-030: a table of the shape of the test table good.bin: two transmit VLs, each
 * with a transmit sampling port (every transmit VL of a checked table has one, rule 0x198), and a
 * receive VL: the layout is made with bodies for both transmit VLs (no 0x197), the start goes
 * on. */
static void test_startup_good_bin_shape(void)
{
    fake_config_reset();
    fake_cfg_global.j_ns[0] = 40000u;
    set_vl(0u, 0x0001u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_NET_A, 64u, 1u);
    set_vl(1u, 0x0002u, (uint8_t)ES_CFG_DIR_RX, (uint8_t)ES_CFG_NET_A, 1518u, 1u);
    set_vl(2u, 0x0003u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_NET_A, 1518u, 1u);
    set_port(0u, "TX_S", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_SAMPLING, 0u, 0u, 17u, 0u);
    set_port(1u, "RX_Q", (uint8_t)ES_CFG_DIR_RX, (uint8_t)ES_CFG_MODE_QUEUING, 1u, 0u, 100u, 4u);
    set_port(2u, "TX_S2", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_SAMPLING, 2u, 0u, 1000u, 0u);
    set_entry(0u, 0u, 0u, (uint8_t)ES_CFG_ACT_TX);
    set_entry(1u, 57u, (uint16_t)ES_CFG_NO_VL, (uint8_t)ES_CFG_ACT_RX);
    set_entry(2u, 114u, 2u, (uint8_t)ES_CFG_ACT_TX);
    start();
    TEST_ASSERT_EQUAL_INT32(-1, model_idle_code);
    TEST_ASSERT_EQUAL_UINT32(1u, model_layout_calls);
    TEST_ASSERT_EQUAL_UINT32(2u, model_layout_count);
    TEST_ASSERT_EQUAL_UINT32(3u, model_needs[0].bodies);         /* nets + 2 */
    TEST_ASSERT_EQUAL_UINT32(3u, model_needs[1].bodies);
}

/* LLR-TX-061: a table with receive VLs only: no layout call, the start goes on. */
static void test_startup_rx_only(void)
{
    fake_config_reset();
    set_vl(0u, 0x0002u, (uint8_t)ES_CFG_DIR_RX, (uint8_t)ES_CFG_NET_A, 1518u, 1u);
    set_entry(0u, 0u, (uint16_t)ES_CFG_NO_VL, (uint8_t)ES_CFG_ACT_RX);
    start();
    TEST_ASSERT_EQUAL_UINT32(0u, model_layout_calls);
    TEST_ASSERT_EQUAL_INT32(-1, model_idle_code);
    pass(false, false, false);
    step(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_kicks);
}

/* LLR-TX-061: the layout does not fit: idle 0x197, nothing started. */
static void test_startup_tx_mem(void)
{
    model_layout_rc = NETIF_RC_NO_MEMORY;
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_IDLE, es_start());
    TEST_ASSERT_EQUAL_INT32(0x197, model_idle_code);
    TEST_ASSERT_FALSE(model_net[NETIF_A].ready);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wdog_ms);
}

/* LLR-TX-059, LLR-TX-062: the accident count read back at the limit: idle 0x1E0. */
static void test_startup_accident_limit(void)
{
    fake_ri_reason = (uint32_t)ES_ACCIDENT_REASON_NETS;
    fake_ri_count = 4u;                  /* count 5 = accident_limit */
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_IDLE, es_start());
    TEST_ASSERT_EQUAL_INT32(0x1E0, model_idle_code);
    TEST_ASSERT_EQUAL_UINT32(0x04000005u, model_idle_detail);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wdog_ms);
}

/* LLR-TX-023, LLR-TX-066: every network fails to start: lost, accident stop NETS at start-up; the
 * watchdog starts and is never kicked; no frame. */
static void test_startup_all_lost(void)
{
    model_net[NETIF_A].start_rc = NETIF_RC_HW_ERROR;
    model_net[NETIF_B].start_rc = NETIF_RC_HW_ERROR;
    start();
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_NETS, fake_ri_reason);
    TEST_ASSERT_EQUAL_UINT32(500u, model_wdog_ms);
    pass(true, false, true);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, model_kicks);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
}

/* ---- periods ---- */

/* Index of the n-th (from 0) wire frame of network net from VL id vl_id; fails when none. */
static uint32_t wire_at(uint32_t net, uint32_t vl_id, uint32_t n)
{
    uint32_t i;
    uint32_t k = 0u;

    for (i = 0u; i < model_wire_count; i++) {
        if ((model_wire[i].net == net) && (model_wire[i].vl_id == vl_id)) {
            if (k == n) {
                return i;
            }
            k++;
        }
    }
    TEST_FAIL_MESSAGE("wire frame not found");
    return 0u;
}

/* Big-endian 16-bit value at body offset off of wire frame w. */
static uint32_t body_u16(const model_frame_t *w, uint32_t off)
{
    return ((uint32_t)w->body[off] << 8) | w->body[off + 1u];
}

/* Body bytes of a wire frame against the message written to port: IPv4 total length 28 + len,
 * UDP source 1000 + port and destination 2000 + port, UDP length 8 + len, first data byte the
 * payload of the write; body length the total, at least 45 (padding). */
static void check_body(const model_frame_t *w, uint32_t port, uint32_t len, uint8_t pl)
{
    const uint32_t total = 28u + len;

    TEST_ASSERT_EQUAL_HEX8(0x45u, w->body[0]);
    TEST_ASSERT_EQUAL_UINT32(total, ((uint32_t)w->body[2] << 8) | w->body[3]);
    TEST_ASSERT_EQUAL_UINT32(1000u + port, ((uint32_t)w->body[20] << 8) | w->body[21]);
    TEST_ASSERT_EQUAL_UINT32(2000u + port, ((uint32_t)w->body[22] << 8) | w->body[23]);
    TEST_ASSERT_EQUAL_UINT32(8u + len, ((uint32_t)w->body[24] << 8) | w->body[25]);
    TEST_ASSERT_EQUAL_HEX8(pl, w->body[28]);
    TEST_ASSERT_EQUAL_HEX8(pl, w->body[31]);
    TEST_ASSERT_EQUAL_UINT32((total < 45u) ? 45u : total, w->body_len);
}

/* LLR-TX-001, 011, 012, 017, 019, 020, 031, 035, 051: one frame per TX entry per network, the same
 * SN on A and B; round robin over the sub-VLs; each message sent once, nothing in the next period
 * without a write; a write there gives one frame; the watchdog kicked at each RX entry. */
static void test_periods(void)
{
    uint32_t i;

    start();
    pass(true, true, true);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(6u, model_wire_count);
    for (i = 0u; i < 6u; i += 2u) {
        TEST_ASSERT_EQUAL_UINT32(NETIF_A, model_wire[i].net);
        TEST_ASSERT_EQUAL_UINT32(NETIF_B, model_wire[i + 1u].net);
        TEST_ASSERT_EQUAL_UINT8(model_wire[i].sn, model_wire[i + 1u].sn);
        TEST_ASSERT_EQUAL_UINT16(model_wire[i].vl_id, model_wire[i + 1u].vl_id);
        TEST_ASSERT_EQUAL_UINT8(0x20u, model_wire[i].iface);
        TEST_ASSERT_EQUAL_UINT8(0x40u, model_wire[i + 1u].iface);
    }
    TEST_ASSERT_EQUAL_UINT16(VLID0, model_wire[0].vl_id);   /* e0: S_ONE (sub-VL 0) */
    TEST_ASSERT_EQUAL_UINT8(0u, model_wire[0].sn);
    TEST_ASSERT_EQUAL_UINT16(VLID1, model_wire[2].vl_id);   /* e1: S_TWO */
    TEST_ASSERT_EQUAL_UINT8(0u, model_wire[2].sn);
    TEST_ASSERT_EQUAL_UINT16(VLID0, model_wire[4].vl_id);   /* e2: Q_ONE (sub-VL 1) */
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[4].sn);
    for (i = 0u; i < 2u; i++) {                             /* bodies, the same on A and B */
        check_body(&model_wire[i], 0u, 20u, 1u);
        check_body(&model_wire[2u + i], 2u, 10u, 1u);
        check_body(&model_wire[4u + i], 1u, 20u, 1u);
        TEST_ASSERT_EQUAL_UINT32(model_wire[2u * i].t_ref, model_wire[(2u * i) + 1u].t_ref);
    }
    TEST_ASSERT_EQUAL_UINT32(2u, model_kicks);
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(6u, model_wire_count);         /* nothing written: nothing sent */
    pass(false, false, true);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(8u, model_wire_count);         /* S_TWO written: once */
    TEST_ASSERT_EQUAL_UINT16(VLID1, model_wire[6].vl_id);
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[6].sn);
    check_body(&model_wire[6], 2u, 10u, 3u);
    TEST_ASSERT_EQUAL_UINT32(model_wire[2].t_ref + (2u * P_TICKS), model_wire[6].t_ref);
    TEST_ASSERT_EQUAL_UINT32(6u, model_kicks);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&es_sched_counts()->late));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&es_sched_counts()->overrun));
    TEST_ASSERT_EQUAL_INT((int)BOARD_IND_RUNNING, (int)model_ind);
}

#define VL_LAST  16384u                  /* its sub-VL 0 is slot 65536 */

/* LLR-TX-011, 021, 030, 031, 073: a table of 16385 VLs, receive VLs but for VL0, VL 16383 (a
 * sampling port in sub-VL 3: slot 65535) and VL 16384 (a sampling port in sub-VL 0, a queuing one in
 * sub-VL 1: slots 65536 and 65537): written, selected and sent on the VL of its own, in turn with
 * VL0, whose sub-VLs 0 and 1 have the slots of VL 16384 taken in 16 bits; the kept start has the
 * span of its VL, the counts are those of the VL. */
static void test_last_vl_indices(void)
{
    const uint8_t a = (uint8_t)ES_CFG_NET_A;
    uint8_t m[10];
    uint32_t t_ref = 0u;
    uint32_t span = 0u;
    uint32_t i;

    for (i = 1u; i < (VL_LAST - 1u); i++) {
        set_vl(i, (uint16_t)(0x1000u + i), (uint8_t)ES_CFG_DIR_RX, a, 64u, 1u);
    }
    set_vl(VL_LAST - 1u, 0x0021u, (uint8_t)ES_CFG_DIR_TX, a, 400u, 4u);
    set_vl(VL_LAST, 0x0022u, (uint8_t)ES_CFG_DIR_TX, a, 600u, 2u);
    set_port(2u, "S_LOW", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_SAMPLING,
             (uint16_t)(VL_LAST - 1u), 3u, 10u, 0u);
    set_port(3u, "S_LAST", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_SAMPLING,
             (uint16_t)VL_LAST, 0u, 10u, 0u);
    set_port(4u, "Q_LAST", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING,
             (uint16_t)VL_LAST, 1u, 10u, 2u);
    set_entry(1u, 3000u, (uint16_t)(VL_LAST - 1u), (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    set_entry(2u, 6000u, (uint16_t)VL_LAST, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    start();
    TEST_ASSERT_EQUAL_UINT32(VL_LAST + 1u, fake_storage.vl_cap);
    TEST_ASSERT_EQUAL_UINT32(3u, model_layout_count);
    TEST_ASSERT_EQUAL_UINT32(1u, es_txport_layout_vl(VL_LAST - 1u));
    TEST_ASSERT_EQUAL_UINT32(2u, es_txport_layout_vl(VL_LAST));
    TEST_ASSERT_EQUAL_UINT32(ES_TXPORT_NONE, es_txport_layout_vl(VL_LAST + 1u));
    TEST_ASSERT_EQUAL_UINT32(65535u, fake_storage.tx_port[2].slot);
    TEST_ASSERT_EQUAL_UINT32(65536u, fake_storage.tx_port[3].slot);
    memset(m, 0x77, sizeof m);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(4u, m, 10u));
    memset(m, 0x66, sizeof m);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(3u, m, 10u));
    pass(false, false, false);
    step(0u);                            /* VL0: nothing written to its ports */
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
    pass(true, true, true);              /* ports 0, 1 and 2 */
    step(0u);
    step(0u);
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);
    check_body(&model_wire[wire_at(NETIF_A, 0x0021u, 0u)], 2u, 10u, 2u);
    check_body(&model_wire[wire_at(NETIF_A, 0x0022u, 0u)], 3u, 10u, 0x66u);
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_A, &t_ref, &span));
    TEST_ASSERT_EQUAL_UINT32(fake_storage.span[VL_LAST], span);
    TEST_ASSERT_EQUAL_UINT32(174u, span);            /* up(10000 + 80 x 600 ns) */
    pass(false, false, false);           /* a fresh liveness stamp */
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, 0x0021u));
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_A, 0x0022u));
    check_body(&model_wire[wire_at(NETIF_A, 0x0022u, 1u)], 4u, 10u, 0x77u);
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[wire_at(NETIF_A, 0x0022u, 1u)].sn);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, VLID0));
    model_net[NETIF_A].mode = MODEL_REFUSE;
    pass(false, false, true);
    period(0u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&es_tx_vl_counts(VL_LAST - 1u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&es_tx_vl_counts(VL_LAST)->not_started));
    TEST_ASSERT_NULL(es_tx_vl_counts(VL_LAST + 1u));
}

/* One start-up in the present storage (no new one) and one period with every port written. */
static void start_again(void)
{
    model_reset();
    fake_board_reset();
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_OK, es_start());
    payload = 1u;
    pass(true, fake_cfg_global.port_count > 1u, fake_cfg_global.port_count > 2u);
    period(0u);
}

/* LLR-TX-065: start-ups with different tables in one storage, its arrays as the start-up before
 * left them, with messages not sent and a network lost: the small table (VL0, port 0), the whole
 * one, the small one and the whole one again; each run the same as the first with its table. */
static void test_start_again(void)
{
    uint32_t run;

    start();                             /* storage of the whole table */
    pass(true, true, true);
    for (run = 0u; run < 4u; run++) {
        const bool small = ((run % 2u) == 0u);

        fake_cfg_global.vl_count = small ? 1u : 2u;
        fake_cfg_global.port_count = small ? 1u : 3u;
        fake_cfg_entry[1].vl_index = small ? (uint16_t)ES_CFG_NO_VL : 1u;
        fake_cfg_entry[1].actions = small ? (uint8_t)ES_CFG_ACT_RX :
                                            (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX);
        start_again();
        TEST_ASSERT_EQUAL_UINT32(small ? 1u : 2u, model_layout_count);
        TEST_ASSERT_EQUAL_UINT32(small ? 2u : 6u, model_wire_count);
        check_body(&model_wire[0], 0u, 20u, 1u);
        TEST_ASSERT_EQUAL_UINT8(0u, model_wire[0].sn);
        if (small) {
            TEST_ASSERT_NULL(vlc(1u));
        } else {
            check_body(&model_wire[2], 2u, 10u, 1u);
            TEST_ASSERT_EQUAL_UINT8(0u, model_wire[2].sn);
            check_body(&model_wire[4], 1u, 20u, 1u);
            TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u)->not_started));
        }
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->uncertain));
        model_net[NETIF_A].mode = MODEL_HELD;
        pass(true, !small, !small);      /* left over: messages, frames, A lost */
        period(0u);
        TEST_ASSERT_EQUAL_UINT32(1u, es_tx_lost());
        TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->uncertain));
    }
}

/* LLR-TX-012, 020, 026, 029, 067: left on A, B refused (not ready): the SN is spent, B sees a gap
 * without a drop of its own (skipped counted, no not-sent). */
static void test_asymmetric(void)
{
    start();
    model_net[NETIF_B].mode = MODEL_REFUSE;
    pass(true, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, VLID0));
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_B, ANY));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_B)->unavailable));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_B)->not_sent));
    model_net[NETIF_B].mode = MODEL_SEND;
    pass(true, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_B, VLID0));
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[model_wire_count - 1u].sn);   /* B: 0 missing */
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->skipped[NETIF_B]));
}

/* LLR-TX-020, 029, 035: started on no network (both not ready): the sampling message stays in its
 * port, counted not started at each VL0 entry, replaced by a newer write; with both ready it goes
 * once, the newer message, with SN 0 (no gap). */
static void test_not_started_no_network(void)
{
    start();
    model_net[NETIF_A].mode = MODEL_REFUSE;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    pass(true, false, false);            /* payload 1 */
    period(0u);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(0u)->not_started));   /* e0 and e2 */
    pass(true, false, false);            /* payload 2 replaces it */
    period(0u);
    TEST_ASSERT_EQUAL_UINT64(4u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
    model_net[NETIF_A].mode = MODEL_SEND;
    model_net[NETIF_B].mode = MODEL_SEND;
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_A, VLID0) + model_wire_n(NETIF_B, VLID0));
    TEST_ASSERT_EQUAL_UINT16(VLID0, model_wire[0].vl_id);
    TEST_ASSERT_EQUAL_UINT8(0u, model_wire[0].sn);
    TEST_ASSERT_EQUAL_UINT8(0u, model_wire[1].sn);
    check_body(&model_wire[0], 0u, 20u, 2u);
    check_body(&model_wire[1], 0u, 20u, 2u);
    TEST_ASSERT_EQUAL_UINT64(4u, count64_read(&vlc(0u)->not_started));
    pass(false, false, false);
    period(0u);                          /* sent once: nothing more on VL0 */
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_A, VLID0) + model_wire_n(NETIF_B, VLID0));
}

/* LLR-TX-020, HLR-TX-044: queuing port during an outage: the FIFO head stays, the port fills, the
 * write after queue_depth (4) messages gets ES_TXPORT_RC_OVERFLOW; with the networks ready the 4
 * messages go in write order with consecutive SNs, and a write is accepted again. */
static void test_queuing_outage_overflow(void)
{
    uint32_t i;

    start();
    model_net[NETIF_A].mode = MODEL_REFUSE;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    for (i = 0u; i < 4u; i++) {
        pass(false, true, false);        /* payloads 1 to 4 */
        period(0u);
    }
    TEST_ASSERT_EQUAL_UINT64(8u, count64_read(&vlc(0u)->not_started));
    w_q_rc = ES_TXPORT_RC_OVERFLOW;
    pass(false, true, false);            /* payload 5: refused */
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
    model_net[NETIF_A].mode = MODEL_SEND;
    model_net[NETIF_B].mode = MODEL_SEND;
    pass(false, false, false);
    period(0u);
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(8u, model_wire_count);
    for (i = 0u; i < 4u; i++) {
        TEST_ASSERT_EQUAL_UINT32(NETIF_A, model_wire[2u * i].net);
        TEST_ASSERT_EQUAL_UINT16(VLID0, model_wire[2u * i].vl_id);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)i, model_wire[2u * i].sn);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)i, model_wire[(2u * i) + 1u].sn);
        check_body(&model_wire[2u * i], 1u, 20u, (uint8_t)(i + 1u));
        check_body(&model_wire[(2u * i) + 1u], 1u, 20u, (uint8_t)(i + 1u));
    }
    w_q_rc = ES_TXPORT_RC_OK;
    pass(false, true, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(10u, model_wire_count);
}

/* LLR-TX-014, LLR-TX-021: gate (A) through es_sched and es_tx: entry e1 (VL1) 50 ticks after e0
 * (VL0, up(f(200)) = 78 ticks), start reference 10 ticks after the call: the VL1 frame is refused
 * on both networks (spacing, d = 40 below 78), not on the wire, counted not started; with e1 at
 * 10 + 78 ticks (d = 78, the span) it starts. */
static void test_spacing_gate(void)
{
    model_start_delay = 10u;
    set_entry(1u, 50u, 1u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    start();
    pass(true, false, true);
    step(0u);                            /* e0: VL0 on A and B */
    step(0u);                            /* e1: VL1 refused */
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_A, VLID1));
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_B, VLID1));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->spacing));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_B)->spacing));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_started));
    TEST_ASSERT_EQUAL_UINT32(model_now + 10u - 50u, model_wire[0].t_ref);

    model_reset();
    fake_board_reset();
    table();
    model_start_delay = 10u;
    set_entry(1u, 88u, 1u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    start();
    pass(true, false, true);
    step(0u);
    step(0u);                            /* d = 78: started */
    TEST_ASSERT_EQUAL_UINT32(4u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, VLID1));
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_B, VLID1));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->spacing));
    TEST_ASSERT_EQUAL_UINT32(88u, model_wire[2].t_ref - model_wire[0].t_ref);
}

/* e1 (VL1, lmax 300) started late ticks after its scheduled time, e2 (VL0) scheduled gap ticks
 * after e1 and handled on time: returns the starts of e2 that gate (A) let through (A + B), the
 * others counted as spacing skips, one per network. */
static uint32_t started_after_gap(uint32_t gap, uint32_t late)
{
    uint32_t started;
    uint32_t skips;

    setUp();
    set_entry(2u, 3000u + gap, 0u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    start();
    pass(true, true, true);
    step(0u);
    step(late);
    TEST_ASSERT_EQUAL_UINT32(4u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->spacing));
    step(0u);
    started = model_wire_count - 4u;
    skips = (uint32_t)(count64_read(&netc(NETIF_A)->spacing) +
                       count64_read(&netc(NETIF_B)->spacing));
    TEST_ASSERT_EQUAL_UINT32(2u, started + skips);
    TEST_ASSERT_EQUAL_UINT64((started == 0u) ? 1u : 0u, count64_read(&vlc(0u)->not_started));
    if (started != 0u) {
        TEST_ASSERT_EQUAL_UINT32(gap - late, model_wire[4].t_ref - model_wire[2].t_ref);
    }
    return started;
}

/* LLR-TX-014, LLR-TX-021, HLR-TX-039: the last start exactly up(f(300)) = 102 ticks back: started
 * on A and B; one tick less: skipped on both. */
static void test_spacing_frame_time(void)
{
    TEST_ASSERT_EQUAL_UINT32(2u, started_after_gap(102u, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, started_after_gap(101u, 0u));
}

/* LLR-TX-014, LLR-TX-021, HLR-TX-039: a table gap of exactly up(T(300)) = 123 ticks, T(x) = f(x) +
 * m of the board (the limit of rule 0x192): the second start comes up to m = 21 ticks early against
 * the first one without a skip; one tick more is skipped. */
static void test_spacing_table_gap(void)
{
    const uint32_t gap = ((board_tx_time_ns(300u, 1u) * 3u) + 999u) / 1000u;
    uint32_t early;

    TEST_ASSERT_EQUAL_UINT32(123u, gap);
    for (early = 0u; early <= 21u; early++) {
        TEST_ASSERT_EQUAL_UINT32(2u, started_after_gap(gap, early));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, started_after_gap(gap, 22u));
}

/* LLR-TX-028, LLR-TX-020, 067: a frame not taken is replaced at the next start, never sent, counted
 * per network and VL; left on B: not repeated; started on A only: the same message goes at the next
 * entry of the VL with the same SN, once. */
static void test_not_taken(void)
{
    start();
    model_net[NETIF_A].mode = MODEL_NOT_TAKEN;
    pass(true, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_A, ANY));
    model_net[NETIF_A].mode = MODEL_SEND;
    pass(true, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].dropped);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->not_sent));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->not_sent[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, VLID0));
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[model_wire_count - 2u].sn);
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_B, VLID0));
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
    model_net[NETIF_A].mode = MODEL_NOT_TAKEN;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    pass(true, false, false);            /* payload 3 */
    step(0u);                            /* e0: SN 2 on A, not taken */
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, VLID0));
    model_net[NETIF_A].mode = MODEL_SEND;
    step(0u);
    step(0u);                            /* e2: the same message, SN 2 */
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_A, VLID0));
    TEST_ASSERT_EQUAL_UINT8(2u, model_wire[wire_at(NETIF_A, VLID0, 1u)].sn);
    check_body(&model_wire[wire_at(NETIF_A, VLID0, 1u)], 0u, 20u, 3u);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(0u)->not_sent[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_A, VLID0));
}

/* LLR-TX-067, LLR-TX-017, HLR-TX-024: nothing taken on A and B after the reset and again later,
 * each time in the slots of a whole period: after the outage the numbers on each wire go on without
 * a gap, from 0, every queuing message goes once in write order and of the sampling port the last
 * message written before each entry on which a frame is sent. */
static void test_sn_no_gap_after_outage(void)
{
    static const uint8_t two[4] = { 2u, 4u, 5u, 6u };    /* S_TWO: 1 and 3 replaced */
    uint32_t i;
    uint32_t k;

    start();
    for (i = 0u; i < 4u; i++) {          /* outages: periods 0 and 2 */
        model_net[NETIF_A].mode = ((i % 2u) == 0u) ? MODEL_NOT_TAKEN : MODEL_SEND;
        model_net[NETIF_B].mode = model_net[NETIF_A].mode;
        pass(false, true, true);         /* payloads 1 to 4 */
        period(0u);
    }
    for (i = 0u; i < 2u; i++) {
        pass(false, false, true);        /* payloads 5 and 6 */
        period(0u);
    }
    TEST_ASSERT_TRUE(count64_read(&vlc(0u)->not_sent[NETIF_A]) >= 4u);
    TEST_ASSERT_TRUE(count64_read(&vlc(1u)->not_sent[NETIF_B]) >= 2u);
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
    for (k = 0u; k < 2u; k++) {
        const netif_id_t net = (k == 0u) ? NETIF_A : NETIF_B;

        TEST_ASSERT_EQUAL_UINT32(4u, model_wire_n(net, VLID0));
        TEST_ASSERT_EQUAL_UINT32(4u, model_wire_n(net, VLID1));
        for (i = 0u; i < 4u; i++) {
            TEST_ASSERT_EQUAL_UINT8((uint8_t)i, model_wire[wire_at(net, VLID0, i)].sn);
            TEST_ASSERT_EQUAL_UINT8((uint8_t)i, model_wire[wire_at(net, VLID1, i)].sn);
            check_body(&model_wire[wire_at(net, VLID0, i)], 1u, 20u, (uint8_t)(i + 1u));
            check_body(&model_wire[wire_at(net, VLID1, i)], 2u, 10u, two[i]);
        }
    }
}

/* LLR-TX-037, LLR-TX-020, HLR-TX-030: a queuing port of queue_depth 1, VL0 the only VL with
 * entries: no entry of another VL reads the result between two entries of VL0, so the write of
 * message k + 1 finds message k still in flight. Each entry has a frame, every message goes once in
 * write order; the second write of a pass is refused. */
static void test_queue_depth_1_every_slot(void)
{
    uint8_t m[20];
    uint32_t k;

    set_port(1u, "Q_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING, 0u, 1u, 100u, 1u);
    set_entry(1u, 3000u, 0u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    start();
    for (k = 0u; k < 24u; k++) {
        memset(m, (int)(0x10u + k), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 20u));
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 20u));
        pass(false, false, false);
        step(0u);
        TEST_ASSERT_EQUAL_UINT32(k + 1u, model_wire_n(NETIF_A, VLID0));
        check_body(&model_wire[wire_at(NETIF_A, VLID0, k)], 1u, 20u, (uint8_t)(0x10u + k));
        TEST_ASSERT_EQUAL_UINT8((uint8_t)k, model_wire[wire_at(NETIF_B, VLID0, k)].sn);
    }
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
}

/* LLR-TX-067, 031, 045, 047: queuing port with two messages of two fragments on A only, the first
 * attempt of each fragment not taken: every fragment goes at the next entry of the VL, in FIFO and
 * fragment order, with its identification and offset; the SNs have no gap for the frames that never
 * left. */
static void test_not_taken_queuing_order(void)
{
    static uint8_t m[300];
    uint32_t i;

    set_port(1u, "Q_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING, 0u, 1u, 300u, 4u);
    start();
    model_net[NETIF_B].mode = MODEL_REFUSE;
    for (i = 0u; i < 2u; i++) {
        memset(m, (int)(0x30u + i), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 300u));
    }
    for (i = 0u; i < 4u; i++) {
        pass(false, false, false);
        model_net[NETIF_A].mode = MODEL_NOT_TAKEN;
        step(0u);                        /* e0: not taken */
        TEST_ASSERT_EQUAL_UINT32(i, model_wire_count);
        model_net[NETIF_A].mode = MODEL_SEND;
        step(0u);
        step(0u);                        /* e2: the same fragment */
        TEST_ASSERT_EQUAL_UINT32(i + 1u, model_wire_count);
    }
    for (i = 0u; i < 4u; i++) {
        const model_frame_t *f = &model_wire[i];

        TEST_ASSERT_EQUAL_UINT8((uint8_t)i, f->sn);
        TEST_ASSERT_EQUAL_UINT32(i / 2u, body_u16(f, 4u));
        TEST_ASSERT_EQUAL_HEX16(((i % 2u) == 0u) ? 0x2000u : 20u, body_u16(f, 6u));
        TEST_ASSERT_EQUAL_HEX8(0x30u + (i / 2u), f->body[28]);
    }
    TEST_ASSERT_EQUAL_UINT64(4u, count64_read(&vlc(0u)->not_sent[NETIF_A]));
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(4u, model_wire_count);
}

/* LLR-TX-037, 067, HLR-TX-030: the port holds queue_depth (4) messages not yet started: overflow;
 * the start of message 1 gives room for one more, not taken: 5 messages not started are held and
 * the next write is refused until message 1 is started again; nothing lost, write order kept. */
static void test_not_taken_queue_depth(void)
{
    uint8_t m[20];
    uint32_t i;

    memset(m, 0x50, sizeof m);
    start();
    model_net[NETIF_A].mode = MODEL_NOT_TAKEN;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    for (i = 0u; i < 4u; i++) {
        pass(false, true, false);        /* payloads 1 to 4 */
    }
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 20u));
    step(0u);                            /* e0: message 1 started, not taken, result open */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 20u));
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 20u));
    model_net[NETIF_A].mode = MODEL_REFUSE;
    step(0u);                            /* e1 (VL1): not taken */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 20u));
    step(0u);                            /* e2: not started */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 20u));
    model_net[NETIF_A].mode = MODEL_SEND;
    pass(false, false, false);
    step(0u);                            /* e0: message 1 on the wire, 4 not started */
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_count);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 20u));
    step(0u);                            /* e1: it left: no change, it did not count */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 20u));
    step(0u);                            /* e2: message 2 started */
    m[0] = 0x51u;
    m[3] = 0x51u;
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 20u));
    for (i = 0u; i < 2u; i++) {
        pass(false, false, false);
        period(0u);
    }
    TEST_ASSERT_EQUAL_UINT32(6u, model_wire_count);
    for (i = 0u; i < 6u; i++) {
        check_body(&model_wire[i], 1u, 20u, (i < 4u) ? (uint8_t)(i + 1u) : (uint8_t)(0x4Cu + i));
    }
}

/* LLR-TX-067, 020: started on A and B, not taken on A, left on B: sent: once on the wire, not
 * repeated; the next message has the next SN on both, A sees a gap. */
static void test_left_on_one_network(void)
{
    start();
    model_net[NETIF_A].mode = MODEL_NOT_TAKEN;
    pass(true, false, false);
    step(0u);
    model_net[NETIF_A].mode = MODEL_SEND;
    step(0u);
    step(0u);
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT32(NETIF_B, model_wire[0].net);
    pass(true, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(3u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[1].sn);
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[2].sn);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->not_sent[NETIF_A]));
}

/* Number of the bodies of S_ONE (bodies 0 to 3 of VL0) whose first data byte is pl. */
static uint32_t one_bodies(uint8_t pl)
{
    uint32_t n = 0u;
    uint32_t b;

    for (b = 0u; b < 4u; b++) {
        n += (netif_tx_body(0u, b)[28] == pl) ? 1u : 0u;
    }
    return n;
}

/* The frame started on A only, which then holds it or (bus_error) halts: A lost, the message is
 * finished: never on B, the next message goes there with the next SN; its body stays taken by A (no
 * newer write uses it) until A is stopped and the next handler run releases it. */
static void lost_other_network(bool bus_error)
{
    uint8_t m[20];
    uint32_t i;

    start();
    model_net[NETIF_A].mode = MODEL_HELD;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    pass(true, false, false);            /* payload 1 */
    step(0u);                            /* e0: started on A, not finished */
    if (bus_error) {
        model_net[NETIF_A].mode = MODEL_BUS_ERROR;
    }
    model_net[NETIF_B].mode = MODEL_SEND;
    step(0u);                            /* e1: A lost */
    TEST_ASSERT_EQUAL_UINT32(0x1u, es_tx_lost());
    TEST_ASSERT_EQUAL_UINT64(bus_error ? 0u : 1u, count64_read(&netc(NETIF_A)->held));
    step(0u);                            /* e2: nothing ready, not on B */
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    for (i = 0u; i < 6u; i++) {
        memset(m, (int)(0x60u + i), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(0u, m, 20u));
        TEST_ASSERT_EQUAL_UINT32(1u, one_bodies(1u));
    }
    pass(false, false, false);           /* A stopped */
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].stops);
    step(0u);                            /* e0: released; the last write on B */
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT32(NETIF_B, model_wire[0].net);
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[0].sn);
    check_body(&model_wire[0], 0u, 20u, 0x65u);
    for (i = 0u; i < 6u; i++) {
        memset(m, (int)(0x70u + i), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(0u, m, 20u));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, one_bodies(1u));
    step(0u);
    step(0u);                            /* e2 */
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT8(2u, model_wire[1].sn);
    check_body(&model_wire[1], 0u, 20u, 0x75u);
}

/* LLR-TX-067, 022, 024, 032, HLR-TX-043: the frame held by the only network that started it. */
static void test_held_other_network(void)
{
    lost_other_network(false);
}

/* LLR-TX-067, 022, 024, 032, HLR-TX-043: the same for a bus error halt found by the left query. */
static void test_hw_error_other_network(void)
{
    lost_other_network(true);
}

/* Write a message of 20 bytes pl to Q_ONE, expecting rc. */
static void q_write(uint8_t pl, int32_t rc)
{
    uint8_t m[20];

    memset(m, pl, sizeof m);
    TEST_ASSERT_EQUAL_INT32(rc, es_txport_write(1u, m, 20u));
}

/* The next ready frame of Q_ONE (VL0 sub-VL 1) is the message pl. */
static void q_ready(uint8_t pl)
{
    es_txport_frame_t f = { { 0u, 0u, 0u }, 0u };

    TEST_ASSERT_TRUE(es_txport_ready(0u, 1u, &f));
    TEST_ASSERT_EQUAL_HEX8(pl, netif_tx_body(f.frame.vl, f.frame.body)[28]);
}

/* Three queuing messages on A and B; the first one started on both: bad holds it or (bus) halts,
 * good sends it or (good_nt) does not take it. Message 1 never again as a new frame, at most once
 * on the wire of good, 2 and 3 follow there once each with the next numbers. The VL counts message
 * 1 without a certain result unless good (A, read first) sent it. */
static void bad_one_of_two(netif_id_t bad, bool bus, bool good_nt)
{
    const netif_id_t good = (bad == NETIF_A) ? NETIF_B : NETIF_A;
    const uint32_t first = good_nt ? 1u : 0u;
    uint32_t i;

    start();
    for (i = 0u; i < 3u; i++) {
        q_write((uint8_t)(0x41u + i), ES_TXPORT_RC_OK);
    }
    pass(false, false, false);
    model_net[bad].mode = MODEL_HELD;
    model_net[good].mode = good_nt ? MODEL_NOT_TAKEN : MODEL_SEND;
    step(0u);                            /* e0: message 1 on A and B */
    if (bus) {
        model_net[bad].mode = MODEL_BUS_ERROR;
    }
    model_net[good].mode = MODEL_SEND;
    step(0u);                            /* e1: both results */
    TEST_ASSERT_EQUAL_UINT32((uint32_t)1u << bad, es_tx_lost());
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(bad)->lost));
    TEST_ASSERT_EQUAL_UINT64(bus ? 0u : 1u, count64_read(&netc(bad)->held));
    TEST_ASSERT_TRUE(es_tx_degraded());
    TEST_ASSERT_FALSE(es_accident_latched());
    q_ready(0x42u);
    step(0u);                            /* e2: message 2 */
    for (i = 0u; i < 2u; i++) {
        pass(false, false, false);
        period(0u);
    }
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(bad, ANY));
    TEST_ASSERT_EQUAL_UINT32(3u - first, model_wire_n(good, ANY));
    for (i = first; i < 3u; i++) {
        const model_frame_t *f = &model_wire[wire_at(good, VLID0, i - first)];

        TEST_ASSERT_EQUAL_UINT8((uint8_t)i, f->sn);
        check_body(f, 1u, 20u, (uint8_t)(0x41u + i));
    }
    TEST_ASSERT_EQUAL_UINT64(good_nt ? 1u : 0u, count64_read(&vlc(0u)->not_sent[good]));
    TEST_ASSERT_EQUAL_UINT64(((bad == NETIF_A) || good_nt) ? 1u : 0u,
                             count64_read(&vlc(0u)->uncertain));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u)->uncertain));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_INT((int)BOARD_IND_DEGRADED, (int)model_ind);
}

/* LLR-TX-067, 022, 026, 029, 031, HLR-TX-024, HLR-TX-043: bad_one_of_two() with A or B bad, held
 * or bus error, left or not taken on the other network. */
static void test_bad_one_of_two(void)
{
    uint32_t i;

    for (i = 0u; i < 8u; i++) {
        setUp();
        bad_one_of_two(((i & 1u) == 0u) ? NETIF_A : NETIF_B, (i & 2u) != 0u, (i & 4u) != 0u);
    }
}

/* VL0 on A only, VL1 on B only; the first of four queuing messages of VL0 held by A or (bus) A
 * halted: it is finished: the port has room for one message more and presents message 2, which
 * waits for its lost network; VL1 goes on on B without a gap. */
static void bad_only_network(bool bus)
{
    uint32_t i;

    fake_cfg_vl[0].networks = (uint8_t)ES_CFG_NET_A;
    fake_cfg_vl[1].networks = (uint8_t)ES_CFG_NET_B;
    start();
    for (i = 0u; i < 4u; i++) {
        q_write((uint8_t)(0x41u + i), ES_TXPORT_RC_OK);
    }
    pass(false, false, true);            /* S_TWO on VL1 */
    model_net[NETIF_A].mode = MODEL_HELD;
    step(0u);                            /* e0: message 1 on A */
    if (bus) {
        model_net[NETIF_A].mode = MODEL_BUS_ERROR;
    }
    step(0u);                            /* e1: VL1 on B */
    step(0u);                            /* e2: A lost, message 2 not started */
    TEST_ASSERT_EQUAL_UINT32(0x1u, es_tx_lost());
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->lost));
    TEST_ASSERT_EQUAL_UINT64(bus ? 0u : 1u, count64_read(&netc(NETIF_A)->held));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->not_started));
    q_ready(0x42u);
    q_write(0x45u, ES_TXPORT_RC_OK);
    q_write(0x46u, ES_TXPORT_RC_OVERFLOW);
    for (i = 0u; i < 2u; i++) {
        pass(false, false, true);
        period(0u);
    }
    q_ready(0x42u);
    TEST_ASSERT_TRUE(es_tx_degraded());
    TEST_ASSERT_FALSE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_A, ANY));
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_B, VLID0));
    TEST_ASSERT_EQUAL_UINT32(3u, model_wire_n(NETIF_B, VLID1));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->uncertain));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u)->uncertain));
    for (i = 0u; i < 3u; i++) {
        TEST_ASSERT_EQUAL_UINT8((uint8_t)i, model_wire[wire_at(NETIF_B, VLID1, i)].sn);
    }
}

/* LLR-TX-067, 013, 022, 029, 031, 037, HLR-TX-043: bad_only_network() held and bus error. */
static void test_bad_only_network(void)
{
    bad_only_network(false);
    setUp();
    bad_only_network(true);
}

/* LLR-TX-067, 022, 066, HLR-TX-043: the last network: message 1 left on B (A lost), message 2 held
 * by B or B halted: message 2 is finished, then the accident stop NETS; no frame and no kick after
 * it. */
static void test_bad_last_network(void)
{
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        uint32_t kicks;

        setUp();
        start();
        q_write(0x41u, ES_TXPORT_RC_OK);
        q_write(0x42u, ES_TXPORT_RC_OK);
        q_write(0x43u, ES_TXPORT_RC_OK);
        pass(false, false, false);
        model_net[NETIF_A].mode = MODEL_HELD;
        step(0u);                        /* e0: message 1 on A (held) and B */
        step(0u);                        /* e1: A lost */
        model_net[NETIF_B].mode = MODEL_HELD;
        step(0u);                        /* e2: message 2 on B */
        TEST_ASSERT_FALSE(es_accident_latched());
        if (i == 1u) {
            model_net[NETIF_B].mode = MODEL_BUS_ERROR;
        }
        pass(false, false, false);
        step(0u);                        /* e0: B lost */
        TEST_ASSERT_EQUAL_UINT32(0x3u, es_tx_lost());
        TEST_ASSERT_TRUE(es_accident_latched());
        TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_NETS, fake_ri_reason);
        TEST_ASSERT_EQUAL_UINT64((i == 1u) ? 0u : 1u, count64_read(&netc(NETIF_B)->held));
        TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_B)->lost));
        TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(0u)->uncertain));     /* both messages */
        q_ready(0x43u);
        kicks = model_kicks;
        pass(false, false, false);
        step(0u);
        step(0u);
        TEST_ASSERT_EQUAL_UINT32(kicks, model_kicks);
        TEST_ASSERT_EQUAL_UINT32(1u, model_wire_count);
        check_body(&model_wire[0], 1u, 20u, 0x41u);
    }
}

/* ---- frame memory and port behaviour after a result that is not certain ---- */

/* What A does with the frame it took. */
typedef enum {
    BAD_HELD = 0,                        /* not released: A lost */
    BAD_BUS,                             /* bus error halt: A lost */
    BAD_NOT_READY,                       /* not ready: never lost, never stopped */
    BAD_KINDS
} bad_kind_t;

/* After the start of the frame on A (mode MODEL_HELD). */
static void a_goes_bad(bad_kind_t kind)
{
    if (kind == BAD_BUS) {
        model_net[NETIF_A].mode = MODEL_BUS_ERROR;
    } else if (kind == BAD_NOT_READY) {
        model_net[NETIF_A].ready = false;
    } else {
        /* held: the mode */
    }
}

/* B at the start of that frame: sends it, does not take it, refuses it (not ready). */
#define B_CASES  3u
static const model_mode_t b_case[B_CASES] = { MODEL_SEND, MODEL_NOT_TAKEN, MODEL_REFUSE };

static uint32_t kp_accepted;             /* queuing messages accepted */
static uint8_t kp_pl;                    /* first byte of the last message written to the port */
static const uint8_t *kp_body;           /* body piece A keeps */

/* Frames on the wire of B with first data byte pl (pl 0: any) of UDP source port src. */
static uint32_t on_b(uint32_t src, uint8_t pl)
{
    uint32_t n = 0u;
    uint32_t i;

    for (i = 0u; i < model_wire_count; i++) {
        const model_frame_t *f = &model_wire[i];

        if ((f->net == NETIF_B) && (body_u16(f, 20u) == src) &&
            ((pl == 0u) || (f->body[28] == pl))) {
            n++;
        }
    }
    return n;
}

/* A write of 10 bytes pl to port: a sampling write always accepted, a queuing one exactly with
 * fewer than queue_depth (4) messages not started (every message of Q_ONE is on the wire of B at
 * its start), so none is refused for the body A keeps. */
static void kp_write(uint32_t port, uint8_t pl)
{
    uint8_t m[10];
    const bool room = (port != 1u) || ((kp_accepted - on_b(1001u, 0u)) < 4u);

    memset(m, pl, sizeof m);
    TEST_ASSERT_EQUAL_INT32(room ? ES_TXPORT_RC_OK : ES_TXPORT_RC_OVERFLOW,
                            es_txport_write(port, m, 10u));
    if (room && (port == 1u)) {
        kp_accepted++;
    }
    held_unchanged();
}

/* The next message (0x81 to 0xFF, again from 0x80) to port. */
static void kp_next(uint32_t port)
{
    kp_pl = (uint8_t)(0x80u | (kp_pl + 1u));
    kp_write(port, kp_pl);
}

/* n schedule steps, before each two writes to port and one to a port of the other VL. */
static void kp_steps(uint32_t port, uint32_t n)
{
    uint32_t i;

    for (i = 0u; i < n; i++) {
        kp_next(port);
        kp_next(port);
        kp_write((port == 2u) ? 1u : 2u, 0x7Eu);
        step(0u);
        TEST_ASSERT_TRUE(model_pieces_same(NETIF_A));
    }
}

/* 12 entries 1 ms apart: VL1 at 1, 4, 7, 10, VL0 at the others, RX at all but the first. Message
 * 0x41 of port started on A and B, left on B; A goes bad. Writes to port at every step, for Q_ONE
 * more than its 7 bodies, so its use ring goes round to the body A keeps; none in the last 3
 * entries of the period, so Q_ONE has room then. */
static void kp_begin(uint32_t port, bad_kind_t kind)
{
    const uint32_t first = (port == 2u) ? 1u : 0u;       /* entry of the VL of port */
    uint32_t i;

    setUp();
    for (i = 0u; i < 12u; i++) {
        set_entry(i, 3000u * i, ((i % 3u) == 1u) ? 1u : 0u,
                  (uint8_t)(ES_CFG_ACT_TX | ((i == 0u) ? 0u : ES_CFG_ACT_RX)));
    }
    start();
    kp_accepted = 0u;
    kp_pl = 0x80u;
    pass(false, false, false);
    kp_write(port, 0x41u);
    for (i = 0u; i < first; i++) {
        step(0u);
    }
    model_net[NETIF_A].mode = MODEL_HELD;
    step(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].accepted);
    TEST_ASSERT_EQUAL_UINT32(1u, on_b(1000u + port, 0x41u));
    kp_body = netif_tx_body(model_started[NETIF_A].vl, model_started[NETIF_A].body);
    a_goes_bad(kind);
    kp_steps(port, 8u - first);
    TEST_ASSERT_TRUE((port != 1u) || (kp_accepted > 7u));
    for (i = 0u; i < 3u; i++) {
        step(0u);
    }
    TEST_ASSERT_TRUE(model_pieces_same(NETIF_A));
    TEST_ASSERT_TRUE(model_wire_n(NETIF_B, ANY) > 6u);
}

/* The body A kept is used by one of the next 4 writes to port (a sampling port has 4 bodies; the
 * queuing port uses it at once). The message never went again. */
static void kp_reused(uint32_t port)
{
    uint32_t k;

    TEST_ASSERT_EQUAL_HEX8(0x41u, kp_body[28]);
    for (k = 0u; (k < 4u) && (kp_body[28] == 0x41u); k++) {
        kp_next(port);
    }
    TEST_ASSERT_EQUAL_HEX8(kp_pl, kp_body[28]);
    TEST_ASSERT_TRUE((port != 1u) || (k == 1u));
    TEST_ASSERT_EQUAL_UINT32(1u, on_b(1000u + port, 0x41u));
}

/* LLR-TX-032, 017, 022, 024, 054, HLR-TX-043: a frame of each port finished while A holds it or is
 * halted: header piece, body and number byte as at its start through all writes and starts on B
 * before netif_stop(A); a handler run that preempts the stop does not release the body, and it is
 * not used after the stop either, until the next handler run has released it; then it is used
 * again. */
static void test_pieces_lost_network(void)
{
    uint32_t c;

    for (c = 0u; c < 6u; c++) {
        const uint32_t port = c / 2u;
        uint32_t k;

        kp_begin(port, ((c % 2u) == 0u) ? BAD_HELD : BAD_BUS);
        TEST_ASSERT_EQUAL_UINT32(0x1u, es_tx_lost());
        TEST_ASSERT_EQUAL_UINT32(0u, model_net[NETIF_A].stops);
        stop_preempted = true;
        pass(false, false, false);
        TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].stops);
        TEST_ASSERT_EQUAL_UINT32(0x1u, es_main_stopped());
        for (k = 0u; k < ((port == 1u) ? 2u : 6u); k++) {
            kp_next(port);
            TEST_ASSERT_TRUE(model_pieces_same(NETIF_A));
        }
        step(0u);                        /* released */
        TEST_ASSERT_TRUE(model_pieces_same(NETIF_A));
        kp_reused(port);
        TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].accepted);
        TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_A, ANY));
    }
}

/* LLR-TX-032, 015, 016, 017, 028, HLR-TX-043: the same with A not ready after the start: not lost,
 * never stopped, never started; the three pieces unchanged for three more periods of writes and
 * starts on B, no write refused for the body. A usable again: the frame released, or not taken and
 * removed by the next start: the body is used again, the frame never sent by A. */
static void test_pieces_not_ready(void)
{
    uint32_t c;

    for (c = 0u; c < 6u; c++) {
        const uint32_t port = c / 2u;
        const bool not_taken = ((c % 2u) != 0u);
        uint32_t i;

        kp_begin(port, BAD_NOT_READY);
        for (i = 0u; i < 3u; i++) {
            pass(false, false, false);
            kp_steps(port, 12u);
        }
        TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
        TEST_ASSERT_FALSE(es_tx_degraded());
        TEST_ASSERT_EQUAL_UINT32(0u, model_net[NETIF_A].stops);
        TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].accepted);
        TEST_ASSERT_TRUE(count64_read(&netc(NETIF_A)->unavailable) > 30u);
        model_net[NETIF_A].ready = true;
        model_net[NETIF_A].mode = MODEL_SEND;
        model_net[NETIF_A].pending = not_taken ? MODEL_PENDING_NOT_TAKEN : MODEL_PENDING_NONE;
        pass(false, false, false);
        for (i = 0u; i < 3u; i++) {
            step(0u);
        }
        TEST_ASSERT_EQUAL_UINT32(not_taken ? 1u : 0u, model_net[NETIF_A].dropped);
        kp_reused(port);
        TEST_ASSERT_TRUE(model_wire_n(NETIF_A, ANY) > 0u);
        for (i = 0u; i < model_wire_count; i++) {
            TEST_ASSERT_TRUE((model_wire[i].net != NETIF_A) || (model_wire[i].body[28] != 0x41u));
        }
    }
}

/* A write of 400 bytes pl (3 fragments of F 160 on VL0) to Q_ONE. */
static int32_t frag_write(uint8_t pl)
{
    static uint8_t m[400];
    int32_t rc;

    memset(m, pl, sizeof m);
    rc = es_txport_write(1u, m, 400u);
    held_unchanged();
    return rc;
}

#define FRAG_MSGS  12u

/* Fragment 1 of 3 of the first queuing message has no certain result on A, b on B; then A is bad
 * and B sends. Messages follow at full queue_depth (4). */
static void fragment_middle(bad_kind_t kind, model_mode_t b)
{
    uint32_t written = 1u;
    uint32_t w = 0u;
    uint32_t i;

    set_port(1u, "Q_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING, 0u, 1u, 400u, 4u);
    start();
    pass(false, false, false);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, frag_write(0x50u));
    step(0u);                            /* e0: fragment 0 on A and B */
    while (written < 5u) {
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, frag_write((uint8_t)(0x50u + written)));
        written++;
    }
    step(0u);                            /* e1 */
    model_net[NETIF_A].mode = MODEL_HELD;
    model_net[NETIF_B].mode = b;
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, frag_write(0xFFu));
    step(0u);                            /* e2: fragment 1 */
    a_goes_bad(kind);
    model_net[NETIF_B].mode = MODEL_SEND;
    pass(false, false, false);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, frag_write(0xFFu));
    step(0u);                            /* e0: fragment 1 finished, fragment 2 */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, frag_write(0xFFu));
    step(0u);                            /* e1: message 0 sent: no room by that */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, frag_write(0xFFu));
    step(0u);                            /* e2: message 1 started */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, frag_write((uint8_t)(0x50u + written)));
    written++;
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, frag_write(0xFFu));
    for (i = 0u; i < ((FRAG_MSGS * 3u) / 2u); i++) {
        if ((written < FRAG_MSGS) && (frag_write((uint8_t)(0x50u + written)) == ES_TXPORT_RC_OK)) {
            written++;
        }
        pass(false, false, false);
        period(0u);
    }
    TEST_ASSERT_EQUAL_UINT32(FRAG_MSGS, written);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, ANY));        /* fragment 0 */
    for (i = 0u; i < (FRAG_MSGS * 3u); i++) {
        const uint32_t k = i % 3u;

        if ((i != 1u) || (b == MODEL_SEND)) {
            const model_frame_t *f = &model_wire[wire_at(NETIF_B, VLID0, w)];

            TEST_ASSERT_EQUAL_UINT8((uint8_t)i, f->sn);
            TEST_ASSERT_EQUAL_UINT32(i / 3u, body_u16(f, 4u));
            TEST_ASSERT_EQUAL_HEX16((k * 20u) | ((k < 2u) ? 0x2000u : 0u), body_u16(f, 6u));
            TEST_ASSERT_EQUAL_HEX8(0x50u + (i / 3u), f->body[28]);
            w++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(w, model_wire_n(NETIF_B, ANY));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->uncertain));     /* fragment 1 alone */
}

/* LLR-TX-067, 029, 031, 032, 037, HLR-TX-043, HLR-TX-045: fragment_middle() for each fault of A and
 * each result of B: every fragment once, in order, the one without a certain result never again,
 * the next message after the last one; the message stays started: overflow at 4 messages behind it
 * until the next one starts. */
static void test_uncertain_fragment(void)
{
    uint32_t c;

    for (c = 0u; c < ((uint32_t)BAD_KINDS * B_CASES); c++) {
        setUp();
        fragment_middle((bad_kind_t)(c / B_CASES), b_case[c % B_CASES]);
    }
}

/* Sampling message 0x41 of port (0 on VL0, 2 on VL1) started on A only, without a certain
 * result; overwritten: written twice in flight, the last one 0x43. Then B carries the VL. */
static void uncertain_sampling(uint32_t port, bad_kind_t kind, bool overwritten)
{
    const uint32_t vl_id = (port == 0u) ? VLID0 : VLID1;
    const uint32_t v = (port == 0u) ? 0u : 1u;
    uint32_t frames;
    uint32_t i;

    start();
    pass(false, false, false);
    kp_write(port, 0x41u);
    model_net[NETIF_A].mode = MODEL_HELD;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    for (i = 0u; i <= v; i++) {
        step(0u);                        /* e0, for port 2 also e1 */
    }
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].accepted);
    a_goes_bad(kind);
    if (overwritten) {
        kp_write(port, 0x42u);
        kp_write(port, 0x43u);
    }
    model_net[NETIF_B].mode = MODEL_SEND;
    for (i = v + 1u; i < 3u; i++) {
        step(0u);
    }
    for (i = 0u; i < 2u; i++) {
        pass(false, false, false);
        period(0u);
    }
    frames = overwritten ? 1u : 0u;
    TEST_ASSERT_EQUAL_UINT32(frames, model_wire_count);
    if (overwritten) {
        check_body(&model_wire[0], port, 10u, 0x43u);
    }
    kp_write(port, 0x44u);
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(frames + 1u, model_wire_count);
    check_body(&model_wire[frames], port, 10u, 0x44u);
    for (i = 0u; i <= frames; i++) {
        TEST_ASSERT_EQUAL_UINT32(NETIF_B, model_wire[i].net);
        TEST_ASSERT_EQUAL_UINT16(vl_id, model_wire[i].vl_id);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(i + 1u), model_wire[i].sn);
    }
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(v)->not_started));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(v)->uncertain));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u - v)->uncertain));
}

/* LLR-TX-067, 031, 034, 035, HLR-TX-043: uncertain_sampling() for each fault of A and both sampling
 * ports: not overwritten: nothing until the next write; overwritten: the last message once, the
 * older ones never. */
static void test_uncertain_sampling(void)
{
    uint32_t c;

    for (c = 0u; c < (4u * (uint32_t)BAD_KINDS); c++) {
        setUp();
        uncertain_sampling(((c & 1u) == 0u) ? 0u : 2u, (bad_kind_t)(c / 4u), (c & 2u) != 0u);
    }
}

/* LLR-TX-067, 020, 032, 037, HLR-TX-030, HLR-TX-043: Q_ONE of queue_depth 1, VL0 at each of the 3
 * entries, message 3 without a certain result on A and each result of B: the next write has room as
 * after any start, the next message goes at the next entry with the next number, the use ring (4
 * bodies) goes round the body A keeps. */
static void test_uncertain_queue_depth_1(void)
{
    uint32_t c;

    for (c = 0u; c < ((uint32_t)BAD_KINDS * B_CASES); c++) {
        const model_mode_t b = b_case[c % B_CASES];
        uint32_t w = 0u;
        uint32_t k;

        setUp();
        set_port(1u, "Q_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING,
                 0u, 1u, 100u, 1u);
        set_entry(1u, 3000u, 0u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
        start();
        for (k = 0u; k < 24u; k++) {
            q_write((uint8_t)(0x10u + k), ES_TXPORT_RC_OK);
            q_write(0xFFu, ES_TXPORT_RC_OVERFLOW);
            if (k == 3u) {
                model_net[NETIF_A].mode = MODEL_HELD;
                model_net[NETIF_B].mode = b;
            }
            pass(false, false, false);
            step(0u);
            if (k == 3u) {
                a_goes_bad((bad_kind_t)(c / B_CASES));
                model_net[NETIF_B].mode = MODEL_SEND;
            }
            if ((k != 3u) || (b == MODEL_SEND)) {
                const model_frame_t *f = &model_wire[wire_at(NETIF_B, VLID0, w)];

                check_body(f, 1u, 20u, (uint8_t)(0x10u + k));
                TEST_ASSERT_EQUAL_UINT8((uint8_t)k, f->sn);
                w++;
            }
            TEST_ASSERT_EQUAL_UINT32(w, model_wire_n(NETIF_B, ANY));
        }
        TEST_ASSERT_EQUAL_UINT32(3u, model_wire_n(NETIF_A, ANY));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
        TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->uncertain));
    }
}

/* LLR-TX-011, 014, 067: the next entry of VL0 only 50 ticks after its frame (gate (A): up(f(200)) =
 * 78 ticks): the result is still open, so the second message is not started and nothing is counted;
 * it goes at the entry after that, in FIFO order, each message once. */
static void test_result_open_next_entry(void)
{
    uint8_t m[20];
    uint32_t i;

    set_entry(1u, 50u, 0u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    start();
    for (i = 0u; i < 2u; i++) {
        memset(m, (int)(0x40u + i), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 20u));
    }
    pass(false, false, false);
    step(0u);                            /* e0: message 1 */
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);
    step(0u);                            /* e1: result open */
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].starts);
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_B].starts);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->spacing));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_B)->spacing));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->skipped[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    step(0u);                            /* e2: message 2 */
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(4u, model_wire_count);
    for (i = 0u; i < 4u; i++) {
        check_body(&model_wire[i], 1u, 20u, (uint8_t)(0x40u + (i / 2u)));
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(i / 2u), model_wire[i].sn);
    }
}

/* LLR-TX-011, 067: both sub-VLs of VL0 always ready (three messages on Q_ONE, S_ONE written again
 * after each step): strict alternation on the wire; the frame of the fourth VL0 entry (Q_ONE) not
 * taken: the same sub-VL, message and SN at the next one. */
static void test_round_robin_wire(void)
{
    uint8_t m[20];
    uint32_t vl0_entry = 0u;
    uint32_t i;

    start();
    for (i = 0u; i < 3u; i++) {
        memset(m, (int)(0x40u + i), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 20u));
    }
    for (i = 0u; i < 12u; i++) {
        if ((i % 3u) == 0u) {
            pass(false, false, false);
        }
        memset(m, (int)(0x80u + i), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(0u, m, 20u));
        if ((i % 3u) != 1u) {            /* e0, e2 */
            vl0_entry++;
        }
        model_net[NETIF_A].mode = (vl0_entry == 4u) ? MODEL_NOT_TAKEN : MODEL_SEND;
        model_net[NETIF_B].mode = model_net[NETIF_A].mode;
        step(0u);
    }
    TEST_ASSERT_EQUAL_UINT32(7u, model_wire_n(NETIF_A, VLID0));      /* 8 entries, one not taken */
    TEST_ASSERT_EQUAL_UINT32(7u, model_wire_n(NETIF_B, VLID0));
    for (i = 0u; i < 7u; i++) {
        const model_frame_t *f = &model_wire[wire_at(NETIF_A, VLID0, i)];

        TEST_ASSERT_EQUAL_UINT32(1000u + (i % 2u), body_u16(f, 20u));
        TEST_ASSERT_EQUAL_UINT8((uint8_t)i, f->sn);
        if ((i % 2u) == 1u) {
            check_body(f, 1u, 20u, (uint8_t)(0x40u + (i / 2u)));
        }
    }
}

/* LLR-TX-067, 031, 035: a sampling message written while the older one is in flight: the older one
 * sent: both once, in order; the older one not taken: only the newer one, with the SN of the older
 * one. */
static void test_onwrite_overwritten_wire(void)
{
    uint8_t m[20];

    memset(m, 0x70, sizeof m);
    start();
    pass(true, false, false);            /* payload 1 */
    step(0u);                            /* e0 */
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(0u, m, 20u));
    step(0u);
    step(0u);                            /* e2 */
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(4u, model_wire_count);
    check_body(&model_wire[0], 0u, 20u, 1u);
    check_body(&model_wire[2], 0u, 20u, 0x70u);
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[2].sn);

    model_net[NETIF_A].mode = MODEL_NOT_TAKEN;
    model_net[NETIF_B].mode = MODEL_NOT_TAKEN;
    pass(true, false, false);            /* payload 3: SN 2, not taken */
    step(0u);
    memset(m, 0x71, sizeof m);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(0u, m, 20u));
    model_net[NETIF_A].mode = MODEL_SEND;
    model_net[NETIF_B].mode = MODEL_SEND;
    step(0u);
    step(0u);
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(6u, model_wire_count);
    check_body(&model_wire[4], 0u, 20u, 0x71u);
    check_body(&model_wire[5], 0u, 20u, 0x71u);
    TEST_ASSERT_EQUAL_UINT8(2u, model_wire[4].sn);
}

/* LLR-TX-022, 024, 054, 056: a held frame loses B: DEGRADED, netif_stop(B) by the main loop,
 * released by the next handler run; A goes on. */
static void test_lost_network_degraded(void)
{
    start();
    model_net[NETIF_B].mode = MODEL_HELD;
    pass(true, false, true);
    period(0u);                          /* e0 B held, e1 B TX_HELD at the previous frame check */
    TEST_ASSERT_EQUAL_UINT32(0x2u, es_tx_lost());
    TEST_ASSERT_TRUE(es_tx_degraded());
    TEST_ASSERT_FALSE(es_accident_latched());
    pass(true, false, false);
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_B].stops);
    TEST_ASSERT_EQUAL_UINT32(0x2u, es_main_stopped());
    TEST_ASSERT_EQUAL_INT((int)BOARD_IND_DEGRADED, (int)model_ind);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_A, VLID0));
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_B, ANY));
    TEST_ASSERT_EQUAL_UINT32(4u, model_kicks);
}

/* LLR-TX-022, 066: both networks lost (bus error): accident stop NETS, no frame, no kick. */
static void test_both_lost_accident(void)
{
    start();
    pass(true, false, true);
    period(0u);
    model_net[NETIF_A].mode = MODEL_BUS_ERROR;
    model_net[NETIF_B].mode = MODEL_BUS_ERROR;
    pass(true, false, false);
    step(0u);                            /* e0: both HW_ERROR */
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_NETS, fake_ri_reason);
    {
        const uint32_t kicks = model_kicks;
        const uint32_t frames = model_wire_count;

        step(0u);
        step(0u);
        TEST_ASSERT_EQUAL_UINT32(kicks, model_kicks);
        TEST_ASSERT_EQUAL_UINT32(frames, model_wire_count);
    }
}

/* LLR-TX-005, 007: late entries with late_reaction continue: degraded at late_m, schedule goes
 * on; gate (B) refuses the late starts (no frame sent late). */
static void test_late_continue(void)
{
    start();
    pass(true, true, true);
    step(0u);                            /* e0 by the start-up pend, on time */
    step(LB + 1u);
    step(LB + 1u);
    step(LB + 1u);
    TEST_ASSERT_EQUAL_UINT64(3u, count64_read(&es_sched_counts()->late));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&es_sched_counts()->repeated_late));
    TEST_ASSERT_TRUE(es_tx_degraded());
    TEST_ASSERT_FALSE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);     /* e0 on time on A and B */
    /* e1 S_TWO, e2 Q_ONE, e0 Q_ONE again (not started: it stays) */
    TEST_ASSERT_EQUAL_UINT64(3u, count64_read(&netc(NETIF_A)->late));
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_started));
    pass(true, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, es_sched_counts()->consecutive);
    /* on time again: Q_ONE at e0, the new S_ONE message at e2 (plus the first S_ONE) */
    TEST_ASSERT_EQUAL_UINT32(3u, model_wire_n(NETIF_A, VLID0));
    /* the S_TWO message refused late at e1 stays: it goes at the next e1, the first VL1
     * frame (SN 0), the message of the first write */
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, VLID1));
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_B, VLID1));
    TEST_ASSERT_EQUAL_UINT8(0u, model_wire[wire_at(NETIF_A, VLID1, 0u)].sn);
    check_body(&model_wire[wire_at(NETIF_A, VLID1, 0u)], 2u, 10u, 1u);
    check_body(&model_wire[wire_at(NETIF_B, VLID1, 0u)], 2u, 10u, 1u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_started));
}

/* LLR-TX-011, 020, 031, 035: two sampling ports on one sub-VL (S_TWO and S_TWO2 on VL1), written in
 * that order during an outage: the frame of S_TWO, the order head, is not started at two e1 entries
 * and stays the head; with both networks ready the sub-VL presents S_TWO (SN 0), then S_TWO2 (SN
 * 1), then nothing: the write order holds, nothing is lost or sent twice. */
static void test_sampling_order_after_outage(void)
{
    uint8_t m2[10];
    uint32_t n;

    set_port(3u, "S_TWO2", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_SAMPLING, 1u, 0u, 10u, 0u);
    start();
    model_net[NETIF_A].mode = MODEL_REFUSE;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    pass(false, false, true);            /* S_TWO, payload 1 */
    memset(m2, 0xA5, sizeof m2);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(3u, m2, 10u));
    period(0u);
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(1u)->not_started));
    model_net[NETIF_A].mode = MODEL_SEND;
    model_net[NETIF_B].mode = MODEL_SEND;
    for (n = 0u; n < 3u; n++) {
        pass(false, false, false);
        period(0u);
    }
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_A, VLID1));
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_B, VLID1));
    for (n = 0u; n < 2u; n++) {
        const netif_id_t net = (n == 0u) ? NETIF_A : NETIF_B;
        const model_frame_t *f0 = &model_wire[wire_at(net, VLID1, 0u)];
        const model_frame_t *f1 = &model_wire[wire_at(net, VLID1, 1u)];

        check_body(f0, 2u, 10u, 1u);
        TEST_ASSERT_EQUAL_UINT8(0u, f0->sn);
        check_body(f1, 3u, 10u, 0xA5u);
        TEST_ASSERT_EQUAL_UINT8(1u, f1->sn);
    }
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(1u)->not_started));
}

/* LLR-TX-020, 031, 037, 046, 047: a queuing message of two fragments (300 bytes, F 160 on VL0 lmax
 * 200) interrupted by an outage: fragment 0 goes (SN 0), fragment 1 is not started at two entries
 * and stays; with both networks ready it goes next (SN 1) with the same identification and its
 * offset; the message is consumed once (nothing more on VL0, the port takes 4 messages again). */
static void test_queuing_fragments_outage(void)
{
    static uint8_t m[300];
    uint32_t n;

    set_port(1u, "Q_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING, 0u, 1u, 300u, 4u);
    start();
    memset(m, 0x3C, sizeof m);
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 300u));
    pass(false, false, false);
    step(0u);                            /* e0: fragment 0 on A and B */
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);
    model_net[NETIF_A].mode = MODEL_REFUSE;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    step(0u);                            /* e1: VL1 nothing ready */
    step(0u);                            /* e2: fragment 1 not started */
    pass(false, false, false);
    step(0u);                            /* e0: not started again */
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(0u)->not_started));
    model_net[NETIF_A].mode = MODEL_SEND;
    model_net[NETIF_B].mode = MODEL_SEND;
    step(0u);                            /* e1 */
    step(0u);                            /* e2: fragment 1 */
    TEST_ASSERT_EQUAL_UINT32(4u, model_wire_count);
    for (n = 0u; n < 2u; n++) {
        const netif_id_t net = (n == 0u) ? NETIF_A : NETIF_B;
        const model_frame_t *f0 = &model_wire[wire_at(net, VLID0, 0u)];
        const model_frame_t *f1 = &model_wire[wire_at(net, VLID0, 1u)];

        TEST_ASSERT_EQUAL_UINT8(0u, f0->sn);
        TEST_ASSERT_EQUAL_UINT8(1u, f1->sn);
        TEST_ASSERT_EQUAL_UINT32(180u, body_u16(f0, 2u));       /* 20 + 160 */
        TEST_ASSERT_EQUAL_UINT32(168u, body_u16(f1, 2u));       /* 20 + 148 */
        TEST_ASSERT_EQUAL_UINT32(body_u16(f0, 4u), body_u16(f1, 4u));   /* identification */
        TEST_ASSERT_EQUAL_HEX16(0x2000u, body_u16(f0, 6u));    /* MF, offset 0 */
        TEST_ASSERT_EQUAL_HEX16(20u, body_u16(f1, 6u));        /* last, offset 160 / 8 */
        TEST_ASSERT_EQUAL_UINT32(308u, body_u16(f0, 24u));      /* UDP length 8 + 300 */
        TEST_ASSERT_EQUAL_HEX8(0x3Cu, f1->body[20]);
        TEST_ASSERT_EQUAL_UINT32(180u, f0->body_len);
        TEST_ASSERT_EQUAL_UINT32(168u, f1->body_len);
    }
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(4u, model_wire_count);       /* consumed once */
    for (n = 0u; n < 4u; n++) {
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 300u));
    }
    TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 300u));
}

/* ---- no link ---- */

static void link_up(netif_id_t n, bool up)
{
    model_net[n].no_link = !up;
}

/* LLR-TX-019, 022, 026, 052, 054: what a missing link leaves alone: no network lost, stopped or
 * started again, no count of any network or VL, no link read by core/, indication RUNNING. */
static void no_link_no_fault(void)
{
    netif_id_t n;
    uint32_t v;

    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
    TEST_ASSERT_FALSE(es_tx_degraded());
    TEST_ASSERT_FALSE(es_accident_latched());
    TEST_ASSERT_EQUAL_INT((int)BOARD_IND_RUNNING, (int)model_ind);
    for (n = 0u; n < NETIF_COUNT; n++) {
        TEST_ASSERT_TRUE(model_net[n].ready);
        TEST_ASSERT_EQUAL_UINT32(0u, model_net[n].stops);
        TEST_ASSERT_EQUAL_UINT32(0u, model_net[n].link_reads);
        TEST_ASSERT_EQUAL_UINT32(model_net[n].starts, model_net[n].accepted);
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(n)->spacing));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(n)->late));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(n)->held));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(n)->unavailable));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(n)->refused));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(n)->not_sent));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(n)->tx_errors));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(n)->lost));
        for (v = 0u; v < 2u; v++) {
            TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(v)->not_started));
            TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(v)->not_sent[n]));
            TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(v)->skipped[n]));
            TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(v)->uncertain));
        }
    }
}

/* Number of the k-th frame of a VL (0, 1, ..., 255, 1, ...). */
static uint8_t sn_of(uint32_t k)
{
    return (uint8_t)((k == 0u) ? 0u : (((k - 1u) % 255u) + 1u));
}

/* The frame w carries number k of its VL and the message pl of port (len bytes). */
static void check_frame(const model_frame_t *w, uint32_t k, uint32_t port, uint32_t len, uint8_t pl)
{
    TEST_ASSERT_EQUAL_UINT8(sn_of(k), w->sn);
    check_body(w, port, len, pl);
}

/* LLR-TX-018, 019, 020, 067, HLR-TX-016, HLR-TX-027: one network n without a link from before the
 * start-up, each port written once per period (payloads 1 to 5): every start accepted and released
 * on both networks, on the wire only on the other one, without a gap; from the return of the link
 * (period 4) n has the same frames as the other network: the message and number of their entries.
 * n: A, then B. */
static void test_no_link_one_network(void)
{
    netif_id_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        const netif_id_t o = (n == NETIF_A) ? NETIF_B : NETIF_A;
        uint32_t i;

        setUp();
        link_up(n, false);
        start();
        for (i = 0u; i < 5u; i++) {
            if (i == 3u) {
                TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(n, ANY));
                TEST_ASSERT_EQUAL_UINT32(9u, model_net[n].no_wire);
                link_up(n, true);
            }
            pass(true, true, true);
            period(0u);
        }
        TEST_ASSERT_EQUAL_UINT32(15u, model_net[n].accepted);
        TEST_ASSERT_EQUAL_UINT32(15u, model_net[o].accepted);
        TEST_ASSERT_EQUAL_UINT32(15u, model_wire_n(o, ANY));
        TEST_ASSERT_EQUAL_UINT32(6u, model_wire_n(n, ANY));
        for (i = 0u; i < 5u; i++) {
            const uint8_t pl = (uint8_t)(i + 1u);

            check_frame(&model_wire[wire_at(o, VLID0, 2u * i)], 2u * i, 0u, 20u, pl);
            check_frame(&model_wire[wire_at(o, VLID0, (2u * i) + 1u)], (2u * i) + 1u, 1u, 20u, pl);
            check_frame(&model_wire[wire_at(o, VLID1, i)], i, 2u, 10u, pl);
        }
        for (i = 0u; i < 2u; i++) {
            const uint8_t pl = (uint8_t)(i + 4u);

            check_frame(&model_wire[wire_at(n, VLID0, 2u * i)], 6u + (2u * i), 0u, 20u, pl);
            check_frame(&model_wire[wire_at(n, VLID0, (2u * i) + 1u)], 7u + (2u * i), 1u, 20u, pl);
            check_frame(&model_wire[wire_at(n, VLID1, i)], 3u + i, 2u, 10u, pl);
        }
        no_link_no_fault();
    }
}

/* LLR-TX-019, 020, 031, 067, HLR-TX-016, HLR-TX-043: no link on A and B: each message is started
 * and released once and leaves its port (no start in a period without a write), the numbers
 * advance, the round robin of VL0 moves on; with the links back nothing old goes: a period without
 * a write stays empty, then the first frame of each VL is the newest message with its number. */
static void test_no_link_both(void)
{
    uint32_t i;

    start();
    link_up(NETIF_A, false);
    link_up(NETIF_B, false);
    for (i = 0u; i < 3u; i++) {
        pass(true, true, true);          /* payloads 1, 3, 5 */
        period(0u);
        TEST_ASSERT_EQUAL_UINT32(3u * (i + 1u), model_net[NETIF_A].accepted);
        TEST_ASSERT_EQUAL_UINT32(3u * (i + 1u), model_net[NETIF_B].accepted);
        pass(false, false, false);
        period(0u);
        TEST_ASSERT_EQUAL_UINT32(3u * (i + 1u), model_net[NETIF_A].starts);
        TEST_ASSERT_EQUAL_UINT32(3u * (i + 1u), model_net[NETIF_B].starts);
    }
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT32(9u, model_net[NETIF_A].no_wire);
    TEST_ASSERT_EQUAL_UINT32(9u, model_net[NETIF_B].no_wire);
    link_up(NETIF_A, true);
    link_up(NETIF_B, true);
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
    pass(true, true, true);              /* payload 8 */
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(6u, model_wire_count);
    for (i = 0u; i < 2u; i++) {
        check_frame(&model_wire[i], 6u, 0u, 20u, 8u);
        check_frame(&model_wire[2u + i], 3u, 2u, 10u, 8u);
        check_frame(&model_wire[4u + i], 7u, 1u, 20u, 8u);
    }
    no_link_no_fault();
}

/* LLR-TX-019, 020, 067, HLR-TX-043, HLR-TX-044: A without a link, B refusing every start (not
 * ready): the frame started on A alone is sent (one network is enough), the message does not go
 * on B later; a frame A refuses too stays in its port and goes with its number. */
static void test_no_link_one_not_ready(void)
{
    start();
    link_up(NETIF_A, false);
    model_net[NETIF_B].mode = MODEL_REFUSE;
    pass(true, false, false);            /* payload 1: on A without a link */
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].no_wire);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_B)->unavailable));
    model_net[NETIF_A].mode = MODEL_REFUSE;
    pass(true, false, false);            /* payload 2: started on no network at e0 and e2 */
    period(0u);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(0u)->not_started));
    model_net[NETIF_A].mode = MODEL_SEND;
    model_net[NETIF_B].mode = MODEL_SEND;
    pass(false, false, false);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT32(NETIF_B, model_wire[0].net);
    check_frame(&model_wire[0], 1u, 0u, 20u, 2u);
    TEST_ASSERT_EQUAL_UINT32(2u, model_net[NETIF_A].no_wire);
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
}

/* LLR-TX-020, 067, HLR-TX-016, HLR-TX-027: the link changes sides before every entry: every frame
 * is on exactly one wire, with the number and message of its own entry. */
static void test_no_link_alternating(void)
{
    uint32_t i;
    uint32_t e;

    start();
    for (i = 0u; i < 4u; i++) {
        pass(true, true, true);
        for (e = 0u; e < 3u; e++) {
            const uint32_t k = (3u * i) + e;

            link_up(NETIF_A, (k % 2u) == 0u);
            link_up(NETIF_B, (k % 2u) != 0u);
            step(0u);
            TEST_ASSERT_EQUAL_UINT32(k + 1u, model_wire_count);
            TEST_ASSERT_EQUAL_UINT32(((k % 2u) == 0u) ? NETIF_A : NETIF_B, model_wire[k].net);
            check_frame(&model_wire[k], (e == 1u) ? i : ((2u * i) + (e / 2u)),
                        (e == 0u) ? 0u : ((e == 1u) ? 2u : 1u), (e == 1u) ? 10u : 20u,
                        (uint8_t)(i + 1u));
        }
    }
    no_link_no_fault();
}

/* LLR-TX-020, 037, 067, HLR-TX-016, HLR-TX-030: queuing port of queue_depth 1, every entry its own
 * VL, no link on A and B for messages 4 to 11: a write is accepted before each entry as with a link
 * (the second one refused), no message waits for the link; the first frame after the return is the
 * message just written, with its number. */
static void test_no_link_queue_depth_1(void)
{
    uint8_t m[20];
    uint32_t k;

    set_port(1u, "Q_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING, 0u, 1u, 100u, 1u);
    set_entry(1u, 3000u, 0u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    start();
    for (k = 0u; k < 16u; k++) {
        const bool up = (k < 4u) || (k >= 12u);

        link_up(NETIF_A, up);
        link_up(NETIF_B, up);
        memset(m, (int)(0x10u + k), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 20u));
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 20u));
        pass(false, false, false);
        step(0u);
        TEST_ASSERT_EQUAL_UINT32(k + 1u, model_net[NETIF_A].accepted);
        TEST_ASSERT_EQUAL_UINT32(k + 1u, model_net[NETIF_B].accepted);
        if (up) {
            check_frame(&model_wire[model_wire_count - 2u], k, 1u, 20u, (uint8_t)(0x10u + k));
            check_frame(&model_wire[model_wire_count - 1u], k, 1u, 20u, (uint8_t)(0x10u + k));
        }
    }
    TEST_ASSERT_EQUAL_UINT32(16u, model_wire_count);      /* 8 messages on A and B */
    no_link_no_fault();
}

/* LLR-TX-020, 045, 046, 047, 067, HLR-TX-016, HLR-TX-043: two queuing messages of two fragments,
 * no link on A and B for frame c only (each c, so a first and a last fragment): the frame without a
 * link is not repeated, the frames after it go at their own entries with their number,
 * identification, offset and data; the port takes 4 messages again. */
static void test_no_link_fragments(void)
{
    static uint8_t m[300];
    uint32_t c;

    for (c = 0u; c < 4u; c++) {
        uint32_t i;
        uint32_t w = 0u;

        setUp();
        set_port(1u, "Q_ONE", (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_MODE_QUEUING, 0u, 1u, 300u,
                 4u);
        set_entry(1u, 3000u, 0u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
        start();
        for (i = 0u; i < 2u; i++) {
            memset(m, (int)(0x30u + i), sizeof m);
            TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 300u));
        }
        for (i = 0u; i < 6u; i++) {
            link_up(NETIF_A, i != c);
            link_up(NETIF_B, i != c);
            pass(false, false, false);
            step(0u);
            if ((i < 4u) && (i != c)) {
                const model_frame_t *f = &model_wire[w + 1u];

                TEST_ASSERT_EQUAL_UINT32(w + 2u, model_wire_count);
                TEST_ASSERT_EQUAL_UINT8((uint8_t)i, model_wire[w].sn);
                TEST_ASSERT_EQUAL_UINT8((uint8_t)i, f->sn);
                TEST_ASSERT_EQUAL_UINT32(i / 2u, body_u16(f, 4u));
                TEST_ASSERT_EQUAL_HEX16(((i % 2u) == 0u) ? 0x2000u : 20u, body_u16(f, 6u));
                TEST_ASSERT_EQUAL_HEX8(0x30u + (i / 2u), f->body[28]);
                w += 2u;
            }
        }
        TEST_ASSERT_EQUAL_UINT32(6u, model_wire_count);
        TEST_ASSERT_EQUAL_UINT32(4u, model_net[NETIF_A].accepted);
        for (i = 0u; i < 4u; i++) {
            TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(1u, m, 300u));
        }
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OVERFLOW, es_txport_write(1u, m, 300u));
        no_link_no_fault();
    }
}

/* LLR-TX-016, 017, 032, HLR-TX-016, HLR-TX-046: no link on A and B: the body, header and number of
 * the started frame stay as at the start while its left state is not read, whatever the writes;
 * read as left at the next entry (of VL1), the body is free and a later write uses it. */
static void test_no_link_body_reuse(void)
{
    uint8_t m[20];
    uint32_t i;

    start();
    link_up(NETIF_A, false);
    link_up(NETIF_B, false);
    pass(true, false, false);            /* payload 1 */
    step(0u);                            /* e0: started on A and B */
    TEST_ASSERT_EQUAL_UINT32(1u, model_net[NETIF_A].no_wire);
    for (i = 0u; i < 8u; i++) {
        memset(m, (int)(0x60u + i), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(0u, m, 20u));
        TEST_ASSERT_EQUAL_UINT32(1u, one_bodies(1u));
        TEST_ASSERT_TRUE(model_pieces_same(NETIF_A));
        TEST_ASSERT_TRUE(model_pieces_same(NETIF_B));
    }
    step(0u);                            /* e1: left on A and B */
    for (i = 0u; i < 8u; i++) {
        memset(m, (int)(0x70u + i), sizeof m);
        TEST_ASSERT_EQUAL_INT32(ES_TXPORT_RC_OK, es_txport_write(0u, m, 20u));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, one_bodies(1u));
    link_up(NETIF_A, true);
    link_up(NETIF_B, true);
    step(0u);                            /* e2: the newest message */
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);
    check_frame(&model_wire[0], 1u, 0u, 20u, 0x77u);
    check_frame(&model_wire[1], 1u, 0u, 20u, 0x77u);
    no_link_no_fault();
}

/* LLR-TX-020, 026, 030, 037, 067, HLR-TX-016: no link on A and B for 400 periods (51.2 s, more than
 * three rounds of the VL0 numbers, 255 followed by 1), each port written every period: no write
 * refused, every entry started on both networks, no network lost; the first frames after the return
 * carry the messages just written and the numbers of their entries. */
static void test_no_link_long_outage(void)
{
    const uint32_t n = 400u;
    uint32_t i;

    start();
    link_up(NETIF_A, false);
    link_up(NETIF_B, false);
    for (i = 0u; i < n; i++) {
        pass(true, true, true);
        period(0u);
    }
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_count);
    TEST_ASSERT_EQUAL_UINT32(3u * n, model_net[NETIF_A].no_wire);
    TEST_ASSERT_EQUAL_UINT32(3u * n, model_net[NETIF_B].no_wire);
    TEST_ASSERT_EQUAL_UINT32(2u * n, model_kicks);
    link_up(NETIF_A, true);
    link_up(NETIF_B, true);
    pass(true, true, true);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(6u, model_wire_count);
    for (i = 0u; i < 2u; i++) {
        check_frame(&model_wire[i], 2u * n, 0u, 20u, (uint8_t)(n + 1u));
        check_frame(&model_wire[2u + i], n, 2u, 10u, (uint8_t)(n + 1u));
        check_frame(&model_wire[4u + i], (2u * n) + 1u, 1u, 20u, (uint8_t)(n + 1u));
    }
    no_link_no_fault();
}

/* LLR-TX-008: late entries with late_reaction accident: accident stop LATE at late_m. */
static void test_late_accident(void)
{
    fake_cfg_global.late_reaction = (uint8_t)ES_CFG_LATE_ACCIDENT;
    start();
    pass(false, false, false);
    step(0u);
    step(LB + 10u);
    step(LB + 10u);
    TEST_ASSERT_FALSE(es_accident_latched());
    step(LB + 10u);
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_LATE, fake_ri_reason);
}

/* LLR-TX-051: no thread pass for more than P: the RX level stops (STEP), no kick from then on. */
static void test_liveness_stop(void)
{
    start();
    pass(false, false, false);
    period(0u);                          /* stamp at 1000, RX entries at 4000 and 7000 */
    TEST_ASSERT_FALSE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32(2u, model_kicks);
    period(0u);                          /* RX entry at 388000: stamp older than P */
    TEST_ASSERT_TRUE(es_accident_latched());
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_STEP, fake_ri_reason);
    {
        const uint32_t kicks = model_kicks;

        pass(true, false, false);
        period(0u);
        TEST_ASSERT_EQUAL_UINT32(kicks, model_kicks);
    }
}

/* ---- resets ---- */

/* Board reset: the board and the networks as after power-on; the kept words stay unless erased. */
static void reset_board(bool erased)
{
    const uint32_t r = fake_ri_reason;
    const uint32_t c = fake_ri_count;

    model_reset();
    fake_board_reset();
    if (!erased) {
        fake_ri_reason = r;
        fake_ri_count = c;
    }
}

/* Start-up that finds the kept reason r and ends below the limit with count: start report, RUN and
 * the count kept, RESTARTED shown for r other than 0, else RUNNING. */
static void start_below_limit(uint32_t r, uint32_t count)
{
    start();
    TEST_ASSERT_EQUAL_INT32(0x1E1, model_report_code);
    TEST_ASSERT_EQUAL_HEX32((r << 24) | count, model_report_detail);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_RUN, fake_ri_reason);
    TEST_ASSERT_EQUAL_UINT32(count, fake_ri_count);
    TEST_ASSERT_EQUAL_INT32(-1, model_idle_code);
    pass(true, false, true);
    TEST_ASSERT_EQUAL_INT((r != 0u) ? BOARD_IND_RESTARTED : BOARD_IND_RUNNING, model_ind);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(4u, model_wire_count);
    TEST_ASSERT_FALSE(es_accident_latched());
}

/* Start-up at the limit: idle 0x1E0 with r and count, nothing started, the kept words as found. */
static void start_at_limit(uint32_t r, uint32_t count)
{
    const uint32_t c = fake_ri_count;

    storage_fit();
    TEST_ASSERT_EQUAL_INT32(ES_START_RC_IDLE, es_start());
    TEST_ASSERT_EQUAL_INT32(0x1E0, model_idle_code);
    TEST_ASSERT_EQUAL_HEX32((r << 24) | count, model_idle_detail);
    TEST_ASSERT_EQUAL_INT32(-1, model_report_code);
    TEST_ASSERT_EQUAL_UINT32(r, fake_ri_reason);
    TEST_ASSERT_EQUAL_UINT32(c, fake_ri_count);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wdog_ms);
    TEST_ASSERT_FALSE(model_net[NETIF_A].ready);
}

/* LLR-TX-056, LLR-TX-057, LLR-TX-059, LLR-TX-062, LLR-TX-064: start-ups in sequence, the words kept
 * over each reset: power-on, a reset while running, one after each accident stop (STEP, NETS, LATE)
 * up to the limit, again at the limit, then a reset that erases the words: as power-on. */
static void test_reset_sequence(void)
{
    fake_cfg_global.late_reaction = (uint8_t)ES_CFG_LATE_ACCIDENT;
    fake_cfg_global.accident_limit = 4u;
    start_below_limit((uint32_t)ES_ACCIDENT_REASON_NONE, 0u);

    reset_board(false);                  /* while running */
    start_below_limit((uint32_t)ES_ACCIDENT_REASON_RUN, 1u);
    es_main_restart_ack();
    pass(false, false, false);
    TEST_ASSERT_EQUAL_INT(BOARD_IND_RUNNING, model_ind);

    model_now = es_main_stamp() + P_TICKS + 1u;      /* no thread pass for more than P */
    es_rx_service();
    TEST_ASSERT_TRUE(es_accident_latched());
    reset_board(false);
    start_below_limit((uint32_t)ES_ACCIDENT_REASON_STEP, 2u);

    model_net[NETIF_A].mode = MODEL_BUS_ERROR;
    model_net[NETIF_B].mode = MODEL_BUS_ERROR;
    pass(true, false, false);
    step(0u);
    TEST_ASSERT_TRUE(es_accident_latched());
    reset_board(false);
    start_below_limit((uint32_t)ES_ACCIDENT_REASON_NETS, 3u);

    step(LB + 10u);
    pass(false, false, false);           /* fresh stamp: no STEP stop */
    step(LB + 10u);
    step(LB + 10u);
    TEST_ASSERT_TRUE(es_accident_latched());
    reset_board(false);
    start_at_limit((uint32_t)ES_ACCIDENT_REASON_LATE, 4u);
    reset_board(false);
    start_at_limit((uint32_t)ES_ACCIDENT_REASON_LATE, 4u);

    reset_board(true);                   /* words erased */
    start_below_limit((uint32_t)ES_ACCIDENT_REASON_NONE, 0u);
}

/* LLR-TX-016, LLR-TX-012, LLR-TX-067: a frame released with a transmit error on its only network (B
 * not ready) is collected once at the next entry, also at one without a frame (e2); it was or may
 * have been on the wire, so it is finished as sent: S_ONE and S_TWO not repeated, a new write of
 * S_TWO goes with the next number. */
static void test_tx_error_counted(void)
{
    start();
    model_net[NETIF_A].mode = MODEL_TX_ERROR;
    model_net[NETIF_B].mode = MODEL_REFUSE;
    pass(true, false, true);
    period(0u);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&netc(NETIF_A)->tx_errors));
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_count);
    model_net[NETIF_A].mode = MODEL_SEND;
    pass(false, false, true);
    period(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, model_wire_n(NETIF_A, VLID0));
    TEST_ASSERT_EQUAL_UINT32(2u, model_wire_n(NETIF_A, VLID1));
    TEST_ASSERT_EQUAL_UINT8(1u, model_wire[wire_at(NETIF_A, VLID1, 1u)].sn);
    TEST_ASSERT_EQUAL_UINT32(0u, model_wire_n(NETIF_B, ANY));
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&netc(NETIF_A)->tx_errors));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->uncertain));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u)->uncertain));
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_startup);
    RUN_TEST(test_startup_good_bin_shape);
    RUN_TEST(test_startup_rx_only);
    RUN_TEST(test_startup_tx_mem);
    RUN_TEST(test_startup_accident_limit);
    RUN_TEST(test_startup_all_lost);
    RUN_TEST(test_periods);
    RUN_TEST(test_last_vl_indices);
    RUN_TEST(test_start_again);
    RUN_TEST(test_asymmetric);
    RUN_TEST(test_not_started_no_network);
    RUN_TEST(test_queuing_outage_overflow);
    RUN_TEST(test_spacing_gate);
    RUN_TEST(test_spacing_frame_time);
    RUN_TEST(test_spacing_table_gap);
    RUN_TEST(test_not_taken);
    RUN_TEST(test_sn_no_gap_after_outage);
    RUN_TEST(test_not_taken_queuing_order);
    RUN_TEST(test_not_taken_queue_depth);
    RUN_TEST(test_queue_depth_1_every_slot);
    RUN_TEST(test_left_on_one_network);
    RUN_TEST(test_held_other_network);
    RUN_TEST(test_hw_error_other_network);
    RUN_TEST(test_bad_one_of_two);
    RUN_TEST(test_bad_only_network);
    RUN_TEST(test_bad_last_network);
    RUN_TEST(test_pieces_lost_network);
    RUN_TEST(test_pieces_not_ready);
    RUN_TEST(test_uncertain_fragment);
    RUN_TEST(test_uncertain_sampling);
    RUN_TEST(test_uncertain_queue_depth_1);
    RUN_TEST(test_result_open_next_entry);
    RUN_TEST(test_round_robin_wire);
    RUN_TEST(test_onwrite_overwritten_wire);
    RUN_TEST(test_lost_network_degraded);
    RUN_TEST(test_both_lost_accident);
    RUN_TEST(test_late_continue);
    RUN_TEST(test_sampling_order_after_outage);
    RUN_TEST(test_queuing_fragments_outage);
    RUN_TEST(test_no_link_one_network);
    RUN_TEST(test_no_link_both);
    RUN_TEST(test_no_link_one_not_ready);
    RUN_TEST(test_no_link_alternating);
    RUN_TEST(test_no_link_queue_depth_1);
    RUN_TEST(test_no_link_fragments);
    RUN_TEST(test_no_link_body_reuse);
    RUN_TEST(test_no_link_long_outage);
    RUN_TEST(test_late_accident);
    RUN_TEST(test_liveness_stop);
    RUN_TEST(test_tx_error_counted);
    RUN_TEST(test_reset_sequence);
    return UNITY_END();
}
