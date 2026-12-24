/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host unit tests: main loop (core/es_main.c), with link-time fakes in this file of
 * board_time_now(), board_indicate(), netif_link() (no call expected), netif_stop(), es_tx (lost
 * marks, degraded flag) and the application entry point es_app_entry(). The loop does not return:
 * the fake es_app_entry() ends it by longjmp() after a set number of calls (the test hook). Every
 * fake call goes into one event log, so the tests see the order of the calls.
 */
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include "unity.h"
#include "board.h"
#include "es_main.h"
#include "es_tx.h"
#include "netif.h"

#define LOG_MAX    128u
#define STEPS_MAX  8u

enum {
    EV_NOW = 1, EV_LINK, EV_STOP, EV_IND, EV_APP, EV_LOST_READ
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

static uint32_t ev_n2(uint32_t kind, uint32_t a)
{
    uint32_t i;
    uint32_t n = 0u;

    for (i = 0u; (i < ev_count) && (i < LOG_MAX); i++) {
        if ((ev_log[i].kind == kind) && ((a == 0xFFu) || (ev_log[i].a == a))) {
            n++;
        }
    }
    return n;
}

/* Index of the k-th event of kind (from 0), LOG_MAX when none. */
static uint32_t ev_kth(uint32_t kind, uint32_t k)
{
    uint32_t i;
    uint32_t n = 0u;

    for (i = 0u; (i < ev_count) && (i < LOG_MAX); i++) {
        if (ev_log[i].kind == kind) {
            if (n == k) {
                return i;
            }
            n++;
        }
    }
    return LOG_MAX;
}

/* ---- fakes ---- */

static uint32_t now_seq[STEPS_MAX];      /* counter value of the n-th read */
static uint32_t now_reads;
static uint32_t app_calls;
static uint32_t app_limit;
static jmp_buf loop_end;
static uint32_t lost_seq[STEPS_MAX];     /* es_tx_lost() of the n-th pass */
static uint32_t passes;
static bool degraded;
static int32_t stop_rc;
static uint32_t stamp_in_app[STEPS_MAX]; /* es_main_stamp() seen in the n-th app call */

uint32_t board_time_now(void)
{
    const uint32_t v = (now_reads < STEPS_MAX) ? now_seq[now_reads] : 0u;

    ev(EV_NOW, v, 0u);
    now_reads++;
    return v;
}

void board_indicate(board_ind_t state, int32_t code, uint32_t detail)
{
    ev(EV_IND, (uint32_t)state, (uint32_t)code | detail);
}

int32_t netif_link(netif_id_t net, bool *up)
{
    ev(EV_LINK, net, 0u);
    *up = true;
    return NETIF_RC_OK;
}

int32_t netif_stop(netif_id_t net)
{
    ev(EV_STOP, net, 0u);
    /* LLR-TX-054: not yet marked stopped; the schedule level may run here */
    TEST_ASSERT_EQUAL_UINT32(0u, es_main_stopped() & ((uint32_t)1u << net));
    return stop_rc;
}

uint32_t es_tx_lost(void)
{
    const uint32_t v = (passes < STEPS_MAX) ? lost_seq[passes] : 0u;

    ev(EV_LOST_READ, v, 0u);
    return v;
}

bool es_tx_degraded(void)
{
    return degraded;
}

void es_app_entry(void)
{
    ev(EV_APP, app_calls, 0u);
    if (app_calls < STEPS_MAX) {
        stamp_in_app[app_calls] = es_main_stamp();
    }
    app_calls++;
    passes++;
    if (app_calls >= app_limit) {
        longjmp(loop_end, 1);
    }
}

/* ---- helpers ---- */

/* Run the main loop for n application calls. */
static void loop(uint32_t n)
{
    app_limit = n;
    if (setjmp(loop_end) == 0) {
        es_main();
    }
}

void setUp(void)
{
    uint32_t i;

    for (i = 0u; i < STEPS_MAX; i++) {
        now_seq[i] = 1000u * (i + 1u);
        lost_seq[i] = 0u;
        stamp_in_app[i] = 0u;
    }
    now_reads = 0u;
    app_calls = 0u;
    passes = 0u;
    degraded = false;
    stop_rc = NETIF_RC_OK;
    ev_count = 0u;
    es_main_init();
    es_main_set_restart(false);
}

void tearDown(void)
{
}

/* LLR-TX-052: three passes of the loop: the stamp each es_app_entry() call sees and the order of
 * counter read, indication and application call in the event log. */
static void test_loop_stamp_and_entry(void)
{
    loop(3u);
    TEST_ASSERT_EQUAL_UINT32(3u, app_calls);
    TEST_ASSERT_EQUAL_UINT32(1000u, stamp_in_app[0]);
    TEST_ASSERT_EQUAL_UINT32(2000u, stamp_in_app[1]);
    TEST_ASSERT_EQUAL_UINT32(3000u, stamp_in_app[2]);
    TEST_ASSERT_TRUE(ev_kth(EV_NOW, 0u) < ev_kth(EV_IND, 0u));
    TEST_ASSERT_TRUE(ev_kth(EV_IND, 0u) < ev_kth(EV_APP, 0u));
    TEST_ASSERT_TRUE(ev_kth(EV_APP, 0u) < ev_kth(EV_NOW, 1u));
    TEST_ASSERT_EQUAL_UINT32(3u, now_reads);
}

/* LLR-TX-052: es_main_stamp_set() stores the counter value (start-up). */
static void test_stamp_set(void)
{
    now_seq[0] = 0xABCDu;
    es_main_stamp_set();
    TEST_ASSERT_EQUAL_UINT32(0xABCDu, es_main_stamp());
}

/* LLR-TX-052, HLR-TX-016: the loop reads no link, of a network in use, lost or stopped; without a
 * lost network it makes no netif call. */
static void test_no_link_read(void)
{
    loop(2u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n2(EV_LINK, 0xFFu) + ev_n2(EV_STOP, 0xFFu));
    lost_seq[3] = 0x1u;
    lost_seq[4] = 0x1u;
    app_calls = 0u;
    loop(3u);
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n2(EV_LINK, 0xFFu));
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n2(EV_STOP, 0xFFu));
}

/* LLR-TX-054: a lost network: netif_stop() once, then the stopped mark; the other one untouched. */
static void test_lost_network_stopped(void)
{
    lost_seq[1] = 0x2u;
    lost_seq[2] = 0x2u;
    lost_seq[3] = 0x2u;
    loop(4u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n2(EV_STOP, NETIF_B));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_n2(EV_STOP, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0x2u, es_main_stopped());
    TEST_ASSERT_EQUAL_UINT32(0u, es_main_stop_count(NETIF_B));
}

/* LLR-TX-054: the stopped mark only after netif_stop() returned (checked inside the fake
 * netif_stop()); a result other than OK counted. */
static void test_stop_result_counted(void)
{
    lost_seq[0] = 0x1u;
    stop_rc = NETIF_RC_STOP_ABORTED;
    TEST_ASSERT_EQUAL_UINT32(0u, es_main_stopped());
    loop(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n2(EV_STOP, NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0x1u, es_main_stopped());
    TEST_ASSERT_EQUAL_UINT32(1u, es_main_stop_count(NETIF_A));
    TEST_ASSERT_EQUAL_UINT32(0u, es_main_stop_count(NETIF_COUNT));
}

/* LLR-TX-055: the largest step, new stamp minus the previous one, after each return. */
static void test_largest_step(void)
{
    now_seq[0] = 100u;
    now_seq[1] = 600u;
    now_seq[2] = 2600u;
    now_seq[3] = 2700u;
    loop(4u);
    TEST_ASSERT_EQUAL_UINT32(2000u, es_main_largest_step());
}

/* LLR-TX-055: the first stamp of the loop is no step (not after a return); steps across the
 * counter wrap. */
static void test_largest_step_first_and_wrap(void)
{
    now_seq[0] = 0xFFFFFF00u;
    now_seq[1] = 0x00000100u;
    es_main_stamp_set();                 /* start-up stamp: read 0 */
    now_reads = 0u;
    now_seq[0] = 50000u;
    now_seq[1] = 50100u;
    now_seq[2] = 50150u;
    loop(1u);
    TEST_ASSERT_EQUAL_UINT32(0u, es_main_largest_step());
    es_main_init();
    now_reads = 0u;
    app_calls = 0u;
    now_seq[0] = 0xFFFFFF00u;
    now_seq[1] = 0x00000100u;
    loop(2u);
    TEST_ASSERT_EQUAL_UINT32(0x200u, es_main_largest_step());
}

/* LLR-TX-056: RUNNING, code and detail 0. */
static void test_indicate_running(void)
{
    loop(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n2(EV_IND, (uint32_t)BOARD_IND_RUNNING));
    TEST_ASSERT_EQUAL_UINT32(0u, ev_log[ev_kth(EV_IND, 0u)].b);
}

/* LLR-TX-056: RESTARTED while the restart flag is set; DEGRADED above it. */
static void test_indicate_priority(void)
{
    es_main_set_restart(true);
    loop(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n2(EV_IND, (uint32_t)BOARD_IND_RESTARTED));
    degraded = true;
    app_calls = 0u;
    loop(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n2(EV_IND, (uint32_t)BOARD_IND_DEGRADED));
}

/* LLR-TX-057: es_main_restart_ack() clears the restart flag: RESTARTED, then RUNNING. */
static void test_restart_ack(void)
{
    es_main_set_restart(true);
    TEST_ASSERT_TRUE(es_main_restarted());
    es_main_restart_ack();
    TEST_ASSERT_FALSE(es_main_restarted());
    loop(1u);
    TEST_ASSERT_EQUAL_UINT32(1u, ev_n2(EV_IND, (uint32_t)BOARD_IND_RUNNING));
}

/* LLR-TX-057: es_main_init() leaves the restart flag (set at start-up before the initial state). */
static void test_init_keeps_restart(void)
{
    es_main_set_restart(true);
    es_main_init();
    TEST_ASSERT_TRUE(es_main_restarted());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_loop_stamp_and_entry);
    RUN_TEST(test_stamp_set);
    RUN_TEST(test_no_link_read);
    RUN_TEST(test_lost_network_stopped);
    RUN_TEST(test_stop_result_counted);
    RUN_TEST(test_largest_step);
    RUN_TEST(test_largest_step_first_and_wrap);
    RUN_TEST(test_indicate_running);
    RUN_TEST(test_indicate_priority);
    RUN_TEST(test_restart_ack);
    RUN_TEST(test_init_keeps_restart);
    return UNITY_END();
}
