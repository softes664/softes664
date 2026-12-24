/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: frame start of a TX entry (core/es_tx.c), with the fake decoded tables of
 * tests/core/fake/fake_config.c and link-time fakes in this file of the collaborators: netif
 * (netif_tx_left(), netif_tx_start(), netif_tx_sn()), es_txport (ready frame per sub-VL, flight,
 * sent, take, release), es_accident (latch, networks lost), es_sched (scheduled time, Lb, kept last
 * start) and board_time_now(). Every fake call goes into one event log, so the tests see the order
 * of the calls.
 *
 * Fake table: VL0 transmit on A and B (3 sub-VLs, lmax 200), VL1 transmit on A only (1 sub-VL),
 * VL2 receive, VL3 transmit on B only. The layout VL index of a ready frame is the table index
 * plus LV_OFFSET, so the tests see that es_tx passes the frame of es_txport on. The arrays of es_tx
 * lie in a fake storage of exactly the size of the table (storage_fit.h), under AddressSanitizer.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "unity.h"
#include "count64.h"
#include "board.h"
#include "es_accident.h"
#include "es_config.h"
#include "es_sched.h"
#include "es_tx.h"
#include "es_txport.h"
#include "netif.h"
#include "fake_config.h"
#include "fake_storage.h"
#include "storage_fit.h"

#if (FAKE_CFG_VLS < 4u)
#error "test_es_tx needs FAKE_CFG_VLS of at least 4"
#endif

#define LV_OFFSET  10u
#define LV_MAX     16u
#define SUBS       4u
#define SN_UNSET   0xEEu
#define LOG_MAX    64u
#define RC_LOSE    1                     /* es_tx_lose() in place of a code of the left state */

enum {
    EV_LEFT = 1, EV_START, EV_SN, EV_READY, EV_SENT, EV_TAKE, EV_RELEASE, EV_KEEP, EV_NETS_LOST,
    EV_NOW, EV_FLIGHT, EV_FLIGHT_END
};

typedef struct {
    uint32_t kind;
    uint32_t net;                        /* network, or VL of a ready/flight/sent call */
    uint32_t arg;                        /* sub-VL, body id, lost mask, ... */
} ev_t;

static ev_t ev_log[LOG_MAX];
static uint32_t ev_count;

static void ev(uint32_t kind, uint32_t net, uint32_t arg)
{
    if (ev_count < LOG_MAX) {
        ev_log[ev_count].kind = kind;
        ev_log[ev_count].net = net;
        ev_log[ev_count].arg = arg;
    }
    ev_count++;
}

/* Number of events of kind on net (net 0xFF: any). */
static uint32_t ev_n(uint32_t kind, uint32_t net)
{
    uint32_t i;
    uint32_t n = 0u;

    for (i = 0u; (i < ev_count) && (i < LOG_MAX); i++) {
        if ((ev_log[i].kind == kind) && ((net == 0xFFu) || (ev_log[i].net == net))) {
            n++;
        }
    }
    return n;
}

/* Index of the first event of kind on net, LOG_MAX when none. */
static uint32_t ev_at(uint32_t kind, uint32_t net)
{
    uint32_t i;

    for (i = 0u; (i < ev_count) && (i < LOG_MAX); i++) {
        if ((ev_log[i].kind == kind) && (ev_log[i].net == net)) {
            return i;
        }
    }
    return LOG_MAX;
}

/* ---- fakes ---- */

static uint32_t fake_now;
static int32_t left_rc[NETIF_COUNT];
static int32_t start_rc[NETIF_COUNT];
static uint32_t start_dropped[NETIF_COUNT];
static uint32_t start_tref[NETIF_COUNT];
static uint32_t start_deadline[NETIF_COUNT];
static netif_tx_frame_t start_frame[NETIF_COUNT];
static uint8_t sn_at_start[NETIF_COUNT];
static uint8_t sn_piece[LV_MAX][NETIF_COUNT];
static bool sn_null;
static bool dropped_always;              /* the fake writes *dropped for every code */
static bool ready[FAKE_CFG_VLS][SUBS];
static es_txport_frame_t ready_frame[FAKE_CFG_VLS][SUBS];
static bool latched;
static bool latch_all_lost;              /* every network lost latches the accident stop */
static uint32_t nets_lost_arg;
static uint32_t sched_time;
static int32_t lb[NETIF_COUNT];
static bool kept[NETIF_COUNT];
static uint32_t kept_tref[NETIF_COUNT];
static uint32_t kept_span[NETIF_COUNT];
static uint32_t keep_vl[NETIF_COUNT];
static uint32_t sent_body;               /* body id of the last sent mark */

uint32_t board_time_now(void)
{
    ev(EV_NOW, 0u, fake_now);
    return fake_now;
}

int32_t netif_tx_left(netif_id_t net)
{
    ev(EV_LEFT, net, 0u);
    return left_rc[net];
}

int32_t netif_tx_start(netif_id_t net, const netif_tx_frame_t *frame, uint32_t deadline,
                       uint32_t *t_ref, uint32_t *dropped)
{
    ev(EV_START, net, frame->body);
    start_frame[net] = *frame;
    start_deadline[net] = deadline;
    sn_at_start[net] = (frame->vl < LV_MAX) ? sn_piece[frame->vl][net] : 0u;
    if (dropped_always || ((start_rc[net] != NETIF_RC_BAD_NET) &&
        (start_rc[net] != NETIF_RC_NOT_CONFIGURED) && (start_rc[net] != NETIF_RC_BAD_ARG))) {
        *dropped = start_dropped[net];
    }
    if (start_rc[net] == NETIF_RC_OK) {
        *t_ref = start_tref[net];
    }
    return start_rc[net];
}

uint8_t *netif_tx_sn(uint32_t vl, netif_id_t net)
{
    ev(EV_SN, net, vl);
    return (sn_null || (vl >= LV_MAX) || (net >= NETIF_COUNT)) ? NULL : &sn_piece[vl][net];
}

bool es_txport_ready(uint32_t vl_index, uint32_t sub_vl, es_txport_frame_t *frame)
{
    ev(EV_READY, vl_index, sub_vl);
    if ((vl_index < FAKE_CFG_VLS) && (sub_vl < SUBS) && ready[vl_index][sub_vl]) {
        *frame = ready_frame[vl_index][sub_vl];
        return true;
    }
    return false;
}

void es_txport_sent(uint32_t vl_index, uint32_t sub_vl, uint32_t body_id)
{
    ev(EV_SENT, vl_index, sub_vl);
    sent_body = body_id;
}

void es_txport_flight(uint32_t vl_index, uint32_t sub_vl, bool in_flight)
{
    ev(in_flight ? (uint32_t)EV_FLIGHT : (uint32_t)EV_FLIGHT_END, vl_index, sub_vl);
}

void es_txport_take(netif_id_t net, uint32_t body_id)
{
    ev(EV_TAKE, net, body_id);
}

void es_txport_release(netif_id_t net)
{
    ev(EV_RELEASE, net, 0u);
}

bool es_accident_latched(void)
{
    return latched;
}

void es_accident_nets_lost(uint32_t lost)
{
    ev(EV_NETS_LOST, 0u, lost);
    nets_lost_arg = lost;
    if (latch_all_lost && (lost == 0x3u)) {
        latched = true;
    }
}

uint32_t es_sched_time(void)
{
    return sched_time;
}

int32_t es_sched_lb(netif_id_t net)
{
    return (net < NETIF_COUNT) ? lb[net] : 0;
}

bool es_sched_last_start(netif_id_t net, uint32_t *t_ref, uint32_t *span)
{
    if (kept[net]) {
        *t_ref = kept_tref[net];
        *span = kept_span[net];
    }
    return kept[net];
}

void es_sched_keep_start(netif_id_t net, uint32_t t_ref, uint32_t vl_index)
{
    ev(EV_KEEP, net, t_ref);
    keep_vl[net] = vl_index;
}

/* ---- helpers ---- */

static void vl(uint32_t i, uint8_t dir, uint8_t networks, uint8_t subs)
{
    fake_cfg_vl[i].dir = dir;
    fake_cfg_vl[i].networks = networks;
    fake_cfg_vl[i].lmax = 200u;
    fake_cfg_vl[i].bag_ms = 1u;
    fake_cfg_vl[i].sub_vl_count = subs;
    if (fake_cfg_global.vl_count <= i) {
        fake_cfg_global.vl_count = i + 1u;
    }
}

/* Make sub-VL sub of VL v ready with body body (body id = 100 + body). */
static void make_ready(uint32_t v, uint32_t sub, uint32_t body)
{
    ready[v][sub] = true;
    ready_frame[v][sub].frame.vl = v + LV_OFFSET;
    ready_frame[v][sub].frame.body = body;
    ready_frame[v][sub].frame.body_len = 60u;
    ready_frame[v][sub].body_id = 100u + body;
}

static void clear_log(void)
{
    ev_count = 0u;
}

/* Gate (A) of network n refuses (on) or passes from now on. */
static void spacing(netif_id_t n, bool on)
{
    kept[n] = on;
    kept_tref[n] = fake_now;
    kept_span[n] = 100u;
}

static const volatile es_tx_net_counts_t *netc(netif_id_t n)
{
    return &es_tx_counts()->net[n];
}

static const volatile es_tx_vl_counts_t *vlc(uint32_t v)
{
    return es_tx_vl_counts(v);
}

static bool first_test = true;           /* test_before_init() runs, no es_tx_init() yet */

void setUp(void)
{
    uint32_t n;

    fake_config_reset();
    vl(0u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)(ES_CFG_NET_A | ES_CFG_NET_B), 3u);
    vl(1u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_NET_A, 1u);
    vl(2u, (uint8_t)ES_CFG_DIR_RX, (uint8_t)ES_CFG_NET_A, 1u);
    vl(3u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_NET_B, 1u);
    memset(ready, 0, sizeof ready);
    memset(ready_frame, 0, sizeof ready_frame);
    memset(sn_piece, SN_UNSET, sizeof sn_piece);
    for (n = 0u; n < NETIF_COUNT; n++) {
        left_rc[n] = NETIF_RC_OK;
        start_rc[n] = NETIF_RC_OK;
        start_dropped[n] = 0u;
        start_tref[n] = 0x5000u + n;
        start_deadline[n] = 0u;
        sn_at_start[n] = SN_UNSET;
        lb[n] = 30;
        kept[n] = false;
        kept_tref[n] = 0u;
        kept_span[n] = 0u;
        keep_vl[n] = 0xFFFFFFFFu;
    }
    sent_body = 0u;
    sn_null = false;
    dropped_always = false;
    latched = false;
    latch_all_lost = false;
    nets_lost_arg = 0u;
    sched_time = 1000u;
    fake_now = 1000u;
    if (!first_test) {
        storage_fit();
        es_tx_init();
    }
    clear_log();
}

void tearDown(void)
{
}

/* ---- start-up ---- */

/* No transmit VL: an entry and a lost network do nothing beyond the network. */
static void check_no_table(void)
{
    uint32_t v;

    clear_log();
    for (v = 0u; v < 5u; v++) {
        es_tx_entry(v);
        TEST_ASSERT_NULL(es_tx_vl_counts(v));
    }
    TEST_ASSERT_NULL(es_tx_vl_counts(0xFFFFFFFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_count);
}

/* LLR-TX-011, LLR-TX-073: before es_tx_init() (the arrays not yet taken), also with a passed table,
 * and after it without one: no VL. First test: no es_tx_init() before it. */
static void test_before_init(void)
{
    check_no_table();
    es_tx_lose(NETIF_A);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->lost));
    fake_cfg_valid = false;
    es_tx_init();
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->lost));
    check_no_table();
    first_test = false;
}

/* LLR-TX-073: the counts of each VL of the table, a receive VL too, each an element of its own;
 * NULL from vl_count on, also above it inside the capacity, and after a start-up without a table. */
static void test_vl_counts_read(void)
{
    uint32_t v;

    for (v = 0u; v < 4u; v++) {
        TEST_ASSERT_TRUE(es_tx_vl_counts(v) == &fake_storage.tx_vl_counts[v]);
    }
    TEST_ASSERT_NULL(es_tx_vl_counts(4u));
    TEST_ASSERT_NULL(es_tx_vl_counts(0xFFFFFFFFu));
    start_rc[NETIF_A] = NETIF_RC_NOT_READY;
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&es_tx_vl_counts(1u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&es_tx_vl_counts(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&es_tx_vl_counts(2u)->not_started));
    fake_cfg_global.vl_count = 3u;
    es_tx_init();
    TEST_ASSERT_NOT_NULL(es_tx_vl_counts(2u));
    TEST_ASSERT_NULL(es_tx_vl_counts(3u));
    fake_cfg_valid = false;
    es_tx_init();
    TEST_ASSERT_NULL(es_tx_vl_counts(0u));
}

/* LLR-TX-011, LLR-TX-065: start-ups with different tables in one storage, its arrays as the one
 * before left them: the small table (VL0, VL1) writes only the elements below its vl_count; the
 * whole one after it has VL3 in its first state; a frame in flight of VL3 does not show after the
 * next two start-ups. */
static void test_init_again(void)
{
    const uint8_t *state;
    uint32_t i;

    storage_fit();                       /* the size of the whole table, never written */
    fake_cfg_global.vl_count = 2u;
    es_tx_init();
    state = (const uint8_t *)&fake_storage.tx_vl[2];
    for (i = 0u; i < (2u * sizeof fake_storage.tx_vl[0]); i++) {
        TEST_ASSERT_EQUAL_HEX8(FAKE_STORAGE_FILL, state[i]);
    }
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5u, fake_storage.tx_vl_counts[2].not_started.lo);
    make_ready(3u, 0u, 1u);
    clear_log();
    es_tx_entry(3u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_count);
    for (i = 0u; i < 2u; i++) {
        fake_cfg_global.vl_count = 4u;
        es_tx_init();
        clear_log();
        es_tx_entry(3u);                 /* started: in flight on B */
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
        TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_B]);
        es_tx_entry(3u);                 /* left, number 1, again in flight */
        TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_B]);
        fake_cfg_global.vl_count = 2u;
        es_tx_init();
        clear_log();
        es_tx_lose(NETIF_B);             /* no frame of the start-up before */
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    }
}

/* ---- LLR-TX-012, LLR-TX-025: networks of a frame ---- */

/* LLR-TX-012, LLR-TX-025: the checks A, B, then the starts A, B; each network: left, SN,
 * start, once per run. */
static void test_networks_a_then_b(void)
{
    make_ready(0u, 0u, 1u);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LEFT, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LEFT, NETIF_B));
    TEST_ASSERT_TRUE(ev_at(EV_LEFT, NETIF_A) < ev_at(EV_LEFT, NETIF_B));
    TEST_ASSERT_TRUE(ev_at(EV_LEFT, NETIF_B) < ev_at(EV_START, NETIF_A));
    TEST_ASSERT_TRUE(ev_at(EV_START, NETIF_A) < ev_at(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(LV_OFFSET, start_frame[NETIF_A].vl);
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_B].body);
    TEST_ASSERT_EQUAL_UINT32(60u, start_frame[NETIF_B].body_len);
}

/* LLR-TX-011, LLR-TX-012: the checks of A and B before the ready look, the look before the starts;
 * without a ready frame the checks still run and give the result of the last frame (sent mark
 * before the look). */
static void test_gates_before_selection(void)
{
    make_ready(0u, 0u, 1u);
    es_tx_entry(0u);
    TEST_ASSERT_TRUE(ev_at(EV_LEFT, NETIF_A) < ev_at(EV_LEFT, NETIF_B));
    TEST_ASSERT_TRUE(ev_at(EV_LEFT, NETIF_B) < ev_at(EV_READY, 0u));
    TEST_ASSERT_TRUE(ev_at(EV_READY, 0u) < ev_at(EV_START, NETIF_A));
    TEST_ASSERT_TRUE(ev_at(EV_START, NETIF_A) < ev_at(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    ready[0][0] = false;
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LEFT, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LEFT, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_TRUE(ev_at(EV_SENT, 0u) < ev_at(EV_READY, 0u));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, NETIF_B));
    TEST_ASSERT_TRUE(ev_at(EV_SENT, 0u) < ev_at(EV_RELEASE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
}

/* LLR-TX-012: the result on A does not change the attempt on B. */
static void test_networks_independent(void)
{
    make_ready(0u, 0u, 1u);
    start_rc[NETIF_A] = NETIF_RC_NOT_READY;
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TAKE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TAKE, NETIF_B));
    clear_log();
    start_rc[NETIF_A] = NETIF_RC_OK;
    left_rc[NETIF_A] = NETIF_RC_NOT_READY;
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
}

/* LLR-TX-012: only the networks of the VL. */
static void test_networks_of_vl_only(void)
{
    make_ready(1u, 0u, 2u);
    make_ready(3u, 0u, 3u);
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_LEFT, NETIF_B));
    clear_log();
    es_tx_entry(3u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_LEFT, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
}

/* LLR-TX-011: a receive VL or an index not in the table: nothing. */
static void test_not_a_transmit_vl(void)
{
    make_ready(2u, 0u, 1u);
    es_tx_entry(2u);
    es_tx_entry(4u);
    es_tx_entry(0xFFFFFFFFu);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_count);
}

/* LLR-TX-013, 014, 015, 029: an entry without a frame makes the checks but counts no skip (spacing,
 * not ready, another code, a lost network), neither per network nor per VL; held and lost are
 * events of the previous frame, counted also then. */
static void test_no_frame_no_skip_counted(void)
{
    const int32_t rcs[2] = { NETIF_RC_NOT_READY, NETIF_RC_NOT_CONFIGURED };
    uint32_t i;

    spacing(NETIF_A, true);
    for (i = 0u; i < 2u; i++) {
        left_rc[NETIF_B] = rcs[i];
        es_tx_entry(0u);
    }
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_LEFT, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(2u, ev_n(EV_LEFT, NETIF_B));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->spacing));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_B)->unavailable));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_B)->refused));
    left_rc[NETIF_B] = NETIF_RC_TX_HELD;
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_B)->held));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_B)->lost));
    es_tx_entry(0u);                     /* B lost */
    TEST_ASSERT_EQUAL_UINT32(3u, ev_n(EV_LEFT, NETIF_B));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_B)->unavailable));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->skipped[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->skipped[NETIF_B]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
}

/* ---- LLR-TX-013: lost network ---- */

/* LLR-TX-013, LLR-TX-029: no netif call on a lost network, unavailable and VL skip counted. */
static void test_lost_network_no_call(void)
{
    make_ready(0u, 0u, 1u);
    es_tx_lose(NETIF_A);
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_LEFT, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SN, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->unavailable));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->skipped[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->skipped[NETIF_B]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
}

/* ---- LLR-TX-014: gate (A) ---- */

/* LLR-TX-014: gate (A) with a kept start 99 and 100 ticks back for a span of 100, across the
 * counter wrap: the skip and its counts, no netif call, then the start. */
static void test_gate_a_spacing(void)
{
    make_ready(1u, 0u, 1u);
    kept[NETIF_A] = true;
    kept_tref[NETIF_A] = 0xFFFFFFF0u;
    kept_span[NETIF_A] = 100u;
    fake_now = 0x53u;                    /* 0x63 = 99 ticks after the start reference */
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->spacing));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_LEFT, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->skipped[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_started));
    TEST_ASSERT_EQUAL_UINT8(SN_UNSET, sn_piece[1u + LV_OFFSET][NETIF_A]);
    clear_log();
    fake_now = 0x54u;                    /* 100 ticks: passes */
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->spacing));
}

/* LLR-TX-014: the counter is read before the gate checks of the network; no kept start passes. */
static void test_gate_a_read_before_checks(void)
{
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_TRUE(ev_at(EV_NOW, 0u) < ev_at(EV_LEFT, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->spacing));
}

/* LLR-TX-014: a negative difference (start reference after the counter value) is below the span. */
static void test_gate_a_negative(void)
{
    make_ready(1u, 0u, 1u);
    kept[NETIF_A] = true;
    kept_tref[NETIF_A] = 1005u;
    kept_span[NETIF_A] = 100u;
    fake_now = 1000u;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->spacing));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
}

/* LLR-TX-014: the kept span is f(x), the table gap T(x) = f(x) + m: the counter read before the
 * checks up to m short of the gap passes, one tick more is skipped, on A and B. */
static void test_gate_a_table_gap(void)
{
    const uint32_t f_ticks = 78u;
    const uint32_t m_ticks = 21u;
    uint32_t early;

    for (early = 0u; early <= (m_ticks + 1u); early++) {
        const uint32_t want = (early <= m_ticks) ? 1u : 0u;
        netif_id_t n;

        setUp();
        make_ready(0u, 0u, 1u);
        for (n = 0u; n < NETIF_COUNT; n++) {
            kept[n] = true;
            kept_tref[n] = 5000u;
            kept_span[n] = f_ticks;
        }
        fake_now = 5000u + f_ticks + m_ticks - early;
        es_tx_entry(0u);
        for (n = 0u; n < NETIF_COUNT; n++) {
            TEST_ASSERT_EQUAL_UINT32(want, ev_n(EV_START, n));
            TEST_ASSERT_EQUAL_UINT64(1u - want, count64_read(&netc(n)->spacing));
        }
    }
}

/* ---- LLR-TX-015, LLR-TX-022: gate (C) ---- */

/* LLR-TX-015, LLR-TX-022: TX_HELD: held count, lost, degraded, no start. */
static void test_gate_c_held(void)
{
    make_ready(1u, 0u, 1u);
    left_rc[NETIF_A] = NETIF_RC_TX_HELD;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->held));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->lost));
    TEST_ASSERT_EQUAL_UINT32(0x1u, es_tx_lost());
    TEST_ASSERT_TRUE(es_tx_degraded());
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->skipped[NETIF_A]));
}

/* LLR-TX-015, LLR-TX-022: HW_ERROR: lost, no held count, no start. */
static void test_gate_c_hw_error(void)
{
    make_ready(1u, 0u, 1u);
    left_rc[NETIF_A] = NETIF_RC_HW_ERROR;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->held));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->lost));
    TEST_ASSERT_EQUAL_UINT32(0x1u, es_tx_lost());
    TEST_ASSERT_TRUE(es_tx_degraded());
}

/* LLR-TX-015: NOT_READY: unavailable, skipped, not lost. */
static void test_gate_c_not_ready(void)
{
    make_ready(1u, 0u, 1u);
    left_rc[NETIF_A] = NETIF_RC_NOT_READY;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->unavailable));
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
    TEST_ASSERT_FALSE(es_tx_degraded());
}

/* LLR-TX-015: OK, TX_FAILED and TX_NOT_TAKEN go on to the start. */
static void test_gate_c_go_on(void)
{
    const int32_t rcs[3] = { NETIF_RC_OK, NETIF_RC_TX_FAILED, NETIF_RC_TX_NOT_TAKEN };
    uint32_t i;

    make_ready(1u, 0u, 1u);
    for (i = 0u; i < 3u; i++) {
        clear_log();
        left_rc[NETIF_A] = rcs[i];
        es_tx_entry(1u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    }
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
}

/* LLR-TX-015 (a code the LLR does not name): skipped and counted as refused. */
static void test_gate_c_other_code(void)
{
    make_ready(1u, 0u, 1u);
    left_rc[NETIF_A] = NETIF_RC_NOT_CONFIGURED;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->refused));
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
}

/* ---- LLR-TX-016: previous frame collected ---- */

/* LLR-TX-016: TX_FAILED after a start: release and one error count, not again until a start. */
static void test_collect_failed_once(void)
{
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);                     /* started on A */
    left_rc[NETIF_A] = NETIF_RC_TX_FAILED;
    start_rc[NETIF_A] = NETIF_RC_NOT_READY;
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->tx_errors));
    clear_log();
    es_tx_entry(1u);                     /* still TX_FAILED, no start since */
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->tx_errors));
    left_rc[NETIF_A] = NETIF_RC_OK;
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, NETIF_A));
}

/* LLR-TX-016: OK after a start: release, no error count; before any start: nothing. */
static void test_collect_ok(void)
{
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, NETIF_A));
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, NETIF_A));
    TEST_ASSERT_TRUE(ev_at(EV_RELEASE, NETIF_A) < ev_at(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->tx_errors));
}

/* ---- LLR-TX-017, LLR-TX-018: SN byte and deadline ---- */

/* LLR-TX-017: SN of the VL in the SN piece of (layout VL, network) at the start. */
static void test_sn_before_start(void)
{
    make_ready(0u, 0u, 1u);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_B]);
    TEST_ASSERT_TRUE(ev_at(EV_LEFT, NETIF_A) < ev_at(EV_SN, NETIF_A));
    TEST_ASSERT_TRUE(ev_at(EV_SN, NETIF_A) < ev_at(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(LV_OFFSET, ev_log[ev_at(EV_SN, NETIF_A)].arg);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_B]);
}

/* LLR-TX-017 (no SN piece: nothing started, counted as refused). */
static void test_sn_piece_missing(void)
{
    make_ready(1u, 0u, 1u);
    sn_null = true;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->refused));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_started));
}

/* LLR-TX-018: the deadline passed to the start on A and B, with a scheduled time near the counter
 * wrap and a positive and a negative Lb. */
static void test_deadline(void)
{
    make_ready(0u, 0u, 1u);
    sched_time = 0xFFFFFFF0u;
    lb[NETIF_A] = 0x20;
    lb[NETIF_B] = -1;
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_HEX32(0x10u, start_deadline[NETIF_A]);
    TEST_ASSERT_EQUAL_HEX32(0xFFFFFFEFu, start_deadline[NETIF_B]);
}

/* ---- LLR-TX-019, LLR-TX-022, LLR-TX-028: start results ---- */

/* LLR-TX-019: OK: body taken by the network, start reference and VL kept as the last start. */
static void test_start_ok(void)
{
    make_ready(0u, 0u, 5u);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TAKE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(105u, ev_log[ev_at(EV_TAKE, NETIF_A)].arg);
    TEST_ASSERT_EQUAL_UINT32(105u, ev_log[ev_at(EV_TAKE, NETIF_B)].arg);
    TEST_ASSERT_EQUAL_UINT32(0x5000u, ev_log[ev_at(EV_KEEP, NETIF_A)].arg);
    TEST_ASSERT_EQUAL_UINT32(0x5001u, ev_log[ev_at(EV_KEEP, NETIF_B)].arg);
    TEST_ASSERT_EQUAL_UINT32(0u, keep_vl[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->skipped[NETIF_A]));
}

/* LLR-TX-019, LLR-TX-022, LLR-TX-026: each refusal code to its count; no take, no keep. -6, a value
 * that netif.h does not use: counted as any other code (refused), not as unavailable. */
static void test_start_results(void)
{
    const int32_t rcs[8] = { NETIF_RC_TX_LATE, (int32_t)-6, NETIF_RC_NOT_READY,
                             NETIF_RC_QUEUE_FULL, NETIF_RC_BAD_LEN, NETIF_RC_BAD_ARG,
                             NETIF_RC_TX_HELD, NETIF_RC_HW_ERROR };
    uint32_t i;

    make_ready(1u, 0u, 1u);
    for (i = 0u; i < 8u; i++) {
        start_rc[NETIF_A] = rcs[i];
        es_tx_entry(1u);
        if (rcs[i] == NETIF_RC_TX_HELD) {
            TEST_ASSERT_EQUAL_UINT32(0x1u, es_tx_lost());
        }
    }
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->late));
    /* the eighth: A lost, no call */
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&netc(NETIF_A)->unavailable));
    TEST_ASSERT_EQUAL_UINT64(4u, count64_read(&netc(NETIF_A)->refused));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->held));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->lost));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TAKE, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_KEEP, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(8u, count64_read(&vlc(1u)->skipped[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(8u, count64_read(&vlc(1u)->not_started));
}

/* LLR-TX-022: HW_ERROR of the start: lost, degraded, networks lost reported. */
static void test_start_hw_error_lost(void)
{
    make_ready(0u, 0u, 1u);
    start_rc[NETIF_B] = NETIF_RC_HW_ERROR;
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0x2u, es_tx_lost());
    TEST_ASSERT_TRUE(es_tx_degraded());
    TEST_ASSERT_EQUAL_UINT32(0x2u, nets_lost_arg);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_B)->lost));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_B)->held));
}

/* LLR-TX-028: dropped 1: not-sent counts of the network and of the VL of the taken frame,
 * release, all before the code is handled (the new frame taken after the release). */
static void test_dropped_before_code(void)
{
    make_ready(1u, 0u, 1u);
    make_ready(0u, 0u, 2u);
    es_tx_entry(1u);                     /* VL1 taken by A */
    left_rc[NETIF_A] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[NETIF_A] = 1u;
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->not_sent));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_sent[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_sent[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, NETIF_A));
    TEST_ASSERT_TRUE(ev_at(EV_START, NETIF_A) < ev_at(EV_RELEASE, NETIF_A));
    TEST_ASSERT_TRUE(ev_at(EV_RELEASE, NETIF_A) < ev_at(EV_TAKE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_B)->not_sent));
}

/* LLR-TX-028: dropped also with a refusal code (TX_LATE); not for BAD_ARG. */
static void test_dropped_with_refusal(void)
{
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    left_rc[NETIF_A] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[NETIF_A] = 1u;
    start_rc[NETIF_A] = NETIF_RC_TX_LATE;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->not_sent));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_sent[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->late));
    start_rc[NETIF_A] = NETIF_RC_BAD_ARG;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->not_sent));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->refused));
}

/* LLR-TX-028: the dropped value is not looked at for BAD_NET, NOT_CONFIGURED and BAD_ARG, even
 * when the driver wrote 1 into it: the taken frame is not counted not sent, not released. */
static void test_dropped_ignored_bad_codes(void)
{
    static const int32_t codes[3] = { NETIF_RC_BAD_ARG, NETIF_RC_BAD_NET, NETIF_RC_NOT_CONFIGURED };
    uint32_t i;

    make_ready(1u, 0u, 1u);
    dropped_always = true;
    es_tx_entry(1u);                     /* VL1 taken by A */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TAKE, NETIF_A));
    left_rc[NETIF_A] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[NETIF_A] = 1u;
    for (i = 0u; i < 3u; i++) {
        start_rc[NETIF_A] = codes[i];
        clear_log();
        es_tx_entry(1u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, NETIF_A));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->not_sent));
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u)->not_sent[NETIF_A]));
    }
    TEST_ASSERT_EQUAL_UINT64(3u, count64_read(&netc(NETIF_A)->refused));
    start_rc[NETIF_A] = NETIF_RC_OK;     /* control: the same report with OK drops it */
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->not_sent));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, NETIF_A));
}

/* ---- LLR-TX-011, LLR-TX-020, LLR-TX-067: selection, sent, not started ---- */

/* LLR-TX-011, LLR-TX-067: round robin over three sub-VLs: the body each entry starts, one sub-VL
 * not ready, and the sent mark of the previous frame at the next entry before its selection. */
static void test_round_robin(void)
{
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    make_ready(0u, 2u, 3u);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(2u, start_frame[NETIF_A].body);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(3u, start_frame[NETIF_A].body);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
    ready[0][1] = false;
    clear_log();
    es_tx_entry(0u);                     /* from sub-VL 1: 1 not ready, 2 */
    TEST_ASSERT_EQUAL_UINT32(3u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT32(2u, ev_n(EV_READY, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_at(EV_SENT, 0u)].arg);    /* the frame before */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    clear_log();
    es_tx_entry(0u);                     /* from sub-VL 0 */
    TEST_ASSERT_EQUAL_UINT32(2u, ev_log[ev_at(EV_SENT, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
}

/* LLR-TX-011: no sub-VL ready: the checks only, no start, nothing marked, round robin unchanged. */
static void test_none_ready(void)
{
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(3u, ev_n(EV_READY, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SN, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
}

/* LLR-TX-011: a VL with a sub-VL count of 0 or above 4: nothing looked at, nothing started. */
static void test_sub_vl_count_outside(void)
{
    make_ready(1u, 0u, 1u);
    fake_cfg_vl[1].sub_vl_count = 0u;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_count);
    fake_cfg_vl[1].sub_vl_count = 5u;
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_count);
}

/* LLR-TX-011: the sub-VL that last sent at or above the last one of a reduced sub-VL count: the
 * round robin starts again at sub-VL 0. */
static void test_round_robin_reduced_count(void)
{
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    es_tx_entry(0u);                     /* sub-VL 0 */
    es_tx_entry(0u);                     /* sub-VL 1: sub-VL 2 is next */
    TEST_ASSERT_EQUAL_UINT32(2u, start_frame[NETIF_A].body);
    fake_cfg_vl[0].sub_vl_count = 2u;
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_READY, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_at(EV_READY, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
}

/* LLR-TX-011: accident stop latched: nothing looked at, nothing started. */
static void test_accident_latched(void)
{
    make_ready(0u, 0u, 1u);
    latched = true;
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_count);
}

/* LLR-TX-020, LLR-TX-067: every frame left: the SN advances with each result (0, 1, ..., 255, 1),
 * the sent mark comes with it at the next entry, before its selection. */
static void test_sent_sn_advance(void)
{
    uint32_t i;

    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    for (i = 1u; i <= 255u; i++) {
        clear_log();
        es_tx_entry(1u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
        TEST_ASSERT_TRUE(ev_at(EV_SENT, 1u) < ev_at(EV_READY, 1u));
        TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)i, sn_at_start[NETIF_A]);
    }
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u)->not_started));
}

/* LLR-TX-011, LLR-TX-020, LLR-TX-029: started on no network: not marked sent, the frame stays ready
 * in its sub-VL with the same body, round robin and SN unchanged, not_started + 1; the next entry
 * with a network up starts the same frame with that SN; started on one network only and left there:
 * sent (round robin moves, SN advances). */
static void test_not_started_stays(void)
{
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    start_rc[NETIF_A] = NETIF_RC_TX_LATE;
    start_rc[NETIF_B] = NETIF_RC_NOT_READY;
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TAKE, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->skipped[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->skipped[NETIF_B]));
    clear_log();
    start_rc[NETIF_A] = NETIF_RC_OK;
    es_tx_entry(0u);                     /* the same sub-VL first, the same frame, SN 0; A only */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TAKE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TAKE, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(101u, ev_log[ev_at(EV_TAKE, NETIF_A)].arg);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_at(EV_READY, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_B]);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));      /* in flight */
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(0u)->skipped[NETIF_B]));
    start_rc[NETIF_B] = NETIF_RC_OK;
    clear_log();
    es_tx_entry(0u);                     /* left on A: sent, round robin moved: sub-VL 1, SN 1 */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_at(EV_SENT, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(102u, ev_log[ev_at(EV_TAKE, NETIF_A)].arg);
    TEST_ASSERT_EQUAL_UINT32(102u, ev_log[ev_at(EV_TAKE, NETIF_B)].arg);
    TEST_ASSERT_EQUAL_UINT32(2u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_B]);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->not_started));
}

/* LLR-TX-020, LLR-TX-067: a sampling message whose frame no network started is not
 * marked sent: it stays ready over several entries until a newer write replaces it (the ready frame
 * of the sub-VL changes) and is marked sent once, when its started frame has left. */
static void test_onwrite_not_started_kept(void)
{
    make_ready(1u, 0u, 1u);
    start_rc[NETIF_A] = NETIF_RC_NOT_READY;
    es_tx_entry(1u);
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(2u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(1u)->not_started));
    make_ready(1u, 0u, 7u);              /* a newer write replaced the message */
    start_rc[NETIF_A] = NETIF_RC_OK;
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(7u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_A]);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(107u, ev_log[ev_at(EV_TAKE, NETIF_A)].arg);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&vlc(1u)->not_started));
    ready[1][0] = false;
    es_tx_entry(1u);
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
    TEST_ASSERT_EQUAL_UINT32(107u, sent_body);
}

/* ---- LLR-TX-067, LLR-TX-020: the frame in flight ---- */

/* LLR-TX-011, LLR-TX-014, LLR-TX-020: gate (A) keeps the result open at the next entry of the VL:
 * no netif_tx_left(), no ready look, no start, nothing counted; once the gate passes, the result
 * (OK here: left) marks the frame sent and the next one goes. On two networks: A not taken while B
 * is open keeps the frame in flight, too. */
static void test_flight_open_no_frame(void)
{
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    spacing(NETIF_A, true);
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_LEFT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_READY, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_A)->spacing));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u)->skipped[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(1u)->not_started));
    spacing(NETIF_A, false);
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_A]);

    es_tx_init();
    make_ready(0u, 0u, 1u);
    es_tx_entry(0u);                     /* on A and B */
    left_rc[NETIF_A] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[NETIF_A] = 1u;
    spacing(NETIF_B, true);
    clear_log();
    es_tx_entry(0u);                     /* A not taken, B open */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LEFT, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_READY, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(NETIF_B)->spacing));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    spacing(NETIF_B, false);
    es_tx_entry(0u);                     /* B left: sent, the next frame goes on both */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
}

/* LLR-TX-067, LLR-TX-020, HLR-TX-044: started on A only and not taken: the same frame at the next
 * entries with the same SN, round robin unchanged, not marked sent; once it left: sent, the next
 * sub-VL with the next SN. */
static void test_flight_not_taken_repeats(void)
{
    uint32_t i;

    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    start_rc[NETIF_B] = NETIF_RC_NOT_READY;
    es_tx_entry(0u);
    left_rc[NETIF_A] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[NETIF_A] = 1u;
    for (i = 1u; i <= 3u; i++) {
        clear_log();
        es_tx_entry(0u);
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_at(EV_READY, 0u)].arg);
        TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
        TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_A]);
        TEST_ASSERT_EQUAL_UINT32(101u, ev_log[ev_at(EV_TAKE, NETIF_A)].arg);
        TEST_ASSERT_TRUE(ev_at(EV_RELEASE, NETIF_A) < ev_at(EV_TAKE, NETIF_A));
        TEST_ASSERT_EQUAL_UINT64(i, count64_read(&vlc(0u)->not_sent[NETIF_A]));
    }
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    left_rc[NETIF_A] = NETIF_RC_OK;
    start_dropped[NETIF_A] = 0u;
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_at(EV_SENT, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(2u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_A]);
}

/* One case of test_flight_left_on_one(): frame 1 (sub-VL 0) started on both networks, not taken on
 * bad, left on good. order 0: both results at the next entry; 1: the result of bad later; 2: the
 * result of good later (gate (A) holds the later one back for one entry). */
static void left_on_one(netif_id_t bad, netif_id_t good, uint32_t order)
{
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    es_tx_entry(0u);
    left_rc[bad] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[bad] = 1u;
    spacing(bad, order == 1u);
    spacing(good, order == 2u);
    clear_log();
    if (order == 2u) {
        es_tx_entry(0u);                 /* not taken on bad, good open: still in flight */
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
        spacing(good, false);
    }
    es_tx_entry(0u);                     /* left on good: sent, frame 2 goes */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_at(EV_SENT, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_log[ev_at(EV_READY, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, good));
    TEST_ASSERT_EQUAL_UINT32(2u, ev_log[ev_at(EV_START, good)].arg);
    TEST_ASSERT_EQUAL_UINT32((order == 1u) ? 0u : 1u, ev_n(EV_START, bad));
    ready[0][0] = false;
    ready[0][1] = false;
    spacing(bad, false);
    if (order != 1u) {
        left_rc[bad] = NETIF_RC_OK;      /* order 1: bad still holds frame 1, not taken */
    }
    clear_log();
    es_tx_entry(0u);                     /* frame 2 left: the only further sent mark */
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_log[ev_at(EV_SENT, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(102u, sent_body);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
}

/* LLR-TX-067: started on A and B, left on one only (A or B), each order of the results: marked
 * sent once, the round robin moved once, the frame not started again. */
static void test_flight_left_on_one(void)
{
    uint32_t order;

    for (order = 0u; order < 3u; order++) {
        setUp();
        left_on_one(NETIF_A, NETIF_B, order);
        setUp();
        left_on_one(NETIF_B, NETIF_A, order);
    }
}

/* LLR-TX-067, LLR-TX-016: left with a transmit error on the only network that started it (A or B):
 * the frame was or may have been on the wire: marked sent, counted, the next frame goes with the
 * next number; no repeat. */
static void test_flight_tx_failed_sent(void)
{
    netif_id_t n;

    for (n = 0u; n < NETIF_COUNT; n++) {
        setUp();
        make_ready(0u, 0u, 1u);
        make_ready(0u, 1u, 2u);
        start_rc[(n == NETIF_A) ? NETIF_B : NETIF_A] = NETIF_RC_NOT_READY;
        es_tx_entry(0u);
        left_rc[n] = NETIF_RC_TX_FAILED;
        clear_log();
        es_tx_entry(0u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
        TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));
        TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(n)->tx_errors));
        TEST_ASSERT_EQUAL_UINT32(2u, start_frame[n].body);
        TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[n]);
        clear_log();
        es_tx_entry(0u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
        TEST_ASSERT_EQUAL_UINT8(2u, sn_at_start[n]);
    }
}

/* Frame 1 of VL0 started on A only; the left state rc loses A: frame 1 is finished, it does not go
 * on B; the next frame goes there with the next SN; the body of frame 1 stays taken by A (no
 * release by es_tx). */
static void lost_other_network(int32_t rc)
{
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    start_rc[NETIF_B] = NETIF_RC_NOT_READY;
    es_tx_entry(0u);
    left_rc[NETIF_A] = rc;
    start_rc[NETIF_B] = NETIF_RC_OK;
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0x1u, es_tx_lost());
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(2u, start_frame[NETIF_B].body);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_B]);
    TEST_ASSERT_EQUAL_UINT32(102u, ev_log[ev_at(EV_TAKE, NETIF_B)].arg);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(2u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(102u, sent_body);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, NETIF_A));
    TEST_ASSERT_EQUAL_UINT8(2u, sn_at_start[NETIF_B]);
}

/* LLR-TX-067, LLR-TX-022, HLR-TX-043: held on the only network that started it. */
static void test_flight_held_other_network(void)
{
    lost_other_network(NETIF_RC_TX_HELD);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->held));
}

/* LLR-TX-067, LLR-TX-022, HLR-TX-043: the same for a hardware error of the left state, and for a
 * loss from outside an entry (es_tx_lose()): marked sent at once. */
static void test_flight_hw_error_other_network(void)
{
    lost_other_network(NETIF_RC_HW_ERROR);
    setUp();
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    clear_log();
    es_tx_lose(NETIF_A);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
    TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
    TEST_ASSERT_TRUE(ev_at(EV_SENT, 1u) < ev_at(EV_NETS_LOST, 0u));
    make_ready(1u, 0u, 2u);
    clear_log();
    es_tx_entry(1u);                     /* the flight ended: the next frame is looked at */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_READY, 1u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_started));
}

/* LLR-TX-020, LLR-TX-067: the flight of a frame as es_txport sees it: begin with its VL and sub-VL
 * at a start on at least one network, one for A and B, none when no network started it; end at the
 * last result only when every network that started it reported not taken (A not taken with B open:
 * not yet), before the next ready look, then a new begin for the frame that goes again; no end when
 * it is sent. */
static void test_flight_reported(void)
{
    make_ready(0u, 1u, 2u);
    start_rc[NETIF_A] = NETIF_RC_NOT_READY;
    start_rc[NETIF_B] = NETIF_RC_NOT_READY;
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT, 0xFFu) + ev_n(EV_FLIGHT_END, 0xFFu));
    start_rc[NETIF_A] = NETIF_RC_OK;
    start_rc[NETIF_B] = NETIF_RC_OK;
    clear_log();
    es_tx_entry(0u);                     /* on A and B */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_FLIGHT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_FLIGHT, 0u));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_log[ev_at(EV_FLIGHT, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));

    left_rc[NETIF_A] = NETIF_RC_TX_NOT_TAKEN;
    left_rc[NETIF_B] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[NETIF_A] = 1u;
    start_dropped[NETIF_B] = 1u;
    spacing(NETIF_B, true);
    clear_log();
    es_tx_entry(0u);                     /* B open */
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT, 0xFFu) + ev_n(EV_FLIGHT_END, 0xFFu));
    spacing(NETIF_B, false);
    es_tx_entry(0u);                     /* not taken on both: end, the frame goes again */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_FLIGHT_END, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_FLIGHT_END, 0u));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_log[ev_at(EV_FLIGHT_END, 0u)].arg);
    TEST_ASSERT_TRUE(ev_at(EV_FLIGHT_END, 0u) < ev_at(EV_READY, 0u));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_FLIGHT, 0u));
    TEST_ASSERT_TRUE(ev_at(EV_READY, 0u) < ev_at(EV_FLIGHT, 0u));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_log[ev_at(EV_FLIGHT, 0u)].arg);

    left_rc[NETIF_B] = NETIF_RC_OK;      /* left on B: the sent mark, no end */
    ready[0][1] = false;
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT, 0xFFu) + ev_n(EV_FLIGHT_END, 0xFFu));
}

/* LLR-TX-067, LLR-TX-020, LLR-TX-029: three results without a certain outcome (another code of
 * the left state, a loss from outside an entry, a held frame found at the entry of another VL):
 * the sent marks and flight reports es_txport receives, and the VL that counts the frame. */
static void test_flight_uncertain_sent_mark(void)
{
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    left_rc[NETIF_A] = NETIF_RC_NOT_READY;
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT, 0xFFu) + ev_n(EV_FLIGHT_END, 0xFFu));

    setUp();
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    clear_log();
    es_tx_lose(NETIF_A);
    es_tx_lose(NETIF_B);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT, 0xFFu) + ev_n(EV_FLIGHT_END, 0xFFu));

    setUp();
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);
    left_rc[NETIF_A] = NETIF_RC_TX_HELD;
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->uncertain));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->uncertain));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT, 0xFFu) + ev_n(EV_FLIGHT_END, 0xFFu));
}

/* LLR-TX-067, LLR-TX-015: any other code of the left state: the frame is finished, its body stays
 * taken and nothing starts; a later OK only releases the body, the next message goes with the next
 * number. */
static void test_flight_other_code(void)
{
    const int32_t rcs[2] = { NETIF_RC_NOT_READY, NETIF_RC_NOT_CONFIGURED };
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        setUp();
        make_ready(1u, 0u, 1u);
        es_tx_entry(1u);
        left_rc[NETIF_A] = rcs[i];
        make_ready(1u, 0u, 2u);
        clear_log();
        es_tx_entry(1u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
        TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_READY, 1u));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, 0xFFu));
        TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_started));
        es_tx_entry(1u);                 /* the same code again: no second mark */
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
        left_rc[NETIF_A] = NETIF_RC_OK;
        clear_log();
        es_tx_entry(1u);
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, NETIF_A));
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
        TEST_ASSERT_EQUAL_UINT32(2u, start_frame[NETIF_A].body);
        TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_A]);
    }
}

/* LLR-TX-067: the result read at an entry of another VL ends the flight of the VL whose frame the
 * network holds: left (sent mark of VL1 at the VL0 entry) and not taken (VL1 frame again). */
static void test_flight_result_at_other_vl(void)
{
    make_ready(1u, 0u, 1u);
    make_ready(0u, 0u, 5u);
    es_tx_entry(1u);
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 1u));
    TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(105u, sent_body);
    left_rc[NETIF_A] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[NETIF_A] = 1u;
    clear_log();
    es_tx_entry(0u);                     /* VL1 frame with SN 1 not taken, replaced on A */
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(1u)->not_sent[NETIF_A]));
    left_rc[NETIF_A] = NETIF_RC_OK;
    start_dropped[NETIF_A] = 0u;
    clear_log();
    es_tx_entry(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 1u));
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_A]);     /* not taken: 1 again */
}

/* LLR-TX-067: an older frame still held by B (its message already sent by A) does not touch the
 * newer flight of the same VL on A: its result on B, left or not taken, only releases or keeps the
 * body; the newer frame waits for A. */
static void test_flight_older_frame(void)
{
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        setUp();
        make_ready(0u, 0u, 1u);
        make_ready(0u, 1u, 2u);
        es_tx_entry(0u);                 /* frame 1 on A and B */
        spacing(NETIF_B, true);
        es_tx_entry(0u);                 /* frame 1 left on A; frame 2 on A only */
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
        TEST_ASSERT_EQUAL_UINT32(2u, start_frame[NETIF_A].body);
        spacing(NETIF_B, false);
        spacing(NETIF_A, true);
        left_rc[NETIF_B] = (i == 0u) ? NETIF_RC_OK : NETIF_RC_TX_NOT_TAKEN;
        clear_log();
        es_tx_entry(0u);                 /* result of frame 1 on B; frame 2 open on A */
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LEFT, NETIF_B));
        TEST_ASSERT_EQUAL_UINT32((i == 0u) ? 1u : 0u, ev_n(EV_RELEASE, NETIF_B));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_READY, 0xFFu));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
        spacing(NETIF_A, false);
        es_tx_entry(0u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
        TEST_ASSERT_EQUAL_UINT32(102u, sent_body);
    }
}

/* ---- LLR-TX-067, LLR-TX-017, LLR-TX-020: sequence number spent by the result ---- */

/* An entry of VL v that starts its frame on network n with sequence number sn and body body. */
static void entry_starts(uint32_t v, netif_id_t n, uint32_t sn, uint32_t body)
{
    clear_log();
    es_tx_entry(v);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, n));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)sn, sn_at_start[n]);
    TEST_ASSERT_EQUAL_UINT32(body, start_frame[n].body);
}

/* The frame started last is not taken by n (its next start reports it dropped), or it left. */
static void not_taken(netif_id_t n, bool on)
{
    left_rc[n] = on ? NETIF_RC_TX_NOT_TAKEN : NETIF_RC_OK;
    start_dropped[n] = on ? 1u : 0u;
}

/* VL 0 of A and B started on network n alone (the other one refuses, not ready) and not taken at
 * several entries in a row: the same number every time, 0 after a reset too. The frame goes on
 * being reported not taken while n refuses the start not ready (before it removes the frame),
 * then the next start replaces it; a late start removes it and starts nothing. Once it left, the
 * next number. */
static void sn_kept_alone(netif_id_t n)
{
    const netif_id_t other = (n == NETIF_A) ? NETIF_B : NETIF_A;
    uint32_t i;

    start_rc[other] = NETIF_RC_NOT_READY;
    make_ready(0u, 0u, 1u);
    entry_starts(0u, n, 0u, 1u);
    not_taken(n, true);
    for (i = 0u; i < 4u; i++) {
        entry_starts(0u, n, 0u, 1u);
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    }
    TEST_ASSERT_EQUAL_UINT64(4u, count64_read(&vlc(0u)->not_sent[n]));
    start_rc[n] = NETIF_RC_NOT_READY;        /* starts nothing, the frame not taken stays */
    start_dropped[n] = 0u;
    for (i = 0u; i < 3u; i++) {
        entry_starts(0u, n, 0u, 1u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LEFT, n));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, n));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT, 0xFFu));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    }
    TEST_ASSERT_EQUAL_UINT64(3u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(4u, count64_read(&vlc(0u)->not_sent[n]));
    start_rc[n] = NETIF_RC_OK;               /* ready again: replaced by the start */
    start_dropped[n] = 1u;
    entry_starts(0u, n, 0u, 1u);
    TEST_ASSERT_EQUAL_UINT64(5u, count64_read(&vlc(0u)->not_sent[n]));
    start_rc[n] = NETIF_RC_TX_LATE;          /* removed, nothing started */
    entry_starts(0u, n, 0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(4u, count64_read(&vlc(0u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(6u, count64_read(&vlc(0u)->not_sent[n]));
    start_rc[n] = NETIF_RC_OK;
    not_taken(n, false);                     /* no frame on n since the removal */
    entry_starts(0u, n, 0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    entry_starts(0u, n, 1u, 1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    not_taken(n, true);
    entry_starts(0u, n, 1u, 1u);
}

/* LLR-TX-067, LLR-TX-017, LLR-TX-020: sn_kept_alone() on A and on B. */
static void test_sn_kept_one_network(void)
{
    sn_kept_alone(NETIF_A);
    setUp();
    sn_kept_alone(NETIF_B);
}

/* LLR-TX-067: number 255 not taken goes again as 255; 1 follows only after 255 is spent. */
static void test_sn_kept_255(void)
{
    uint32_t i;

    make_ready(1u, 0u, 1u);
    for (i = 0u; i <= 255u; i++) {
        entry_starts(1u, NETIF_A, i, 1u);
    }
    not_taken(NETIF_A, true);
    entry_starts(1u, NETIF_A, 255u, 1u);
    entry_starts(1u, NETIF_A, 255u, 1u);
    not_taken(NETIF_A, false);
    entry_starts(1u, NETIF_A, 1u, 1u);
}

/* LLR-TX-067: started on A and B, not taken on both, the results at one entry (late: NETIF_COUNT)
 * or that of network late one entry later: the same number on both, twice in a row. */
static void sn_kept_two_networks(netif_id_t late)
{
    uint32_t i;

    make_ready(0u, 0u, 1u);
    entry_starts(0u, NETIF_A, 0u, 1u);
    not_taken(NETIF_A, true);
    not_taken(NETIF_B, true);
    for (i = 0u; i < 2u; i++) {
        if (late < NETIF_COUNT) {
            spacing(late, true);
            clear_log();
            es_tx_entry(0u);             /* one result known, late open */
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
            spacing(late, false);
        }
        entry_starts(0u, NETIF_A, 0u, 1u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_B));
        TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_B]);
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    }
    not_taken(NETIF_A, false);
    not_taken(NETIF_B, false);
    entry_starts(0u, NETIF_A, 1u, 1u);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[NETIF_B]);
}

/* LLR-TX-067: not taken on A and B, the results in each order. */
static void test_sn_kept_two_networks(void)
{
    sn_kept_two_networks(NETIF_COUNT);
    setUp();
    sn_kept_two_networks(NETIF_A);
    setUp();
    sn_kept_two_networks(NETIF_B);
}

/* LLR-TX-067, HLR-TX-043, HLR-TX-044: frame 1 held on A finishes; frame 2 goes on B alone with
 * number 1 and is not taken: it goes again with number 1, the held frame has no part in it. */
static void test_sn_held_next_frame(void)
{
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    entry_starts(0u, NETIF_A, 0u, 1u);
    left_rc[NETIF_A] = NETIF_RC_TX_HELD;
    not_taken(NETIF_B, true);
    entry_starts(0u, NETIF_B, 1u, 2u);
    entry_starts(0u, NETIF_B, 1u, 2u);   /* frame 2 not taken: goes again, number 1 kept */
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    not_taken(NETIF_B, false);
    entry_starts(0u, NETIF_B, 2u, 1u);
    TEST_ASSERT_EQUAL_UINT32(102u, sent_body);
}

/* ---- LLR-TX-067, HLR-TX-043, HLR-TX-044: the two outcomes ---- */

/* Every result of a frame in flight on one network. */
#define RESULTS  8u
static const int32_t results[RESULTS] = { NETIF_RC_OK, NETIF_RC_TX_FAILED, NETIF_RC_TX_HELD,
                                          NETIF_RC_HW_ERROR, NETIF_RC_NOT_READY,
                                          NETIF_RC_NOT_CONFIGURED, RC_LOSE, NETIF_RC_TX_NOT_TAKEN };

/* The result lets the next start on its network go on. */
static bool goes_on(int32_t rc)
{
    return (rc == NETIF_RC_OK) || (rc == NETIF_RC_TX_FAILED) || (rc == NETIF_RC_TX_NOT_TAKEN);
}

/* The result marks its network lost. */
static bool loses(int32_t rc)
{
    return (rc == NETIF_RC_TX_HELD) || (rc == NETIF_RC_HW_ERROR) || (rc == RC_LOSE);
}

/* The next result on n is rc; RC_LOSE: n is lost now. */
static void give_result(netif_id_t n, int32_t rc)
{
    if (rc == RC_LOSE) {
        es_tx_lose(n);
    } else {
        left_rc[n] = rc;
        start_dropped[n] = (rc == NETIF_RC_TX_NOT_TAKEN) ? 1u : 0u;
    }
}

/* VL0 counts n frames finished without a certain result, every other VL none. */
static void check_uncertain(uint32_t n)
{
    uint32_t v;

    TEST_ASSERT_EQUAL_UINT64(n, count64_read(&vlc(0u)->uncertain));
    for (v = 1u; v < FAKE_CFG_VLS; v++) {
        TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(v)->uncertain));
    }
}

/* Frame 1 (sub-VL 0) with number sn started on x alone, the other network y usable again; then the
 * uncertain result rc on x, after a newer message took the place of frame 1 in sub-VL 0: one sent
 * mark with the body in flight, no end of the flight reported, the body not released, the next
 * frame (sub-VL 1) on y with number next, the one after it with the number after next. */
static void uncertain_alone(netif_id_t x, int32_t rc, uint32_t sn, uint32_t next)
{
    const netif_id_t y = (x == NETIF_A) ? NETIF_B : NETIF_A;
    uint32_t i;

    make_ready(0u, 0u, 1u);
    start_rc[y] = NETIF_RC_NOT_READY;
    for (i = 0u; i <= sn; i++) {
        entry_starts(0u, x, i, 1u);
    }
    make_ready(0u, 0u, 7u);
    make_ready(0u, 1u, 2u);
    start_rc[y] = NETIF_RC_OK;
    clear_log();
    give_result(x, rc);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_at(EV_SENT, 0u)].arg);
    TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
    TEST_ASSERT_TRUE(ev_at(EV_SENT, 0u) < ev_at(EV_READY, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, x));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, x));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, y));
    TEST_ASSERT_EQUAL_UINT32(2u, start_frame[y].body);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)next, sn_at_start[y]);

    TEST_ASSERT_EQUAL_UINT32(loses(rc) ? ((uint32_t)1u << x) : 0u, es_tx_lost());
    TEST_ASSERT_EQUAL_INT((int)loses(rc), (int)es_tx_degraded());
    TEST_ASSERT_EQUAL_UINT64(loses(rc) ? 1u : 0u, count64_read(&netc(x)->lost));
    TEST_ASSERT_EQUAL_UINT64((rc == NETIF_RC_TX_HELD) ? 1u : 0u, count64_read(&netc(x)->held));
    TEST_ASSERT_EQUAL_UINT64(((rc == NETIF_RC_NOT_READY) || (rc == RC_LOSE)) ? 1u : 0u,
                             count64_read(&netc(x)->unavailable));
    TEST_ASSERT_EQUAL_UINT64((rc == NETIF_RC_NOT_CONFIGURED) ? 1u : 0u,
                             count64_read(&netc(x)->refused));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(x)->tx_errors));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&netc(x)->not_sent));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->skipped[x]));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&vlc(0u)->not_started));
    check_uncertain(1u);
    entry_starts(0u, y, next + 1u, 7u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(102u, sent_body);
    check_uncertain(1u);
}

/* LLR-TX-067, LLR-TX-015, 022, 026, 029, HLR-TX-024, HLR-TX-043: each uncertain result alone, on A
 * and on B, with the numbers 0 to 1, 5 to 6 and 255 to 1. */
static void test_uncertain_alone_finished(void)
{
    const uint32_t sn[3] = { 0u, 5u, 255u };
    const uint32_t next[3] = { 1u, 6u, 1u };
    uint32_t i;
    uint32_t k;

    for (i = 0u; i < RESULTS; i++) {
        if (!goes_on(results[i])) {      /* the uncertain ones */
            for (k = 0u; k < 3u; k++) {
                setUp();
                uncertain_alone(NETIF_A, results[i], sn[k], next[k]);
                setUp();
                uncertain_alone(NETIF_B, results[i], sn[k], next[k]);
            }
        }
    }
}

/* The own handling of result r on n, whatever the frame's outcome: error, held and lost. */
static void check_net_effect(netif_id_t n, int32_t r)
{
    TEST_ASSERT_EQUAL_UINT64((r == NETIF_RC_TX_FAILED) ? 1u : 0u,
                             count64_read(&netc(n)->tx_errors));
    TEST_ASSERT_EQUAL_UINT64((r == NETIF_RC_TX_HELD) ? 1u : 0u, count64_read(&netc(n)->held));
    TEST_ASSERT_EQUAL_UINT64(loses(r) ? 1u : 0u, count64_read(&netc(n)->lost));
    TEST_ASSERT_EQUAL_UINT32(loses(r) ? 1u : 0u, (es_tx_lost() >> n) & 1u);
}

/* Frame 1 (sub-VL 0) started on both networks, frame 2 (sub-VL 1) ready; then the result r1 on x
 * at an entry where gate (A) keeps the result of y open. */
static void pair_first(netif_id_t x, netif_id_t y, int32_t r1)
{
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    entry_starts(0u, x, 0u, 1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, y));
    spacing(y, true);
    clear_log();
    give_result(x, r1);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, y));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, y));
    check_net_effect(x, r1);
}

/* Then the result r2 on y, at an entry where gate (A) stops x. */
static void pair_second(netif_id_t x, netif_id_t y, int32_t r2)
{
    spacing(y, false);
    spacing(x, true);
    clear_log();
    give_result(y, r2);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, x));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, x));
    check_net_effect(y, r2);
    spacing(x, false);
}

/* An entry after it, every frame in flight left: the next frame with number sn on each network not
 * lost. */
static void pair_next(uint32_t sn)
{
    netif_id_t n;

    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));
    for (n = 0u; n < NETIF_COUNT; n++) {
        const bool lost = (((es_tx_lost() >> n) & 1u) != 0u);

        TEST_ASSERT_EQUAL_UINT32(lost ? 0u : 1u, ev_n(EV_START, n));
        if (!lost) {
            TEST_ASSERT_EQUAL_UINT8((uint8_t)sn, sn_at_start[n]);
        }
    }
}

/* The body of a frame not taken by n, released and counted once by the start that reports the
 * drop. */
static void check_dropped_at_start(netif_id_t n)
{
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, n));
    TEST_ASSERT_TRUE(ev_at(EV_START, n) < ev_at(EV_RELEASE, n));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(n)->not_sent));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->not_sent[n]));
}

/* First result r1 on x left, with or without a transmit error: frame 1 finished, frame 2 in flight
 * on x alone; the result r2 of frame 1 on y has only its effect on y. */
static void pair_left_first(netif_id_t x, netif_id_t y, int32_t r1, int32_t r2)
{
    const bool dropped = (r2 == NETIF_RC_TX_NOT_TAKEN);

    pair_first(x, y, r1);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_READY, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE, x));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, x));
    TEST_ASSERT_EQUAL_UINT32(2u, start_frame[x].body);
    TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[x]);

    pair_second(x, y, r2);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_READY, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, y));
    TEST_ASSERT_EQUAL_UINT32((goes_on(r2) && (!dropped)) ? 1u : 0u, ev_n(EV_RELEASE, y));

    left_rc[x] = NETIF_RC_OK;            /* frame 2 left */
    if (!dropped) {
        left_rc[y] = NETIF_RC_OK;
    }
    pair_next(2u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(102u, sent_body);
    if (dropped) {
        check_dropped_at_start(y);
    }
    check_uncertain(0u);                 /* the certain result came first */
}

/* First result r1 on x not certain: frame 1 finished, x starts nothing, its body stays taken; a
 * further entry with y open marks nothing again; frame 2 starts on y alone when r2 allows it. */
static void pair_uncertain_first(netif_id_t x, netif_id_t y, int32_t r1, int32_t r2)
{
    const uint32_t started = goes_on(r2) ? 1u : 0u;

    pair_first(x, y, r1);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_READY, 0xFFu));
    check_uncertain(1u);
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));

    pair_second(x, y, r2);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(started, ev_n(EV_START, y));
    TEST_ASSERT_EQUAL_UINT32(started, ev_n(EV_RELEASE, y));
    if (goes_on(r2)) {
        TEST_ASSERT_EQUAL_UINT32(2u, start_frame[y].body);
        TEST_ASSERT_EQUAL_UINT8(1u, sn_at_start[y]);
    }
    if (r2 == NETIF_RC_TX_NOT_TAKEN) {
        check_dropped_at_start(y);
    }

    not_taken(x, false);
    not_taken(y, false);
    pair_next(1u + started);
    TEST_ASSERT_EQUAL_UINT32(started, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(101u + started, sent_body);
    check_uncertain(1u);                 /* once, whatever r2 was */
}

/* First result on x not taken: frame 1 stays in flight, the result r2 on y decides: finished, or
 * (not taken too) frame 1 again with the same number. */
static void pair_not_taken_first(netif_id_t x, netif_id_t y, int32_t r2)
{
    const uint32_t fin = (r2 != NETIF_RC_TX_NOT_TAKEN) ? 1u : 0u;
    const uint32_t started = goes_on(r2) ? 1u : 0u;

    pair_first(x, y, NETIF_RC_TX_NOT_TAKEN);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_READY, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, x));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, x));
    check_uncertain(0u);

    pair_second(x, y, r2);
    check_uncertain(goes_on(r2) ? 0u : 1u);
    TEST_ASSERT_EQUAL_UINT32(fin, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u - fin, ev_n(EV_FLIGHT_END, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(fin * 101u, sent_body);
    TEST_ASSERT_EQUAL_UINT32(started, ev_n(EV_START, y));
    TEST_ASSERT_EQUAL_UINT32(started, ev_n(EV_RELEASE, y));
    if (goes_on(r2)) {
        TEST_ASSERT_EQUAL_UINT32(1u + fin, start_frame[y].body);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)fin, sn_at_start[y]);
    }
    if (fin == 0u) {
        check_dropped_at_start(y);
    }

    not_taken(y, false);                 /* x: frame 1 not taken until its next start */
    pair_next(fin + started);
    TEST_ASSERT_EQUAL_UINT32(started, ev_n(EV_SENT, 0xFFu));
    check_dropped_at_start(x);
    check_uncertain(goes_on(r2) ? 0u : 1u);
}

/* Results r1 on x, then r2 on the other network. */
static void pair_case(netif_id_t x, int32_t r1, int32_t r2)
{
    const netif_id_t y = (x == NETIF_A) ? NETIF_B : NETIF_A;

    if (r1 == NETIF_RC_TX_NOT_TAKEN) {
        pair_not_taken_first(x, y, r2);
    } else if (goes_on(r1)) {
        pair_left_first(x, y, r1, r2);
    } else {
        pair_uncertain_first(x, y, r1, r2);
    }
}

/* LLR-TX-067, LLR-TX-015, 016, 022, 028, 029, HLR-TX-043, HLR-TX-044: every pair of results on A
 * and B, each network first: one sent mark and one advance at the first result other than not
 * taken, none when both are not taken; the later result keeps the handling of its own network and
 * does not touch a newer frame in flight. Counted without a certain result when the first result
 * other than not taken is not certain, once; not when it is certain, whatever comes later. */
static void test_result_pairs(void)
{
    uint32_t i;
    uint32_t k;

    for (i = 0u; i < RESULTS; i++) {
        for (k = 0u; k < RESULTS; k++) {
            setUp();
            pair_case(NETIF_A, results[i], results[k]);
            setUp();
            pair_case(NETIF_B, results[i], results[k]);
        }
    }
}

/* LLR-TX-067, HLR-TX-044: started on x and y, not taken on x while y is open, then a further result
 * on x (held, bus error, not ready, x lost): not taken was final, so it finishes nothing and has
 * only its effect on x; y not taken too: the flight ends once and the frame goes again on y with
 * its number. */
static void test_not_taken_then_lost(void)
{
    const int32_t rcs[4] = { NETIF_RC_TX_HELD, NETIF_RC_HW_ERROR, NETIF_RC_NOT_READY, RC_LOSE };
    uint32_t i;
    netif_id_t x;

    for (i = 0u; i < 4u; i++) {
        for (x = 0u; x < NETIF_COUNT; x++) {
            const netif_id_t y = (x == NETIF_A) ? NETIF_B : NETIF_A;

            setUp();
            pair_first(x, y, NETIF_RC_TX_NOT_TAKEN);
            clear_log();
            start_dropped[x] = 0u;
            give_result(x, rcs[i]);
            es_tx_entry(0u);
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu) + ev_n(EV_FLIGHT_END, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_READY, 0xFFu) + ev_n(EV_START, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, 0xFFu));
            check_net_effect(x, rcs[i]);
            spacing(y, false);
            not_taken(y, true);
            entry_starts(0u, y, 0u, 1u);
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu) + ev_n(EV_START, x));
            TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_FLIGHT_END, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(101u, ev_log[ev_at(EV_TAKE, y)].arg);
            not_taken(y, false);
            entry_starts(0u, y, 1u, 2u);
            check_uncertain(0u);
            TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
        }
    }
}

/* LLR-TX-067, LLR-TX-022, HLR-TX-044: the frame not taken on both networks, then x lost by its next
 * start (bus error, held), before or after the start on y: no sent mark, no advance; the frame goes
 * again on y with its number. */
static void test_not_taken_start_lost(void)
{
    const int32_t rcs[2] = { NETIF_RC_HW_ERROR, NETIF_RC_TX_HELD };
    uint32_t i;
    netif_id_t x;

    for (i = 0u; i < 2u; i++) {
        for (x = 0u; x < NETIF_COUNT; x++) {
            const netif_id_t y = (x == NETIF_A) ? NETIF_B : NETIF_A;

            setUp();
            make_ready(0u, 0u, 1u);
            make_ready(0u, 1u, 2u);
            entry_starts(0u, y, 0u, 1u);
            left_rc[x] = NETIF_RC_TX_NOT_TAKEN;
            not_taken(y, true);
            start_rc[x] = rcs[i];        /* refused before it removes the frame: dropped 0 */
            entry_starts(0u, y, 0u, 1u);
            TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, x));
            TEST_ASSERT_EQUAL_UINT32((uint32_t)1u << x, es_tx_lost());
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_FLIGHT_END, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_FLIGHT, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TAKE, x) + ev_n(EV_RELEASE, x));
            TEST_ASSERT_EQUAL_UINT32(101u, ev_log[ev_at(EV_TAKE, y)].arg);
            entry_starts(0u, y, 0u, 1u);     /* not taken on y once more */
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu) + ev_n(EV_START, x));
            not_taken(y, false);
            entry_starts(0u, y, 1u, 2u);
            check_uncertain(0u);
            TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
        }
    }
}

/* Results a on A and b on B for the same entry: the frame is finished by one that is not certain. A
 * loss comes before the entry, then A is read before B. */
static bool finished_uncertain(int32_t a, int32_t b)
{
    const int32_t first = (a != NETIF_RC_TX_NOT_TAKEN) ? a : b;

    return (a == RC_LOSE) || (b == RC_LOSE) || (!goes_on(first));
}

/* LLR-TX-067, LLR-TX-029, HLR-TX-043, HLR-TX-044: the same pairs with both results at one entry;
 * then, the frames in flight left, the number advanced once for each finished frame. */
static void test_result_pairs_one_entry(void)
{
    uint32_t i;
    uint32_t k;
    netif_id_t n;

    for (i = 0u; i < RESULTS; i++) {
        for (k = 0u; k < RESULTS; k++) {
            const bool fin = (results[i] != NETIF_RC_TX_NOT_TAKEN) ||
                             (results[k] != NETIF_RC_TX_NOT_TAKEN);
            const bool started = goes_on(results[i]) || goes_on(results[k]);

            setUp();
            make_ready(0u, 0u, 1u);
            make_ready(0u, 1u, 2u);
            es_tx_entry(0u);
            clear_log();
            give_result(NETIF_A, results[i]);
            give_result(NETIF_B, results[k]);
            es_tx_entry(0u);
            TEST_ASSERT_EQUAL_UINT32(fin ? 1u : 0u, ev_n(EV_SENT, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(fin ? 0u : 1u, ev_n(EV_FLIGHT_END, 0xFFu));
            for (n = 0u; n < NETIF_COUNT; n++) {
                const int32_t rc = (n == NETIF_A) ? results[i] : results[k];

                TEST_ASSERT_EQUAL_UINT32(goes_on(rc) ? 1u : 0u, ev_n(EV_START, n));
                if (goes_on(rc)) {
                    TEST_ASSERT_EQUAL_UINT32(fin ? 2u : 1u, start_frame[n].body);
                    TEST_ASSERT_EQUAL_UINT8(fin ? 1u : 0u, sn_at_start[n]);
                }
                check_net_effect(n, rc);
            }
            not_taken(NETIF_A, false);
            not_taken(NETIF_B, false);
            pair_next((fin ? 1u : 0u) + (started ? 1u : 0u));
            TEST_ASSERT_EQUAL_UINT32(started ? 1u : 0u, ev_n(EV_SENT, 0xFFu));
            check_uncertain(finished_uncertain(results[i], results[k]) ? 1u : 0u);
        }
    }
}

/* LLR-TX-067, LLR-TX-022, LLR-TX-066, LLR-TX-011: the loss of the last transmit network with the
 * result open there: the frame is marked sent once, before the networks lost are reported, which
 * latches the accident stop; after it an entry does nothing. */
static void test_last_network_lost(void)
{
    const int32_t rcs[3] = { NETIF_RC_TX_HELD, NETIF_RC_HW_ERROR, RC_LOSE };
    uint32_t i;
    netif_id_t last;

    for (i = 0u; i < 3u; i++) {
        for (last = 0u; last < NETIF_COUNT; last++) {
            setUp();
            latch_all_lost = true;
            make_ready(0u, 0u, 1u);
            make_ready(0u, 1u, 2u);
            es_tx_lose((last == NETIF_A) ? NETIF_B : NETIF_A);
            entry_starts(0u, last, 0u, 1u);
            TEST_ASSERT_FALSE(latched);
            clear_log();
            give_result(last, rcs[i]);
            es_tx_entry(0u);
            TEST_ASSERT_TRUE(latched);
            TEST_ASSERT_EQUAL_UINT32(0x3u, es_tx_lost());
            check_uncertain(1u);
            TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_SENT, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(101u, sent_body);
            TEST_ASSERT_TRUE(ev_at(EV_SENT, 0u) < ev_at(EV_NETS_LOST, 0u));
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_FLIGHT_END, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
            TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, 0xFFu));
            clear_log();
            es_tx_entry(0u);
            TEST_ASSERT_EQUAL_UINT32(0u, ev_count);
        }
    }
}

/* LLR-TX-029, LLR-TX-067: no count for a frame not started, left, left with a transmit error or not
 * taken, on A and B and on each network alone; one more for each frame that is finished without a
 * certain result, also when the same network gave one before (not ready, then ready again). */
static void test_uncertain_count(void)
{
    netif_id_t x;
    uint32_t i;

    for (x = 0u; x <= NETIF_COUNT; x++) {        /* NETIF_COUNT: both networks start */
        const netif_id_t n = (x < NETIF_COUNT) ? x : NETIF_A;
        const netif_id_t y = (n == NETIF_A) ? NETIF_B : NETIF_A;

        setUp();
        make_ready(0u, 0u, 1u);
        start_rc[n] = NETIF_RC_NOT_READY;
        start_rc[y] = NETIF_RC_NOT_READY;
        es_tx_entry(0u);                         /* not started */
        TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&vlc(0u)->not_started));
        start_rc[n] = NETIF_RC_OK;
        start_rc[y] = (x < NETIF_COUNT) ? NETIF_RC_NOT_READY : NETIF_RC_OK;
        entry_starts(0u, n, 0u, 1u);
        entry_starts(0u, n, 1u, 1u);             /* left */
        left_rc[n] = NETIF_RC_TX_FAILED;
        left_rc[y] = (x < NETIF_COUNT) ? NETIF_RC_OK : NETIF_RC_TX_FAILED;
        entry_starts(0u, n, 2u, 1u);             /* left with a transmit error */
        not_taken(n, true);
        not_taken(y, x == NETIF_COUNT);
        entry_starts(0u, n, 2u, 1u);             /* not taken: the same frame again */
        not_taken(n, false);
        not_taken(y, false);
        check_uncertain(0u);
        for (i = 1u; i <= 3u; i++) {
            left_rc[n] = NETIF_RC_NOT_READY;
            left_rc[y] = NETIF_RC_NOT_READY;
            es_tx_entry(0u);                     /* finished, nothing started */
            check_uncertain(i);
            es_tx_entry(0u);                     /* no frame in flight */
            check_uncertain(i);
            left_rc[n] = NETIF_RC_OK;
            left_rc[y] = NETIF_RC_OK;
            entry_starts(0u, n, 2u + i, 1u);
            check_uncertain(i);
        }
    }
}

/* LLR-TX-067: frame 1 left on A, its result on B (left, not taken, held, not ready) read while
 * frame 2 is in flight on A only and then not taken: frame 2 keeps its number 1. */
static void test_sn_older_result(void)
{
    const int32_t rcs[4] = { NETIF_RC_OK, NETIF_RC_TX_NOT_TAKEN, NETIF_RC_TX_HELD,
                             NETIF_RC_NOT_READY };
    uint32_t i;

    for (i = 0u; i < 4u; i++) {
        setUp();
        make_ready(0u, 0u, 1u);
        make_ready(0u, 1u, 2u);
        entry_starts(0u, NETIF_A, 0u, 1u);
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TAKE, NETIF_B));
        spacing(NETIF_B, true);
        entry_starts(0u, NETIF_A, 1u, 2u);
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TAKE, NETIF_B));
        spacing(NETIF_B, false);
        spacing(NETIF_A, true);
        left_rc[NETIF_B] = rcs[i];
        clear_log();
        es_tx_entry(0u);                 /* result of frame 1 on B */
        TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_LEFT, NETIF_B));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_START, 0xFFu));
        spacing(NETIF_A, false);
        not_taken(NETIF_A, true);
        entry_starts(0u, NETIF_A, 1u, 2u);
        not_taken(NETIF_A, false);
        entry_starts(0u, NETIF_A, 2u, 1u);
    }
}

/* LLR-TX-067: a sampling message replaced by a newer write while its frame was not taken: the newer
 * message goes with the same number. */
static void test_sn_newer_message(void)
{
    make_ready(1u, 0u, 1u);
    entry_starts(1u, NETIF_A, 0u, 1u);
    make_ready(1u, 0u, 7u);
    not_taken(NETIF_A, true);
    entry_starts(1u, NETIF_A, 0u, 7u);
    not_taken(NETIF_A, false);
    entry_starts(1u, NETIF_A, 1u, 7u);
    TEST_ASSERT_EQUAL_UINT32(107u, sent_body);
}

/* ---- LLR-TX-026, LLR-TX-029: 64-bit counts ---- */

/* Every count of network n and of VL v (both networks) as a list of count pointers; returns the
 * number of entries (8 + 2 + 2 x NETIF_COUNT). */
static uint32_t count_list(volatile es_tx_counts_t *w, netif_id_t n, uint32_t v,
                           volatile count64_t **out)
{
    volatile es_tx_vl_counts_t *c = &fake_storage.tx_vl_counts[v];
    uint32_t k = 0u;
    uint32_t m;

    out[k++] = &w->net[n].spacing;
    out[k++] = &w->net[n].late;
    out[k++] = &w->net[n].held;
    out[k++] = &w->net[n].unavailable;
    out[k++] = &w->net[n].refused;
    out[k++] = &w->net[n].not_sent;
    out[k++] = &w->net[n].tx_errors;
    out[k++] = &w->net[n].lost;
    out[k++] = &c->not_started;
    out[k++] = &c->uncertain;
    for (m = 0u; m < NETIF_COUNT; m++) {
        out[k++] = &c->not_sent[m];
        out[k++] = &c->skipped[m];
    }
    return k;
}

#define COUNT_LIST_MAX (10u + (2u * NETIF_COUNT))

/* LLR-TX-026, LLR-TX-029: every count of a network and of a VL at 0xFFFFFFFF goes on to 2^32 by
 * its own increment path (carry into the high half, no saturation): VL1 on A, one start, then
 * dropped report with TX_LATE (not_sent net and VL, late), TX_FAILED left with NOT_READY
 * (tx_errors, unavailable), another code of the left state (refused), gate (A) (spacing), one more
 * start and TX_HELD of its frame (held, lost, uncertain; A then lost). Each refused entry also
 * counts skipped[A] and not_started of VL1. */
static void test_counts_carry(void)
{
    volatile es_tx_counts_t *w = (volatile es_tx_counts_t *)(uintptr_t)es_tx_counts();
    volatile count64_t *all[COUNT_LIST_MAX];
    const uint32_t nc = count_list(w, NETIF_A, 1u, all);
    uint32_t i;

    for (i = 0u; i < nc; i++) {
        all[i]->hi = 0u;
        all[i]->lo = 0xFFFFFFFFu;
    }
    make_ready(1u, 0u, 1u);
    es_tx_entry(1u);                     /* started on A, nothing counted */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TAKE, NETIF_A));
    left_rc[NETIF_A] = NETIF_RC_TX_NOT_TAKEN;
    start_dropped[NETIF_A] = 1u;
    start_rc[NETIF_A] = NETIF_RC_TX_LATE;
    es_tx_entry(1u);                     /* not_sent (net, VL), late */
    start_dropped[NETIF_A] = 0u;
    left_rc[NETIF_A] = NETIF_RC_OK;
    start_rc[NETIF_A] = NETIF_RC_OK;
    es_tx_entry(1u);                     /* started again */
    left_rc[NETIF_A] = NETIF_RC_TX_FAILED;
    start_rc[NETIF_A] = NETIF_RC_NOT_READY;
    es_tx_entry(1u);                     /* tx_errors, unavailable */
    left_rc[NETIF_A] = NETIF_RC_NOT_CONFIGURED;
    es_tx_entry(1u);                     /* refused */
    left_rc[NETIF_A] = NETIF_RC_OK;
    kept[NETIF_A] = true;
    kept_tref[NETIF_A] = fake_now;
    kept_span[NETIF_A] = 100u;
    es_tx_entry(1u);                     /* spacing */
    kept[NETIF_A] = false;
    start_rc[NETIF_A] = NETIF_RC_OK;
    es_tx_entry(1u);                     /* started, nothing counted */
    TEST_ASSERT_EQUAL_UINT64(0xFFFFFFFFull, count64_read(&vlc(1u)->uncertain));
    left_rc[NETIF_A] = NETIF_RC_TX_HELD;
    es_tx_entry(1u);                     /* held, lost, uncertain */
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&vlc(1u)->uncertain));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&netc(NETIF_A)->spacing));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&netc(NETIF_A)->late));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&netc(NETIF_A)->held));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&netc(NETIF_A)->unavailable));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&netc(NETIF_A)->refused));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&netc(NETIF_A)->not_sent));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&netc(NETIF_A)->tx_errors));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&netc(NETIF_A)->lost));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&vlc(1u)->not_sent[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(0x100000004ull, count64_read(&vlc(1u)->not_started));
    TEST_ASSERT_EQUAL_UINT64(0x100000004ull, count64_read(&vlc(1u)->skipped[NETIF_A]));
    TEST_ASSERT_EQUAL_UINT64(0xFFFFFFFFull, count64_read(&vlc(1u)->not_sent[NETIF_B]));
    TEST_ASSERT_EQUAL_UINT64(0xFFFFFFFFull, count64_read(&vlc(1u)->skipped[NETIF_B]));
    es_tx_entry(1u);                     /* A lost: unavailable, skipped, not started */
    TEST_ASSERT_EQUAL_UINT64(0x100000001ull, count64_read(&netc(NETIF_A)->unavailable));
    TEST_ASSERT_EQUAL_UINT64(0x100000005ull, count64_read(&vlc(1u)->not_started));
}

/* LLR-TX-026, LLR-TX-029: es_tx_init() clears both halves of every count (every network, every
 * VL), the flags and the lost marks; no frame taken and none in flight (LLR-TX-067: a result after
 * it marks and releases nothing), round robin and SN from the start. */
static void test_init_clears(void)
{
    volatile es_tx_counts_t *w = (volatile es_tx_counts_t *)(uintptr_t)es_tx_counts();
    volatile count64_t *all[COUNT_LIST_MAX];
    netif_id_t n;
    uint32_t v;
    uint32_t i;
    uint32_t nc;

    make_ready(1u, 0u, 1u);
    make_ready(0u, 0u, 1u);
    make_ready(0u, 1u, 2u);
    start_rc[NETIF_A] = NETIF_RC_TX_HELD;
    es_tx_entry(1u);
    start_rc[NETIF_A] = NETIF_RC_OK;
    TEST_ASSERT_TRUE(es_tx_degraded());
    es_tx_entry(0u);                     /* round robin of VL0 to sub-VL 1 */
    es_tx_entry(0u);                     /* frame 2 in flight on B */
    for (n = 0u; n < NETIF_COUNT; n++) {
        for (v = 0u; v < FAKE_CFG_VLS; v++) {
            nc = count_list(w, n, v, all);
            for (i = 0u; i < nc; i++) {
                all[i]->hi = 0x100u + i;
                all[i]->lo = 0x200u + v;
            }
        }
    }
    es_tx_init();
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
    TEST_ASSERT_FALSE(es_tx_degraded());
    for (n = 0u; n < NETIF_COUNT; n++) {
        for (v = 0u; v < FAKE_CFG_VLS; v++) {
            nc = count_list(w, n, v, all);
            for (i = 0u; i < nc; i++) {
                TEST_ASSERT_EQUAL_HEX32(0u, all[i]->hi);
                TEST_ASSERT_EQUAL_HEX32(0u, all[i]->lo);
                TEST_ASSERT_EQUAL_UINT64(0u, count64_read(all[i]));
            }
        }
    }
    clear_log();
    es_tx_entry(0u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_SENT, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_START, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(1u, start_frame[NETIF_A].body);
    TEST_ASSERT_EQUAL_UINT8(0u, sn_at_start[NETIF_A]);
}

/* ---- LLR-TX-022, LLR-TX-066: lost and networks lost ---- */

/* LLR-TX-022, LLR-TX-066: each new lost network reported with the lost mask; once only. */
static void test_lose_reports_nets(void)
{
    es_tx_lose(NETIF_A);
    TEST_ASSERT_EQUAL_UINT32(0x1u, nets_lost_arg);
    es_tx_lose(NETIF_A);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_NETS_LOST, 0xFFu));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&netc(NETIF_A)->lost));
    es_tx_lose(NETIF_B);
    TEST_ASSERT_EQUAL_UINT32(0x3u, nets_lost_arg);
    TEST_ASSERT_EQUAL_UINT32(2u, ev_n(EV_NETS_LOST, 0xFFu));
    es_tx_lose(NETIF_COUNT);
    TEST_ASSERT_EQUAL_UINT32(2u, ev_n(EV_NETS_LOST, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(0x3u, es_tx_lost());
}

/* LLR-TX-022: es_tx_set_degraded() sets the flag; nothing else. */
static void test_set_degraded(void)
{
    TEST_ASSERT_FALSE(es_tx_degraded());
    es_tx_set_degraded();
    TEST_ASSERT_TRUE(es_tx_degraded());
    TEST_ASSERT_EQUAL_UINT32(0u, es_tx_lost());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_before_init);          /* first: no es_tx_init() before it */
    RUN_TEST(test_vl_counts_read);
    RUN_TEST(test_init_again);
    RUN_TEST(test_networks_a_then_b);
    RUN_TEST(test_gates_before_selection);
    RUN_TEST(test_networks_independent);
    RUN_TEST(test_networks_of_vl_only);
    RUN_TEST(test_not_a_transmit_vl);
    RUN_TEST(test_no_frame_no_skip_counted);
    RUN_TEST(test_lost_network_no_call);
    RUN_TEST(test_gate_a_spacing);
    RUN_TEST(test_gate_a_read_before_checks);
    RUN_TEST(test_gate_a_negative);
    RUN_TEST(test_gate_a_table_gap);
    RUN_TEST(test_gate_c_held);
    RUN_TEST(test_gate_c_hw_error);
    RUN_TEST(test_gate_c_not_ready);
    RUN_TEST(test_gate_c_go_on);
    RUN_TEST(test_gate_c_other_code);
    RUN_TEST(test_collect_failed_once);
    RUN_TEST(test_collect_ok);
    RUN_TEST(test_sn_before_start);
    RUN_TEST(test_sn_piece_missing);
    RUN_TEST(test_deadline);
    RUN_TEST(test_start_ok);
    RUN_TEST(test_start_results);
    RUN_TEST(test_start_hw_error_lost);
    RUN_TEST(test_dropped_before_code);
    RUN_TEST(test_dropped_with_refusal);
    RUN_TEST(test_dropped_ignored_bad_codes);
    RUN_TEST(test_round_robin);
    RUN_TEST(test_none_ready);
    RUN_TEST(test_sub_vl_count_outside);
    RUN_TEST(test_round_robin_reduced_count);
    RUN_TEST(test_accident_latched);
    RUN_TEST(test_sent_sn_advance);
    RUN_TEST(test_not_started_stays);
    RUN_TEST(test_onwrite_not_started_kept);
    RUN_TEST(test_flight_open_no_frame);
    RUN_TEST(test_flight_not_taken_repeats);
    RUN_TEST(test_flight_left_on_one);
    RUN_TEST(test_flight_tx_failed_sent);
    RUN_TEST(test_flight_held_other_network);
    RUN_TEST(test_flight_hw_error_other_network);
    RUN_TEST(test_flight_reported);
    RUN_TEST(test_flight_uncertain_sent_mark);
    RUN_TEST(test_flight_other_code);
    RUN_TEST(test_flight_result_at_other_vl);
    RUN_TEST(test_flight_older_frame);
    RUN_TEST(test_sn_kept_one_network);
    RUN_TEST(test_sn_kept_255);
    RUN_TEST(test_sn_kept_two_networks);
    RUN_TEST(test_sn_held_next_frame);
    RUN_TEST(test_sn_older_result);
    RUN_TEST(test_sn_newer_message);
    RUN_TEST(test_uncertain_alone_finished);
    RUN_TEST(test_result_pairs);
    RUN_TEST(test_result_pairs_one_entry);
    RUN_TEST(test_uncertain_count);
    RUN_TEST(test_not_taken_then_lost);
    RUN_TEST(test_not_taken_start_lost);
    RUN_TEST(test_last_network_lost);
    RUN_TEST(test_counts_carry);
    RUN_TEST(test_init_clears);
    RUN_TEST(test_lose_reports_nets);
    RUN_TEST(test_set_degraded);
    return UNITY_END();
}
