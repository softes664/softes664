/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: schedule handler (core/es_sched.c), with the fake decoded tables of
 * tests/core/fake/fake_config.c and link-time fakes in this file of the board services (counter,
 * arm, pend, RX raise, timing functions), es_tx (entry, degraded flag), es_accident (stop at the
 * schedule level), es_main (stopped marks) and es_txport (release). Every fake call goes into one
 * event log, so the tests see the order of the calls.
 *
 * Fake table (3000 ticks per ms, P = 384000 ticks, 100 Mb/s): VL0 transmit on A and B (lmax 200),
 * VL1 transmit on A (lmax 1518), VL2 receive on B; entries e0 at 0 TX VL0, e1 at 1000 ticks RX, e2
 * at 2000 ticks TX VL1 + RX. Fake f(x) = 10000 + 80 x x ns, T(x) = f(x) + 7000 ns (m: 21 ticks),
 * V = 1000 ns; J(A) 40000 ns, J(B) 60000 ns: Lb(A) = dn(39000) = 117, Lb(B) = dn(59000) = 177,
 * Le = 117 (both carry a TX VL); up(f(200)) = up(26000) = 78, up(f(1518)) = up(131440) = 395
 * ticks (up(T(200)) = 99, up(T(1518)) = 416). The spans lie in a fake storage of exactly the size of
 * the table (storage_fit.h), under AddressSanitizer.
 */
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
#include "es_tx.h"
#include "es_txport.h"
#include "netif.h"
#include "fake_config.h"
#include "fake_storage.h"
#include "storage_fit.h"

#if (FAKE_CFG_VLS < 3u) || (FAKE_CFG_ENTRIES < 3u)
#error "test_es_sched needs FAKE_CFG_VLS and FAKE_CFG_ENTRIES of at least 3"
#endif

#define P_TICKS   384000u
#define LOG_MAX   64u
#define LE        117

enum {
    EV_NOW = 1, EV_ARM, EV_PEND, EV_RX, EV_TX, EV_DEGRADED, EV_STOP, EV_RELEASE
};

typedef struct {
    uint32_t kind;
    uint32_t arg;
} ev_t;

static ev_t ev_log[LOG_MAX];
static uint32_t ev_count;

static void ev(uint32_t kind, uint32_t arg)
{
    if (ev_count < LOG_MAX) {
        ev_log[ev_count].kind = kind;
        ev_log[ev_count].arg = arg;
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

/* Argument of the last event of kind (0xFFFFFFFF when none). */
static uint32_t ev_last(uint32_t kind)
{
    uint32_t i;
    uint32_t a = 0xFFFFFFFFu;

    for (i = 0u; (i < ev_count) && (i < LOG_MAX); i++) {
        if (ev_log[i].kind == kind) {
            a = ev_log[i].arg;
        }
    }
    return a;
}

/* ---- fakes ---- */

static uint32_t now_in;                  /* first counter read of a run */
static uint32_t now_out;                 /* every later read */
static uint32_t now_calls;
static int32_t arm_rc;
static uint32_t f_fixed;                 /* not 0: f(x) of every x in ns (up() cases) */
static uint32_t f_speeds;                /* bit s: f(x) read at speed index s */
static uint32_t t_calls;                 /* reads of T(x) */
static uint32_t stopped;
static uint32_t stop_reason;

uint32_t board_time_now(void)
{
    const uint32_t v = (now_calls == 0u) ? now_in : now_out;

    now_calls++;
    ev(EV_NOW, v);
    return v;
}

int32_t board_sched_arm(uint32_t t_next)
{
    ev(EV_ARM, t_next);
    return arm_rc;
}

void board_sched_pend(void)
{
    ev(EV_PEND, 0u);
}

void board_rx_raise(void)
{
    ev(EV_RX, 0u);
}

uint32_t board_tx_time_ns(uint32_t x, uint32_t s)
{
    (void)s;
    t_calls++;
    return 17000u + (80u * x);
}

uint32_t board_tx_frame_ns(uint32_t x, uint32_t s)
{
    f_speeds |= (uint32_t)1u << s;
    if (f_fixed != 0u) {
        return f_fixed;
    }
    return 10000u + (80u * x);
}

uint32_t board_tx_var_ns(uint32_t s)
{
    (void)s;
    return 1000u;
}

void es_tx_entry(uint32_t vl_index)
{
    ev(EV_TX, vl_index);
}

void es_tx_set_degraded(void)
{
    ev(EV_DEGRADED, 0u);
}

void es_accident_stop_sched(uint32_t reason)
{
    ev(EV_STOP, reason);
    stop_reason = reason;
}

uint32_t es_main_stopped(void)
{
    return stopped;
}

void es_txport_release(netif_id_t net)
{
    ev(EV_RELEASE, net);
}

/* ---- helpers ---- */

static void vl(uint32_t i, uint8_t dir, uint8_t networks, uint16_t lmax)
{
    fake_cfg_vl[i].dir = dir;
    fake_cfg_vl[i].networks = networks;
    fake_cfg_vl[i].lmax = lmax;
    fake_cfg_vl[i].bag_ms = 1u;
    fake_cfg_vl[i].sub_vl_count = 1u;
    if (fake_cfg_global.vl_count <= i) {
        fake_cfg_global.vl_count = i + 1u;
    }
}

static void entry(uint32_t i, uint32_t t, uint16_t v, uint8_t actions)
{
    fake_cfg_entry[i].time_ticks = t;
    fake_cfg_entry[i].vl_index = v;
    fake_cfg_entry[i].actions = actions;
    if (fake_cfg_global.sched_count <= i) {
        fake_cfg_global.sched_count = i + 1u;
    }
}

/* One handler run: first counter read in, later reads out. */
static void run(uint32_t in, uint32_t out)
{
    now_in = in;
    now_out = out;
    now_calls = 0u;
    es_sched_handler();
}

/* Run on time: at the scheduled time of the current entry, leaving at once. */
static void run_on_time(void)
{
    const uint32_t t = es_sched_time();

    run(t, t + 1u);
}

/* Run d ticks after the scheduled time of the current entry. */
static void run_late(uint32_t d)
{
    const uint32_t t = es_sched_time();

    run(t + d, t + d + 1u);
}

static void clear_log(void)
{
    ev_count = 0u;
}

static const volatile es_sched_counts_t *cnt(void)
{
    return es_sched_counts();
}

static bool first_test = true;           /* test_before_init() runs, no es_sched_init() yet */

void setUp(void)
{
    fake_config_reset();
    fake_cfg_global.j_ns[0] = 40000u;
    fake_cfg_global.j_ns[1] = 60000u;
    vl(0u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)(ES_CFG_NET_A | ES_CFG_NET_B), 200u);
    vl(1u, (uint8_t)ES_CFG_DIR_TX, (uint8_t)ES_CFG_NET_A, 1518u);
    vl(2u, (uint8_t)ES_CFG_DIR_RX, (uint8_t)ES_CFG_NET_B, 1518u);
    entry(0u, 0u, 0u, (uint8_t)ES_CFG_ACT_TX);
    entry(1u, 1000u, (uint16_t)ES_CFG_NO_VL, (uint8_t)ES_CFG_ACT_RX);
    entry(2u, 2000u, 1u, (uint8_t)(ES_CFG_ACT_TX | ES_CFG_ACT_RX));
    arm_rc = BOARD_RC_OK;
    f_fixed = 0u;
    f_speeds = 0u;
    t_calls = 0u;
    stopped = 0u;
    stop_reason = 0u;
    now_calls = 0u;
    if (!first_test) {
        storage_fit();
        es_sched_init();
        (void)es_sched_begin(1000u);
    }
    clear_log();
}

void tearDown(void)
{
}

/* ---- start-up ---- */

/* LLR-TX-001, LLR-TX-021: before es_sched_init() (the array not yet taken), also with a passed
 * table, and after it without one: no start is kept and the handler does nothing. First test: no
 * es_sched_init() before it. */
static void test_before_init(void)
{
    uint32_t t_ref = 0u;
    uint32_t span = 0u;
    uint32_t i;

    for (i = 0u; i < 2u; i++) {
        es_sched_keep_start(NETIF_A, 5u, 0u);
        TEST_ASSERT_FALSE(es_sched_last_start(NETIF_A, &t_ref, &span));
        run(1000u, 1001u);
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_ARM));
        TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TX));
        fake_cfg_valid = false;
        es_sched_init();
        (void)es_sched_begin(1000u);
    }
    fake_cfg_valid = true;               /* valid again, but not at the start-up */
    es_sched_keep_start(NETIF_A, 5u, 0u);
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_A, &t_ref, &span));
    first_test = false;
}

/* LLR-TX-021: start-ups with different tables in one storage: the small one (VL0) writes only its
 * span, the whole one after it all spans; the small one again keeps no start of VL2 any more. */
static void test_init_again(void)
{
    uint32_t t_ref = 0u;
    uint32_t span = 0u;

    storage_fit();                       /* the size of the whole table, never written */
    fake_cfg_global.vl_count = 1u;
    es_sched_init();
    TEST_ASSERT_EQUAL_UINT32(78u, fake_storage.span[0]);
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5u, fake_storage.span[1]);
    fake_cfg_global.vl_count = 3u;
    es_sched_init();
    es_sched_keep_start(NETIF_B, 5u, 2u);
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_B, &t_ref, &span));
    TEST_ASSERT_EQUAL_UINT32(395u, span);
    es_sched_keep_start(NETIF_A, 5u, 3u);
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_A, &t_ref, &span));
    fake_cfg_global.vl_count = 1u;
    es_sched_init();
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_B, &t_ref, &span));
    es_sched_keep_start(NETIF_B, 5u, 2u);
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_B, &t_ref, &span));
}

/* ---- LLR-TX-001, LLR-TX-002: one entry per run, scheduled times ---- */

/* LLR-TX-001, LLR-TX-002: begin gives base + time of entry 0; each run handles one entry in table
 * order; after the last, entry 0 with the base increased by P. */
static void test_one_entry_per_run(void)
{
    TEST_ASSERT_EQUAL_UINT32(1000u, es_sched_begin(1000u));
    TEST_ASSERT_EQUAL_UINT32(1000u, es_sched_time());
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_last(EV_TX));
    TEST_ASSERT_EQUAL_UINT32(2000u, es_sched_time());
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT32(3000u, es_sched_time());
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(2u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_last(EV_TX));
    TEST_ASSERT_EQUAL_UINT32(1000u + P_TICKS, es_sched_time());
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(3u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT32(2000u + P_TICKS, es_sched_time());
}

/* LLR-TX-001, LLR-TX-002: a late run handles the current entry only (no catch-up of later ones);
 * the next scheduled time does not depend on the run time. */
static void test_late_run_one_entry(void)
{
    run_late(5000u);                     /* past e1 and e2 */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT32(2000u, es_sched_time());
}

/* LLR-TX-002: the times wrap modulo 2^32 with the counter. */
static void test_counter_wrap(void)
{
    const uint32_t base = 0xFFFFFFFFu - 1500u;

    TEST_ASSERT_EQUAL_UINT32(base, es_sched_begin(base));
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(base + 1000u, es_sched_time());
    run_on_time();                       /* e1 at 0xFFFFFFFF - 500 */
    TEST_ASSERT_EQUAL_UINT32(499u, es_sched_time());
    TEST_ASSERT_EQUAL_UINT32(499u, ev_last(EV_ARM));
    clear_log();
    run(499u, 500u);                     /* e2 after the wrap: not spurious, on time */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->spurious));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT32(base + P_TICKS, es_sched_time());
}

/* ---- LLR-TX-003: arm of the next entry ---- */

/* LLR-TX-003: the next entry is armed before the TX work, with its scheduled time. */
static void test_arm_before_tx(void)
{
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_ARM));
    TEST_ASSERT_EQUAL_UINT32(2000u, ev_last(EV_ARM));
    TEST_ASSERT_TRUE(ev_at(EV_ARM) < ev_at(EV_TX));
    clear_log();
    run_on_time();
    run_on_time();                       /* e2 arms e0 of the next period */
    TEST_ASSERT_EQUAL_UINT32(1000u + P_TICKS, ev_last(EV_ARM));
}

/* LLR-TX-003, LLR-TX-027: an arm that returns SCHED_LATE: pend once and the arm late count. */
static void test_arm_late_pend(void)
{
    arm_rc = BOARD_RC_SCHED_LATE;
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_PEND));
    TEST_ASSERT_TRUE(ev_at(EV_PEND) < ev_at(EV_TX));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->arm_late));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->late));
    arm_rc = BOARD_RC_OK;
    clear_log();
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_PEND));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->arm_late));
}

/* ---- LLR-TX-004: spurious call ---- */

/* LLR-TX-004: a run before the scheduled time arms it again, counts and does nothing else. */
static void test_spurious(void)
{
    run(999u, 999u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_ARM));
    TEST_ASSERT_EQUAL_UINT32(1000u, ev_last(EV_ARM));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RX));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_PEND));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->spurious));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->overrun));
    TEST_ASSERT_EQUAL_UINT32(1000u, es_sched_time());
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->spurious));
}

/* LLR-TX-004: far before (half range): still spurious; arm again late: pend (LLR-TX-003 path). */
static void test_spurious_far_and_late_arm(void)
{
    run(1000u + 0x80000000u, 0u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->spurious));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TX));
    arm_rc = BOARD_RC_SCHED_LATE;
    clear_log();
    run(990u, 1001u);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&cnt()->spurious));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_PEND));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->arm_late));
}

/* Before es_sched_begin() the handler does nothing. */
static void test_inactive_before_begin(void)
{
    es_sched_init();
    run(1000u, 1001u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_ARM));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TX));
}

/* es_sched_begin() with no entry: the handler stays inactive. */
static void test_begin_no_entry(void)
{
    fake_cfg_global.sched_count = 0u;
    es_sched_init();
    TEST_ASSERT_EQUAL_UINT32(5000u, es_sched_begin(5000u));
    run(5000u, 5001u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_ARM));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_TX));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->spurious));
}

/* ---- LLR-TX-005, LLR-TX-006: late entries and bounds ---- */

/* LLR-TX-006: es_sched_lb() of A, B and an index out of range, and es_sched_le(), for the fake
 * table. */
static void test_bounds(void)
{
    TEST_ASSERT_EQUAL_INT32(117, es_sched_lb(NETIF_A));
    TEST_ASSERT_EQUAL_INT32(177, es_sched_lb(NETIF_B));
    TEST_ASSERT_EQUAL_INT32(0, es_sched_lb(NETIF_COUNT));
    TEST_ASSERT_EQUAL_INT32(LE, es_sched_le());
}

/* LLR-TX-006: a network without a transmit VL does not enter Le. */
static void test_le_tx_networks_only(void)
{
    fake_cfg_vl[0].networks = (uint8_t)ES_CFG_NET_B;
    fake_cfg_vl[1].networks = (uint8_t)ES_CFG_NET_B;
    es_sched_init();
    TEST_ASSERT_EQUAL_INT32(177, es_sched_le());
}

/* LLR-TX-006: J not above V gives -1; no transmit VL: Lb of J = 40000 ns. */
static void test_bounds_edges(void)
{
    fake_cfg_global.j_ns[0] = 1000u;
    es_sched_init();
    TEST_ASSERT_EQUAL_INT32(-1, es_sched_lb(NETIF_A));
    TEST_ASSERT_EQUAL_INT32(-1, es_sched_le());
    fake_cfg_global.j_ns[0] = 40000u;
    fake_cfg_vl[0].dir = (uint8_t)ES_CFG_DIR_RX;
    fake_cfg_vl[1].dir = (uint8_t)ES_CFG_DIR_RX;
    fake_cfg_global.j_ns[1] = 500000u;
    es_sched_init();
    TEST_ASSERT_EQUAL_INT32(117, es_sched_le());
    TEST_ASSERT_EQUAL_INT32(1497, es_sched_lb(NETIF_B));
}

/* LLR-TX-006: dn() rounds down exactly (tpm with a remainder). */
static void test_bounds_round_down(void)
{
    fake_cfg_global.ticks_per_ms = 4294967u;
    fake_cfg_global.j_ns[0] = 500000u;
    fake_cfg_global.j_ns[1] = 1001u;
    es_sched_init();
    /* (499000 x 4294967) / 10^6 = 2143188.533 */
    TEST_ASSERT_EQUAL_INT32(2143188, es_sched_lb(NETIF_A));
    /* (1 x 4294967) / 10^6 = 4.29 */
    TEST_ASSERT_EQUAL_INT32(4, es_sched_lb(NETIF_B));
}

/* LLR-TX-005: entries read Le and Le + 1 ticks after their scheduled time, then one on time: the
 * late count and the consecutive count. */
static void test_late_entry(void)
{
    run_late((uint32_t)LE);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT32(0u, cnt()->consecutive);
    run_late((uint32_t)LE + 1u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT32(1u, cnt()->consecutive);
    run_late((uint32_t)LE + 1u);
    TEST_ASSERT_EQUAL_UINT32(2u, cnt()->consecutive);
    run_on_time();
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT32(0u, cnt()->consecutive);
}

/* LLR-TX-005: Le -1: every entry late, also one exactly on time. */
static void test_late_le_negative(void)
{
    fake_cfg_global.j_ns[0] = 500u;
    fake_cfg_global.j_ns[1] = 500u;
    es_sched_init();
    (void)es_sched_begin(1000u);
    run_on_time();
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->late));
}

/* LLR-TX-005, LLR-TX-007: the consecutive count saturates at 255; the reaction fires once. */
static void test_consecutive_saturates(void)
{
    uint32_t i;

    fake_cfg_global.late_m = 255u;
    for (i = 0u; i < 300u; i++) {
        run_late(1000u);
    }
    TEST_ASSERT_EQUAL_UINT64(300u, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT32(255u, cnt()->consecutive);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->repeated_late));
}

/* ---- LLR-TX-007, LLR-TX-008: reaction to late_m consecutive late entries ---- */

/* LLR-TX-007: continue: at the change to late_m the repeated count and the degraded flag; not
 * again past late_m; again after an entry on time and late_m late ones. */
static void test_late_continue(void)
{
    run_late(200u);
    run_late(200u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_DEGRADED));
    run_late(200u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->repeated_late));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_DEGRADED));
    run_late(200u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->repeated_late));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_DEGRADED));
    run_on_time();
    run_late(200u);
    run_late(200u);
    run_late(200u);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&cnt()->repeated_late));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_STOP));
}

/* LLR-TX-008: accident: at the change to late_m the accident stop with ES_ACCIDENT_REASON_LATE,
 * once. */
static void test_late_accident(void)
{
    fake_cfg_global.late_reaction = (uint8_t)ES_CFG_LATE_ACCIDENT;
    run_late(200u);
    run_late(200u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_STOP));
    run_late(200u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_STOP));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)ES_ACCIDENT_REASON_LATE, stop_reason);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->repeated_late));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_DEGRADED));
    run_late(200u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_STOP));
}

/* ---- LLR-TX-009: RX raise ---- */

/* LLR-TX-009: RX raise once at an RX entry, after the TX work; none at a TX-only entry. */
static void test_rx_raise(void)
{
    run_on_time();                       /* e0 TX */
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RX));
    run_on_time();                       /* e1 RX */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RX));
    clear_log();
    run_on_time();                       /* e2 TX + RX */
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RX));
    TEST_ASSERT_TRUE(ev_at(EV_TX) < ev_at(EV_RX));
}

/* ---- LLR-TX-010: exit check ---- */

/* LLR-TX-010: the overrun count for runs whose last counter read is one tick before, at and long
 * after the armed time. */
static void test_exit_check(void)
{
    run(1000u, 1999u);                   /* armed 2000 */
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->overrun));
    run(2000u, 3000u);                   /* armed 3000: equal */
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->overrun));
    run(3000u, 1000u + P_TICKS + 5u);
    TEST_ASSERT_EQUAL_UINT64(2u, count64_read(&cnt()->overrun));
}

/* ---- LLR-TX-021: kept last start ---- */

/* LLR-TX-021: kept starts on A and B (VLs of different lmax): t_ref and span read back, and which
 * runs keep or discard them. */
static void test_kept_start(void)
{
    uint32_t t_ref = 0u;
    uint32_t span = 0u;

    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_A, &t_ref, &span));
    es_sched_keep_start(NETIF_A, 1000u, 0u);
    es_sched_keep_start(NETIF_B, 1000u, 1u);
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_A, &t_ref, &span));
    TEST_ASSERT_EQUAL_UINT32(1000u, t_ref);
    TEST_ASSERT_EQUAL_UINT32(78u, span);
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_B, &t_ref, &span));
    TEST_ASSERT_EQUAL_UINT32(395u, span);
    run(1077u, 1078u);                   /* A: 77 below 78, B: 77 below 395 */
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_A, &t_ref, &span));
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_B, &t_ref, &span));
    es_sched_keep_start(NETIF_A, 1999u, 0u);
    run(2076u, 2077u);                   /* A: 77, kept; B: 1076, discarded */
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_A, &t_ref, &span));
    TEST_ASSERT_EQUAL_UINT32(1999u, t_ref);
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_B, &t_ref, &span));
    run(3000u, 3001u);                   /* A: 1001, discarded */
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_A, &t_ref, &span));
}

/* LLR-TX-021: discarded at a run exactly up(f(x)) after the start reference; a run before the start
 * reference (negative difference) keeps it. */
static void test_kept_start_edges(void)
{
    uint32_t t_ref = 0u;
    uint32_t span = 0u;

    es_sched_keep_start(NETIF_A, 1000u, 0u);         /* span 78 */
    run(999u, 1000u);                                /* d = -1: spurious, kept */
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_A, &t_ref, &span));
    es_sched_keep_start(NETIF_A, 2000u, 0u);
    run(1000u, 1001u);                               /* entry 0 on time, d = -1000: kept */
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_A, &t_ref, &span));
    TEST_ASSERT_EQUAL_UINT32(2000u, t_ref);
    es_sched_keep_start(NETIF_A, 2000u - 78u, 0u);
    run(2000u, 2001u);                               /* d = 78 = span: discarded */
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_A, &t_ref, &span));
}

/* Span up(f(x)) of a fixed f in ns at tpm ticks per ms, through the kept start of VL 0. */
static uint32_t span_of(uint32_t f_ns, uint32_t tpm)
{
    uint32_t t_ref = 0u;
    uint32_t span = 0u;

    f_fixed = f_ns;
    fake_cfg_global.ticks_per_ms = tpm;
    es_sched_init();
    es_sched_keep_start(NETIF_A, 0u, 0u);
    TEST_ASSERT_TRUE(es_sched_last_start(NETIF_A, &t_ref, &span));
    return span;
}

/* LLR-TX-021: up(t) through span_of() against expected values computed independently (Python
 * integer arithmetic): exact (u = 0), c = 1, c = 2 (u above 10^6) with and without the a2 / 10^6
 * term, saturation at 0xFFFFFFFF. */
static void test_up_exact(void)
{
    TEST_ASSERT_EQUAL_UINT32(3000u, span_of(1000000u, 3000u));
    TEST_ASSERT_EQUAL_UINT32(111670u, span_of(26000u, 4294967u));
    TEST_ASSERT_EQUAL_UINT32(1001u, span_of(999999u, 1001u));
    TEST_ASSERT_EQUAL_UINT32(132u, span_of(131440u, 1001u));
    TEST_ASSERT_EQUAL_UINT32(4294963u, span_of(999999u, 4294967u));
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFFu, span_of(0xFFFFFFFFu, 4294967u));
}

/* LLR-TX-021, HLR-TX-039: the span is up(f(lmax)) of the board at the speed index of the table, not
 * up(T(lmax)): T(x) is not read; a start f(x) old at the handler entry is discarded, one tick
 * younger it stays, though T(x) has not passed at either. */
static void test_kept_span_frame_time(void)
{
    const uint32_t mbps[3] = { 10u, 100u, 1000u };
    uint32_t t_ref = 0u;
    uint32_t span = 0u;
    uint32_t i;

    for (i = 0u; i < 3u; i++) {
        fake_cfg_global.speed_mbps = mbps[i];
        f_speeds = 0u;
        t_calls = 0u;
        es_sched_init();
        (void)es_sched_begin(1000u);
        TEST_ASSERT_EQUAL_HEX32((uint32_t)1u << i, f_speeds);
        TEST_ASSERT_EQUAL_UINT32(0u, t_calls);
        es_sched_keep_start(NETIF_A, 1000u - 77u, 0u);
        es_sched_keep_start(NETIF_B, 1000u - 395u, 1u);
        run(1000u, 1001u);               /* A: 77 of 78; B: 395 of 395 */
        TEST_ASSERT_TRUE(es_sched_last_start(NETIF_A, &t_ref, &span));
        TEST_ASSERT_EQUAL_UINT32(78u, span);
        TEST_ASSERT_FALSE(es_sched_last_start(NETIF_B, &t_ref, &span));
    }
}

/* LLR-TX-021: invalid arguments: nothing kept, nothing written. */
static void test_kept_start_args(void)
{
    uint32_t t_ref = 7u;
    uint32_t span = 7u;

    es_sched_keep_start(NETIF_COUNT, 1u, 0u);
    es_sched_keep_start(NETIF_A, 1u, 3u);            /* not a VL of the table */
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_A, &t_ref, &span));
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_COUNT, &t_ref, &span));
    es_sched_keep_start(NETIF_A, 1u, 0u);
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_A, NULL, &span));
    TEST_ASSERT_EQUAL_UINT32(7u, t_ref);
    TEST_ASSERT_EQUAL_UINT32(7u, span);
}

/* ---- LLR-TX-024: lost network released ---- */

/* LLR-TX-024: at the first run after the stopped mark: release of the pieces taken by the network
 * and its kept start discarded; once. */
static void test_lost_released(void)
{
    uint32_t t_ref = 0u;
    uint32_t span = 0u;

    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE));
    es_sched_keep_start(NETIF_B, 2000u, 1u);         /* not discarded by LLR-TX-021 at 2000 */
    stopped = 0x2u;
    clear_log();
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n(EV_RELEASE));
    TEST_ASSERT_EQUAL_UINT32(NETIF_B, ev_last(EV_RELEASE));
    TEST_ASSERT_FALSE(es_sched_last_start(NETIF_B, &t_ref, &span));
    clear_log();
    run_on_time();
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n(EV_RELEASE));
}

/* ---- LLR-TX-027: counts ---- */

/* LLR-TX-027: every count 0 after es_sched_init(). */
static void test_init_clears_counts(void)
{
    volatile es_sched_counts_t *w = (volatile es_sched_counts_t *)(uintptr_t)es_sched_counts();
    volatile count64_t *const all[5] = { &w->late, &w->repeated_late, &w->arm_late, &w->spurious,
                                         &w->overrun };
    uint32_t i;

    run_late(1000u);
    run(es_sched_time() - 1u, 0u);
    TEST_ASSERT_EQUAL_UINT64(1u, count64_read(&cnt()->spurious));
    for (i = 0u; i < 5u; i++) {          /* both halves set: init clears hi and lo */
        all[i]->hi = 0x10u + i;
        all[i]->lo = 0x20u + i;
    }
    w->consecutive = 7u;
    es_sched_init();
    for (i = 0u; i < 5u; i++) {
        TEST_ASSERT_EQUAL_HEX32(0u, all[i]->hi);
        TEST_ASSERT_EQUAL_HEX32(0u, all[i]->lo);
    }
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT32(0u, cnt()->consecutive);
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->spurious));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->arm_late));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->overrun));
    TEST_ASSERT_EQUAL_UINT64(0u, count64_read(&cnt()->repeated_late));
}

/* LLR-TX-027: the five counts go on from 0xFFFFFFFF to 2^32 (carry into the high half, no
 * saturation); the consecutive late count stays a 32-bit value. */
static void test_counts_carry(void)
{
    volatile es_sched_counts_t *w = (volatile es_sched_counts_t *)(uintptr_t)es_sched_counts();
    uint32_t t;

    w->late.hi = 0u;
    w->late.lo = 0xFFFFFFFFu;
    w->repeated_late.hi = 0u;
    w->repeated_late.lo = 0xFFFFFFFFu;
    w->arm_late.hi = 0u;
    w->arm_late.lo = 0xFFFFFFFFu;
    w->spurious.hi = 0u;
    w->spurious.lo = 0xFFFFFFFFu;
    w->overrun.hi = 0u;
    w->overrun.lo = 0xFFFFFFFFu;
    run(999u, 999u);                     /* spurious */
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&cnt()->spurious));
    arm_rc = BOARD_RC_SCHED_LATE;
    run_late(200u);                      /* e0 late, its arm late */
    arm_rc = BOARD_RC_OK;
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&cnt()->arm_late));
    TEST_ASSERT_EQUAL_UINT64(0xFFFFFFFFull, count64_read(&cnt()->overrun));
    t = es_sched_time();
    run(t, t + 1000u);                   /* e1 on time, leaves at the armed time: overrun */
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&cnt()->overrun));
    run_late(200u);
    run_late(200u);
    TEST_ASSERT_EQUAL_UINT64(0xFFFFFFFFull, count64_read(&cnt()->repeated_late));
    run_late(200u);                      /* late_m (3) consecutive late entries */
    TEST_ASSERT_EQUAL_UINT64(0x100000000ull, count64_read(&cnt()->repeated_late));
    TEST_ASSERT_EQUAL_UINT64(0x100000003ull, count64_read(&cnt()->late));
    TEST_ASSERT_EQUAL_UINT32(3u, cnt()->consecutive);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_before_init);          /* first: no es_sched_init() before it */
    RUN_TEST(test_init_again);
    RUN_TEST(test_one_entry_per_run);
    RUN_TEST(test_late_run_one_entry);
    RUN_TEST(test_counter_wrap);
    RUN_TEST(test_arm_before_tx);
    RUN_TEST(test_arm_late_pend);
    RUN_TEST(test_spurious);
    RUN_TEST(test_spurious_far_and_late_arm);
    RUN_TEST(test_inactive_before_begin);
    RUN_TEST(test_begin_no_entry);
    RUN_TEST(test_bounds);
    RUN_TEST(test_le_tx_networks_only);
    RUN_TEST(test_bounds_edges);
    RUN_TEST(test_bounds_round_down);
    RUN_TEST(test_late_entry);
    RUN_TEST(test_late_le_negative);
    RUN_TEST(test_consecutive_saturates);
    RUN_TEST(test_late_continue);
    RUN_TEST(test_late_accident);
    RUN_TEST(test_rx_raise);
    RUN_TEST(test_exit_check);
    RUN_TEST(test_kept_start);
    RUN_TEST(test_kept_start_edges);
    RUN_TEST(test_up_exact);
    RUN_TEST(test_kept_span_frame_time);
    RUN_TEST(test_kept_start_args);
    RUN_TEST(test_lost_released);
    RUN_TEST(test_init_clears_counts);
    RUN_TEST(test_counts_carry);
    return UNITY_END();
}
